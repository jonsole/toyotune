#ifndef __DIAG_H_
#define __DIAG_H_

#include <sam.h>
#include <stdbool.h>
#include <time.h>

typedef struct Diag_Hardware
{
	SercomUsart *Usart;
} Diag_Hardware_t;

typedef struct Diag_ReadEntry
{
	struct Diag_ReadEntry *Next;
	time_t Time;
	uint16_t Period;
	uint16_t Address;
	uint8_t Size;
	uint8_t Repeat;
	uint8_t Buffer[2];
} Diag_ReadEntry_t;


typedef struct Diag
{
	Diag_Hardware_t Hw;
	uint8_t Instance;

	void (*RxHandler)(struct Diag *Diag, uint16_t RxData);

	uint8_t AdcChannel;
	uint16_t AdcData[16];


	/* One write transaction at a time - see the block comment above
	   Diag_WriteStart() in diag.c for how these fit together.  Every one of
	   them is shared between the task and at least one interrupt handler,
	   and is only changed with interrupts disabled (or from the SERCOM0
	   handler, which nothing preempts). */
	volatile bool WriteBusy;			// a transaction owns the write state
	volatile bool WriteAddressReady;	// address phase still to be done
	volatile bool WriteAddressSent;		// ... and we have asked the ECU to start it
	volatile bool WriteDataReady;		// WriteData holds a chunk to send
	volatile bool WriteFinished;		// outcome decided, in WriteResult
	volatile bool WriteReported;		// completion handler has been called
	volatile bool WriteDrain;			// waiting to see the ECU back at idle
	volatile uint8_t WriteResult;		// Diag_WriteResult_t
	volatile uint16_t WriteTimerMs;		// ms since the transaction started

	uint8_t	WriteSize;
	uint8_t	WriteWidth;			// 1 = byte writes, 2 = word writes.  Fixed for the
								// whole request: it selects which address-phase
								// command is sent, so it cannot change mid-transfer.
	uint16_t WriteAddress;
	uint16_t WriteAddressAck;	// Ack from ECU of address to write to
	uint8_t	WriteIndex;
	uint8_t	WriteBuffer[32];
	uint16_t WriteData;			//Prepare data to write
	uint16_t WriteDataAck;		// Ack from ECU of data written

	Diag_ReadEntry_t *ReadCurrent;
	uint8_t	ReadState;
	uint8_t ReadData[2];
	
	uint8_t	ReadSize;
	uint16_t ReadAddress;
	uint8_t	ReadIndex;
	uint8_t  ReadRepeat;

	Diag_ReadEntry_t *ReadList;
	
	uint32_t Stack[1024];

} Diag_t;

/* The one and only instance, defined in diag.c. Declared here so other
   translation units (main.c's SysTick handler, for one) can reach it
   without making a second tentative definition of their own. */
extern Diag_t Diag;


static __inline bool DIAG_IsCommand(const uint16_t RxData)
{
	return !(RxData & 0x100);
}

/* Notified, from the diag task, when a scheduled read completes.

   Final says the entry was one-shot (or was cancelled mid-transfer) and has
   NOT been re-queued: the handler owns it from here and may free it.  When
   Final is false the entry is already back on the read list, where the CAN
   interrupt can cancel and free it at any moment - so the handler must not
   read through Entry, only compare the pointer.  That is why Address is
   passed separately. */
typedef void (*Diag_ReadComplete_t)(Diag_ReadEntry_t *Entry, uint16_t Address,
                                    uint16_t Value, bool Final);
extern void Diag_SetReadCompleteHandler(Diag_ReadComplete_t Handler);

typedef enum
{
	DIAG_WRITE_NONE,
	DIAG_WRITE_OK,				/* the ECU read back what was sent */
	DIAG_WRITE_VERIFY_FAILED,	/* it read back something else */
	DIAG_WRITE_TIMEOUT			/* it never got that far */
} Diag_WriteResult_t;

/* Notified, from the diag task, once per write started with Diag_WriteStart. */
typedef void (*Diag_WriteComplete_t)(Diag_WriteResult_t Result);
extern void Diag_SetWriteCompleteHandler(Diag_WriteComplete_t Handler);

/* Start a write of Size bytes in units of Width (1 or 2) bytes.  Returns false,
   changing nothing, if a write is already in progress or the arguments are
   unusable.  Safe to call from an interrupt handler. */
extern bool Diag_WriteStart(Diag_t *Diag, uint16_t Address, const uint8_t *Data,
                            uint8_t Size, uint8_t Width);

/* Used by the CAN command layer to queue reads of its own. */
/* Milliseconds since boot. 32-bit: it used to be returned as uint16_t,
   which wrapped every 65.5 s - and rtime.h's comparisons are not
   wrap-safe at 16 bits, so after the first wrap every periodic read
   looked permanently in the future and never ran again. */
extern uint32_t Diag_Time(void);
extern void Diag_ReadEntryInsert(Diag_t *Diag, Diag_ReadEntry_t *EntryNew);

extern void Diag_Init(void);
extern void Diag_Task(void *Context);
extern void Diag_TimerTick(Diag_t *Diag);

#endif
