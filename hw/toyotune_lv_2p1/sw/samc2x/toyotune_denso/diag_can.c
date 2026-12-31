/*
 * diag_can.c
 *
 * Reading and writing the running Denso MCU's memory from the CAN bus.
 *
 * diag.c owns the serial protocol to the ECU; this maps it onto two CAN
 * frames, TOYOTUNE_CAN_ID_DIAG_CMD in and TOYOTUNE_CAN_ID_DIAG_RSP out.
 *
 * Command frame (8 bytes, big-endian to match the ECU's own byte order):
 *
 *   0    opcode
 *   1-2  address
 *   3-4  value        writes only
 *   5-6  period ms    add-periodic only
 *   7    size, 1 or 2 writes only - see below
 *
 * SIZE DOES NOT AFFECT A READ, AND CANNOT.
 *
 * The ECU protocol has two write commands, 0xDC write-8 and 0xDD write-16,
 * but only one read: 0xDA, read-16.  There is no 8-bit read to issue.  Size
 * is still validated and carried on a read entry, because rejecting a size
 * the caller cannot have meant is better than ignoring it silently - but the
 * value that comes back is always the 16-bit word at that address, and
 * DiagCan_ReadComplete() does not mask it.
 *
 * So a caller reading an 8-bit variable gets that byte in the HIGH half and
 * its neighbour in the LOW half, and wants Value >> 8.  Confirmed on the
 * bench 2026-09-08: address 0x020C returned 0x9B50 at both sizes, which is
 * Battery (0x9B = 155, 12.06 V) followed by NvTrimPim (0x50 = 80), and both
 * matched the telemetry frames at the same moment.
 *
 * Masking here was considered and rejected: the neighbour byte is real data
 * the caller may want, and hiding it would make the frame claim a precision
 * the link does not have.
 *
 * Response frame:
 *
 *   0    opcode echoed
 *   1    status, 0 = ok
 *   2-3  address echoed, so a host can correlate replies
 *   4-5  value
 *   6-7  zero
 *
 * A write is answered once, when it has finished: OK only if the ECU read the
 * value back, VERIFY if it read back something else (the location is then in
 * an unknown state - it may hold the new value, the old one, or whatever the
 * ECU has since put there), TIMEOUT if the ECU never got that far.  BUSY is
 * answered at once and means nothing was started.  Wait for the answer before
 * sending the next write: there is one write at a time.
 *
 * A periodic read emits the same response frame on its own schedule, so a
 * host decodes one layout for both.
 *
 * Entries come from a fixed pool rather than the heap: the count is bounded,
 * allocation cannot fail unpredictably, and there is no free to get wrong in
 * an interrupt path.
 */

#include <sam.h>
#include <string.h>

#include "config.h"
#include "can.h"
#include "diag.h"
#include "diag_can.h"
#include "os.h"

#define DIAG_CAN_OP_READ			(0x01)
#define DIAG_CAN_OP_WRITE			(0x02)
#define DIAG_CAN_OP_ADD_PERIODIC	(0x03)
#define DIAG_CAN_OP_CANCEL_PERIODIC	(0x04)
#define DIAG_CAN_OP_CANCEL_ALL		(0x05)

#define DIAG_CAN_OK					(0x00)
#define DIAG_CAN_ERR_OPCODE			(0x01)
#define DIAG_CAN_ERR_NO_SPACE		(0x02)
#define DIAG_CAN_ERR_NOT_FOUND		(0x03)
#define DIAG_CAN_ERR_SIZE			(0x04)
#define DIAG_CAN_ERR_BUSY			(0x05)
#define DIAG_CAN_ERR_VERIFY			(0x06)	/* write: the ECU read back something else */
#define DIAG_CAN_ERR_TIMEOUT		(0x07)	/* write: the ECU never completed it */

/* Bounded, and generous: the ECU link is the bottleneck long before this is. */
#define DIAG_CAN_ENTRIES			(8)

static Diag_ReadEntry_t DiagCan_Entries[DIAG_CAN_ENTRIES];
static bool DiagCan_EntryUsed[DIAG_CAN_ENTRIES];

static uint16_t DiagCan_WriteAddress;
static uint16_t DiagCan_WriteValue;


/* --- Standing reads, for telemetry ------------------------------------------
 *
 * The knock retard on the inter-CPU link (dmatx_knock_retard, 0x21B) is not
 * knock retard. It is the SUM CPU1 subtracts from its spark ceiling: overrun
 * retard, plus the knock command, plus the rev/speed limiter ramp (and 26
 * counts more if CPU2 sends a nonzero diag mode, which its ROM never does) -
 * see calc_4ms_corrections at EEBD-EEDB.
 *
 * The knock term of that sum is dmatx_knock_retard_applied, 0x0216:
 *
 *     max(0, max_retard - (learned - var_knock_retard))
 *
 * which is what knock control is really taking off the timing. This used to
 * read the integrator var_knock_retard (0x01B3) instead, but that rests at
 * 0x1A with no knock and so showed 3 degrees at idle. The applied value is
 * zero there. It is not a pure knock detector: under boost the map's maximum
 * can exceed the learned allowance, and the ECU then retards by up to 2
 * degrees at the default learned value without having heard any knock.
 *
 * 0x0216 does cross the link too, but the sniffed block has no staleness check
 * and this read does: LIVE goes silent when the reads stop.
 *
 * The DIAG16 image this board serves writes it with B2 02 16 at F641, the same
 * as D151803-9651. Any other ROM, or CPU2, has something else there, hence
 * DiagCan_LiveEnabled().
 *
 * Every diag read is 16 bits, so the byte asked for arrives in the high half
 * with its neighbour in the low half. */
#define DIAG_CAN_LIVE_KNOCK_ADDRESS	(0x0216)
#define DIAG_CAN_LIVE_PERIOD_MS		(50)

static Diag_ReadEntry_t DiagCan_LiveKnock;

DiagCan_Live_t DiagCan_Live;


bool DiagCan_LiveEnabled(void)
{
#if defined(TOYOTUNE_ECU_MR2) && defined(TOYOTUNE_CPU1)
	return true;
#else
	return false;
#endif
}


static bool DiagCan_IsStanding(const Diag_ReadEntry_t *Entry)
{
	return Entry == &DiagCan_LiveKnock;
}

uint32_t DiagCan_Commands;
uint32_t DiagCan_Rejected;


static uint16_t DiagCan_Be16(const uint8_t *Data)
{
	return (uint16_t)((Data[0] << 8) | Data[1]);
}


static void DiagCan_Respond(uint8_t Opcode, uint8_t Status, uint16_t Address, uint16_t Value)
{
	uint8_t Payload[8];

	Payload[0] = Opcode;
	Payload[1] = Status;
	Payload[2] = (uint8_t)(Address >> 8);
	Payload[3] = (uint8_t)Address;
	Payload[4] = (uint8_t)(Value >> 8);
	Payload[5] = (uint8_t)Value;
	Payload[6] = 0;
	Payload[7] = 0;

	CAN_TxStandard(TOYOTUNE_CAN_ID_DIAG_RSP, Payload, sizeof(Payload));
}


static Diag_ReadEntry_t *DiagCan_EntryAlloc(void)
{
	for (uint8_t i = 0; i < DIAG_CAN_ENTRIES; i++)
	{
		if (!DiagCan_EntryUsed[i])
		{
			DiagCan_EntryUsed[i] = true;
			memset(&DiagCan_Entries[i], 0, sizeof(DiagCan_Entries[i]));
			return &DiagCan_Entries[i];
		}
	}

	return NULL;
}


static void DiagCan_EntryFree(Diag_ReadEntry_t *Entry)
{
	const uint32_t Index = (uint32_t)(Entry - DiagCan_Entries);

	if (Index < DIAG_CAN_ENTRIES)
		DiagCan_EntryUsed[Index] = false;
}


/* Unlink a queued entry by address.  Walks diag.c's list directly, which is
   why this runs with interrupts disabled - the SERCOM0 interrupt preempts
   this one.  The diag task takes the same lock around its own use of the
   list and of ReadCurrent. */
static bool DiagCan_Cancel(uint16_t Address, bool All)
{
	bool Removed = false;

	OS_InterruptDisable();

	Diag_ReadEntry_t **Link = &Diag.ReadList;
	while (*Link)
	{
		Diag_ReadEntry_t *Entry = *Link;

		/* A host's cancel-all must not take the telemetry's own read with it:
		   it would stop the gauge updating with nothing on the bus to say so. */
		if (DiagCan_IsStanding(Entry))
		{
			Link = &Entry->Next;
			continue;
		}

		if (All || Entry->Address == Address)
		{
			*Link = Entry->Next;
			DiagCan_EntryFree(Entry);
			Removed = true;
		}
		else
		{
			Link = &Entry->Next;
		}
	}

	/* An entry that is mid-transfer has already been taken off the list into
	   ReadCurrent, so the walk above cannot see it and completion would
	   re-queue it.  Marking it one-shot makes it report once and stop. */
	if (Diag.ReadCurrent && Diag.ReadCurrent->Period != 0 &&
	    !DiagCan_IsStanding(Diag.ReadCurrent) &&
	    (All || Diag.ReadCurrent->Address == Address))
	{
		Diag.ReadCurrent->Period = 0;
		Removed = true;
	}

	OS_InterruptEnable();

	return Removed;
}


/* diag.c advances Diag.WriteAddress as the write proceeds, so report the
   address that was actually asked for rather than reading it back out of the
   diag state.  Called from the diag task; the write stays busy until this
   returns, so these two cannot be overwritten by the next command meanwhile. */
static void DiagCan_WriteComplete(Diag_WriteResult_t Result)
{
	const uint8_t Status = (Result == DIAG_WRITE_OK)            ? DIAG_CAN_OK
	                     : (Result == DIAG_WRITE_VERIFY_FAILED) ? DIAG_CAN_ERR_VERIFY
	                     :                                        DIAG_CAN_ERR_TIMEOUT;

	DiagCan_Respond(DIAG_CAN_OP_WRITE, Status, DiagCan_WriteAddress, DiagCan_WriteValue);
}


/* Value is reported whole, never masked by Entry->Size: the ECU can only do a
   16-bit read, so a byte request has already fetched its neighbour and hiding
   that would claim a precision the link does not have.  See the top of this
   file. */
static void DiagCan_ReadComplete(Diag_ReadEntry_t *Entry, uint16_t Address,
                                 uint16_t Value, bool Final)
{
	/* Entry is only safe to dereference when Final: otherwise it is already
	   back on the read list and a cancel may have freed it. */
	/* The telemetry's own reads are not answers to anybody, so they go to the
	   live block and nowhere else - no response frame, which would be
	   unsolicited traffic on the diagnostic ID. */
	if (DiagCan_IsStanding(Entry))
	{
		DiagCan_Live.KnockRetard = (uint8_t)(Value >> 8);
		DiagCan_Live.Reads += 1;
		return;
	}

	DiagCan_Respond(Final ? DIAG_CAN_OP_READ : DIAG_CAN_OP_ADD_PERIODIC,
	                DIAG_CAN_OK, Address, Value);

	if (Final)
		DiagCan_EntryFree(Entry);
}


static void DiagCan_Queue(uint8_t Opcode, uint16_t Address, uint8_t Size, uint16_t Period)
{
	Diag_ReadEntry_t *Entry = DiagCan_EntryAlloc();
	if (!Entry)
	{
		DiagCan_Rejected += 1;
		DiagCan_Respond(Opcode, DIAG_CAN_ERR_NO_SPACE, Address, 0);
		return;
	}

	Entry->Address = Address;
	Entry->Size = Size;
	Entry->Period = Period;
	Entry->Time = Diag_Time() + Period;

	OS_InterruptDisable();
	Diag_ReadEntryInsert(&Diag, Entry);
	OS_InterruptEnable();
}


/* Runs in CAN interrupt context.  Deliberately does only list and register
   work - the actual ECU transfer is driven by diag.c's own state machine off
   the ECU's traffic, so there is nothing to block on here. */
static void DiagCan_Command(uint16_t Id, const uint8_t *Data, uint8_t Length)
{
	if (Id != TOYOTUNE_CAN_ID_DIAG_CMD || Length < 3)
		return;

	DiagCan_Commands += 1;

	const uint8_t Opcode = Data[0];
	const uint16_t Address = DiagCan_Be16(&Data[1]);
	const uint16_t Value = (Length >= 5) ? DiagCan_Be16(&Data[3]) : 0;
	const uint16_t Period = (Length >= 7) ? DiagCan_Be16(&Data[5]) : 0;
	/* Absent or zero means 16-bit, which is also the only width a read can
	   actually have - see the note at the top of this file. */
	const uint8_t Size = (Length >= 8 && Data[7] != 0) ? Data[7] : 2;

	if (Size != 1 && Size != 2)
	{
		DiagCan_Respond(Opcode, DIAG_CAN_ERR_SIZE, Address, 0);
		return;
	}

	switch (Opcode)
	{
		case DIAG_CAN_OP_READ:
			/* Period 0 marks it one-shot; it is not re-queued on completion */
			DiagCan_Queue(Opcode, Address, Size, 0);
			break;

		case DIAG_CAN_OP_ADD_PERIODIC:
			if (Period == 0)
				DiagCan_Respond(Opcode, DIAG_CAN_ERR_SIZE, Address, 0);
			else
				DiagCan_Queue(Opcode, Address, Size, Period);
			break;

		case DIAG_CAN_OP_CANCEL_PERIODIC:
			DiagCan_Respond(Opcode,
			                DiagCan_Cancel(Address, false) ? DIAG_CAN_OK : DIAG_CAN_ERR_NOT_FOUND,
			                Address, 0);
			break;

		case DIAG_CAN_OP_CANCEL_ALL:
			DiagCan_Cancel(0, true);
			DiagCan_Respond(Opcode, DIAG_CAN_OK, 0, 0);
			break;

		case DIAG_CAN_OP_WRITE:
		{
			/* Size picks the width, and both are atomic in the ECU: 2 is a
			   single st d,[y], 1 a single st a,[y].  A byte write is the one
			   to use when the neighbouring byte must not be disturbed - a word
			   write would have to read and rewrite it.  For Size 1 the byte is
			   the LOW half of Value, so 0x00AB writes 0xAB. */
			uint8_t Bytes[2];

			if (Size == 1)
			{
				Bytes[0] = (uint8_t)Value;
			}
			else
			{
				Bytes[0] = (uint8_t)(Value >> 8);
				Bytes[1] = (uint8_t)Value;
			}

			/* Refused whole if a write is still in progress.  Nothing of
			   this command is recorded in that case - in particular not the
			   two variables below, which still describe the write that is. */
			if (!Diag_WriteStart(&Diag, Address, Bytes, Size, Size))
			{
				DiagCan_Respond(Opcode, DIAG_CAN_ERR_BUSY, Address, Value);
				break;
			}

			/* No response yet - DiagCan_WriteComplete sends it once the write
			   has finished, so an OK means it actually landed.  That runs in
			   the diag task, which cannot run before this handler returns. */
			DiagCan_WriteAddress = Address;
			DiagCan_WriteValue = (Size == 1) ? (Value & 0x00FF) : Value;
			break;
		}

		default:
			DiagCan_Rejected += 1;
			DiagCan_Respond(Opcode, DIAG_CAN_ERR_OPCODE, Address, 0);
			break;
	}
}


void DiagCan_Init(void)
{
	Diag_SetReadCompleteHandler(DiagCan_ReadComplete);
	Diag_SetWriteCompleteHandler(DiagCan_WriteComplete);
	CAN_RxSetHandler(DiagCan_Command);

	if (DiagCan_LiveEnabled())
	{
		DiagCan_LiveKnock.Address = DIAG_CAN_LIVE_KNOCK_ADDRESS;
		DiagCan_LiveKnock.Size = 2;
		DiagCan_LiveKnock.Period = DIAG_CAN_LIVE_PERIOD_MS;
		DiagCan_LiveKnock.Time = Diag_Time() + DIAG_CAN_LIVE_PERIOD_MS;

		OS_InterruptDisable();
		Diag_ReadEntryInsert(&Diag, &DiagCan_LiveKnock);
		OS_InterruptEnable();
	}
}
