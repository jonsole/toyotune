/*
 * os.c
 *
 * Created: 26/01/2017 19:58:26
 *  Author: Jon
 */ 
#include <sam.h>
#include <stdbool.h>
#include <stdint.h>

#include "os.h"
#include "debug.h"

OS_List_t OS_TaskReadyList;
OS_List_t OS_TaskWaitList;

OS_Task_t *OS_TaskCurrent = 0;
OS_Task_t *OS_TaskDispatch = 0;

OS_Task_t OS_TaskTable[OS_TASK_COUNT];	// Task ID 0 is link handler task
OS_TaskId_t OS_MessageInterfaceTable[8];

uint8_t OS_InterruptDisableCount;

/* PendSV_Handler in os_pendsv.s hard-codes this offset */
_Static_assert(offsetof(OS_Task_t, StackPtr) == 8, "os_pendsv.s expects StackPtr at offset 8");

/*
   Locking rules - read before changing anything below.

   Tasks are switched only when the running task blocks (OS_SignalWait,
   OS_Wait, OS_Switch); an interrupt handler can make a task ready but never
   preempts the running one.  So the task lists, task Status and the signal
   fields are only ever contended between ONE task and interrupt handlers
   calling OS_SignalSend, and every access to them is made with interrupts
   disabled.

   Blocking is done in a single critical section: the signal check, marking
   the task WAIT, linking it into the wait list and choosing the next task all
   happen with interrupts off, and PendSV is pended while they are still off.
   The switch itself happens when the caller re-enables interrupts, so no
   OS_SignalSend can land between "decided to sleep" and "is asleep" and be
   missed.  Every task is therefore suspended, and resumes, at exactly that
   point with OS_InterruptDisableCount == 0 - which is also why the blocking
   calls must not be made from inside an OS_InterruptDisable() section: the
   enable would not reach zero, PendSV would never run and the task would not
   block.

   Status follows list membership: READY on the ready list, WAIT on the wait
   list, ACTIVE on neither (running, or chosen and about to run).
*/

static void OS_TaskFinished(void)
{
	OS_SignalWait(0);
}


void OS_Init(void)
{
	OS_ListInit(&OS_TaskReadyList);
	OS_ListInit(&OS_TaskWaitList);
}

void OS_TaskInit(OS_TaskId_t TaskId, void (*Handler)(void *), void *UserData, void *StackVoidPtr, uint32_t StackSizeBytes)
{
	PanicFalse(TaskId < OS_TASK_COUNT);

	/* AAPCS wants an 8-byte aligned stack, and the hand-built frame below
	   (xPSR bit 9 clear) tells the exception return there was no alignment
	   padding to undo - so round the top down rather than trust the caller's
	   buffer, which as a struct member is only guaranteed 4-byte alignment. */
	uint32_t *StackPtr = (uint32_t *)(((uint32_t)StackVoidPtr + StackSizeBytes) & ~7u);

	OS_Task_t *Task = &OS_TaskTable[TaskId];

	/* Initialize the task structure and set SP to the top of the stack
	   minus 16 words (64 bytes) to leave space for storing 16 registers: */
	Task->Handler = Handler;
	Task->Status = OS_TASK_STATUS_READY;

	/* Save special registers which will be restored on exc. return:
	   - XPSR: Default value (0x01000000)
	   - PC: Point to the handler function.  Bit 0 (the Thumb bit in the
	     function pointer) must be clear in a stacked return address; the
	     Thumb state comes from xPSR.T.
	   - LR: Point to a function to be called when the handler returns */
	*(--StackPtr) = 0x01000000;
	*(--StackPtr) = (uint32_t)Handler & ~1u;
	*(--StackPtr) = (uint32_t)&OS_TaskFinished;

	/* Initialise register values */
	*(--StackPtr) = 12;  /* R12 */
	*(--StackPtr) = 3;   /* R3  */
	*(--StackPtr) = 2;   /* R2  */
	*(--StackPtr) = 1;   /* R1  */
	*(--StackPtr) = (uint32_t)UserData;   /* R0  */
	*(--StackPtr) = 7;   /* R7  */
	*(--StackPtr) = 6;  /* R6  */
	*(--StackPtr) = 5;  /* R5  */
	*(--StackPtr) = 4;  /* R4  */
	*(--StackPtr) = 11; /* R11 */
	*(--StackPtr) = 10; /* R10 */
	*(--StackPtr) = 9;  /* R9  */
	*(--StackPtr) = 8;  /* R8  */

	Task->StackPtr = (uint32_t)(StackPtr);

	/* Initialise message queue */
	OS_ListInit(&Task->MessageQueue);

	OS_InterruptDisable();

	/* Add task to ready list */
	OS_ListAddTail(&OS_TaskReadyList, &Task->Node);

	OS_InterruptEnable();
}


/* Runs the first task.  Kept out of line, and reads OS_TaskCurrent rather than
   taking arguments, because it is called right after the switch from MSP to
   PSP: nothing in OS_Start's own frame may be touched after that point, since
   the compiler is free to address it relative to SP, which now points
   somewhere else. */
static void __attribute__((noinline, noreturn)) OS_StartFirstTask(void)
{
	OS_Task_t *Task = OS_TaskCurrent;
	uint32_t *StackPtr = (uint32_t *)Task->StackPtr;

	/* Globally enable interrupts - balances OS_InterruptDisable in OS_Start */
	OS_InterruptEnable();

	Task->Handler((void *)(StackPtr[8]));

	/* Same as for every other task, whose stacked LR points here */
	OS_TaskFinished();
	for (;;)
		;
}


void OS_Start(void)
{
	NVIC_SetPriority(PendSV_IRQn, 0xFF); /* Lowest possible priority */

	/* Interrupts are enabled out of reset and SysTick is already running, so
	   take the first task off the ready list under the same lock as everyone
	   else. Released in OS_StartFirstTask. */
	OS_InterruptDisable();

	/* Start the first task */
	PanicFalse(!OS_ListIsEmpty(&OS_TaskReadyList));
	OS_TaskCurrent = (OS_Task_t *)OS_ListRemoveHead(&OS_TaskReadyList);
	OS_TaskCurrent->Status = OS_TASK_STATUS_ACTIVE;

	/* Set PSP to the top of task's stack; the initial frame built by
	   OS_TaskInit is not needed, OS_StartFirstTask calls the handler directly */
	__set_PSP(OS_TaskCurrent->StackPtr + 64);

	/* Switch to PSP, privileged mode */
	__set_CONTROL(0x02);

	/* Exec. ISB after changing CONTROL (recommended) */
	__ISB();

	OS_StartFirstTask();
}


/* Choose the next task and pend the switch to it.  Interrupts must be disabled
   on entry and stay disabled on exit; the switch happens when the caller
   re-enables them.  The current task must already be on a list (or be
   finished) - it is not touched here. */
static void OS_DispatchLocked(void)
{
	/* Sleep until something is ready.  WFI is executed with PRIMASK still set:
	   a pending interrupt wakes the core regardless, so an interrupt that
	   readies a task cannot slip in between the check and the sleep and leave
	   us asleep until the next unrelated interrupt. */
	while (OS_ListIsEmpty(&OS_TaskReadyList))
	{
		__WFI();

		/* Open a window for the pending handler(s) to run.  The count is
		   dropped to zero for the window so a handler's own
		   OS_InterruptDisable/Enable pair re-enables interrupts on its way out
		   as it would from any other context, instead of leaving PRIMASK set
		   and holding off higher-priority interrupts for the rest of it. */
		uint8_t Count = OS_InterruptDisableCount;
		OS_InterruptDisableCount = 0;
		__enable_irq();
		__ISB();
		__disable_irq();
		OS_InterruptDisableCount = Count;
	}

	/* Remove task at head of ready list and mark it active */
	OS_TaskDispatch = (OS_Task_t *)OS_ListRemoveHead(&OS_TaskReadyList);
	OS_TaskDispatch->Status = OS_TASK_STATUS_ACTIVE;

	/* Trigger PendSV which performs the actual context switch.  Not needed if
	   the task that is blocking was itself woken while we slept. */
	if (OS_TaskDispatch != OS_TaskCurrent)
	{
		SCB->ICSR = SCB_ICSR_PENDSVSET_Msk;
		__DSB();
	}
}


/* Re-enable interrupts after OS_DispatchLocked: the pended PendSV, if any, is
   taken here, and this is where the task resumes when it is next dispatched. */
static void OS_DispatchUnlock(void)
{
	OS_InterruptEnable();
	__ISB();
}


/* Put current task on the wait list.  Interrupts must be disabled. */
static void OS_WaitLocked(void)
{
	OS_TaskCurrent->Status = OS_TASK_STATUS_WAIT;
	OS_ListAddHead(&OS_TaskWaitList, &OS_TaskCurrent->Node);
	OS_DispatchLocked();
}


void OS_Switch(void)
{
	OS_InterruptDisable();

	/* Move task to ready list */
	OS_TaskCurrent->Status = OS_TASK_STATUS_READY;
	OS_ListAddTail(&OS_TaskReadyList, &OS_TaskCurrent->Node);

	/* Dispatch next task */
	OS_DispatchLocked();
	OS_DispatchUnlock();
}


void OS_Wait(void)
{
	OS_InterruptDisable();
	OS_WaitLocked();
	OS_DispatchUnlock();
}


OS_SignalSet_t OS_SignalWait(OS_SignalSet_t SignalSet)
{
	OS_SignalSet_t Signal;

	/* Check and block as one: a signal sent from an interrupt between the
	   check and the task reaching the wait list would otherwise find the task
	   still ACTIVE, wake nobody, and leave it asleep with the signal pending. */
	OS_InterruptDisable();

	/* Wait until we have at least one signal we're waiting for */
	while (!(Signal = OS_TaskCurrent->SignalReceived & SignalSet))
	{
		/* Set mask of events we're waiting for */
		OS_TaskCurrent->SignalWait = SignalSet;

		/* Make task wait; it resumes inside OS_DispatchUnlock */
		OS_WaitLocked();
		OS_DispatchUnlock();
		OS_InterruptDisable();
	}

	/* Clear only the signals being returned.  Clearing all of SignalSet would
	   also discard any that arrived after Signal was read, unseen. */
	OS_TaskCurrent->SignalReceived &= ~Signal;

	OS_InterruptEnable();

	/* Return signal(s) that woke us */
	return Signal;
}

void OS_SignalSend(OS_TaskId_t TaskId, OS_SignalSet_t Signals)
{
	PanicFalse(TaskId < OS_TASK_COUNT);
	if (TaskId >= OS_TASK_COUNT)
		return;

	OS_Task_t *Task = &OS_TaskTable[TaskId];
	
	/* Disable interrupts before adding signals and moving task between lists */
	OS_InterruptDisable();

	/* Add in new signals */
	Task->SignalReceived |= Signals;

	/* Check if task is waiting */
	if (Task->Status == OS_TASK_STATUS_WAIT)
	{
		/* Check if task now has a signal is is waiting for */
		if (Task->SignalReceived & Task->SignalWait)
		{
			/* Move task to ready list.  Status must follow, or a second
			   signal before the task runs would see WAIT again and unlink a
			   node that may by then be on no list at all. */
			OS_ListRemove(&Task->Node);
			Task->Status = OS_TASK_STATUS_READY;
			OS_ListAddHead(&OS_TaskReadyList, &Task->Node);

			/* No need to dispatch: the scheduler is cooperative, and the
			   task runs when the current one next blocks.  If no task was
			   running, OS_DispatchLocked's WFI loop sees it as soon as this
			   handler returns. */
		}
	}

	/* All done, so re-enable interrupts */
	OS_InterruptEnable();
}


OS_SignalSet_t OS_SignalGet(void)
{
	OS_InterruptDisable();
	OS_SignalSet_t Signals = OS_TaskCurrent->SignalReceived;
	OS_TaskCurrent->SignalReceived = 0;
	OS_InterruptEnable();
	return Signals;
}

OS_Message_t *OS_MessageGet(void)
{
	/* Locked like the send side, so a message may be sent from an
	   interrupt handler.  OS_ListRemoveHead returns NULL on an empty queue. */
	OS_InterruptDisable();
	OS_Message_t *Message = (OS_Message_t *)OS_ListRemoveHead(&OS_TaskCurrent->MessageQueue);
	OS_InterruptEnable();
	return Message;
}

OS_Message_t *OS_MessageWait(void)
{
	OS_Message_t *Message;

	while ((Message = OS_MessageGet()) == NULL)
		OS_SignalWait(OS_SIGNAL_MESSAGE);

	return Message;
}

void OS_MessageSendWithSender(OS_Message_t *Message, OS_TaskId_t Destination, OS_TaskId_t Sender)
{
	OS_Task_t *Task;
	OS_TaskId_t TaskId;

	if (OS_TaskIdIsLocal(Destination))
	{
		TaskId = Destination & 0x1F;
	}
	else
	{
		/* Remote task, send to registered interface task for forwarding */
		TaskId = OS_MessageInterfaceTable[Destination >> 5];
	}

	/* The local ID field is 5 bits but the table is smaller, and an
	   unregistered interface reads as task 0, which nothing initialises.
	   Either would link the message into a list that does not exist
	   (an all-zero queue writes through a NULL pointer).  The message is
	   leaked rather than freed: this layer does not know how it was
	   allocated. */
	PanicFalse(TaskId < OS_TASK_COUNT && OS_TaskTable[TaskId].Handler != NULL);
	if (TaskId >= OS_TASK_COUNT || OS_TaskTable[TaskId].Handler == NULL)
		return;

	Task = &OS_TaskTable[TaskId];

	/* Store sender and destination in message */
	Message->Sender = Sender;
	Message->Destination = Destination;

	/* Add message to queue of destination task */
	OS_InterruptDisable();
	OS_ListAddTail(&Task->MessageQueue, &Message->Node);
	OS_InterruptEnable();

	/* Send signal to wake up task */
	OS_SignalSend(TaskId, OS_SIGNAL_MESSAGE);
}


void OS_MessageSend(OS_Message_t *Message, OS_TaskId_t Destination)
{
	OS_MessageSendWithSender(Message, Destination, OS_TaskCurrent - OS_TaskTable);
}


OS_TaskId_t OS_MessageInterfaceRegister(OS_TaskId_t Task, OS_CpuId_t Cpu)
{
	OS_TaskId_t TaskOld = OS_MessageInterfaceTable[Cpu];
	OS_MessageInterfaceTable[Cpu] = Task;
	return TaskOld;
}
