/* FreeRTOS port layer for the Panasonic MN103S (AM32) cores of the TruePic
 * VII, as found in the Olympus OM-D E-M10.  Three cores, run as FreeRTOS SMP
 * with the camera's own hardware for the parts that need hardware: `bset` on
 * 0x8FE00000 for the spinlocks and each core's mailbox for the inter-core
 * yield.  See ../notes/openkernel.md. */
#ifndef PORTMACRO_H
#define PORTMACRO_H

#include "board.h"      /* LOCK_TASK / LOCK_ISR and the core's own registers */

#define portCHAR          char
#define portFLOAT         float
#define portDOUBLE        double
#define portLONG          long
#define portSHORT         short
#define portSTACK_TYPE    uint32_t
#define portBASE_TYPE     long

typedef portSTACK_TYPE StackType_t;
typedef long BaseType_t;
typedef unsigned long UBaseType_t;
typedef uint32_t TickType_t;
#define portMAX_DELAY ((TickType_t)0xFFFFFFFFUL)
#define portTICK_TYPE_IS_ATOMIC 1

#define portSTACK_GROWTH      (-1)
#define portTICK_PERIOD_MS    ((TickType_t)1000 / configTICK_RATE_HZ)
#define portBYTE_ALIGNMENT    4
#define portNOP()             __asm__ volatile("nop")
#define portMEMORY_BARRIER()  __asm__ volatile("" ::: "memory")

/* PSW bit 11 is the interrupt enable; bits 10..8 are the level mask. */
#define portDISABLE_INTERRUPTS() __asm__ volatile("and 0xf7ff,psw" ::: "memory")
#define portENABLE_INTERRUPTS()  __asm__ volatile("or 0x800,psw" ::: "memory")

static inline uint32_t ulPortGetPSW(void)
{
	uint32_t v;
	__asm__ volatile("mov psw,%0" : "=d"(v));
	return v;
}

/* Every core reads its own number from the same address. */
#define portGET_CORE_ID() ((BaseType_t)(*(volatile uint32_t *)0x8050u))

#if configNUMBER_OF_CORES > 1

/* In SMP the kernel owns critical-section nesting and the locks, and keeps
 * the nesting count per core in the running task's TCB. */
#define portCRITICAL_NESTING_IN_TCB 1

void vTaskEnterCritical(void);
void vTaskExitCritical(void);
UBaseType_t vTaskEnterCriticalFromISR(void);
void vTaskExitCriticalFromISR(UBaseType_t x);
#define portENTER_CRITICAL()            vTaskEnterCritical()
#define portEXIT_CRITICAL()             vTaskExitCritical()
#define portENTER_CRITICAL_FROM_ISR()   vTaskEnterCriticalFromISR()
#define portEXIT_CRITICAL_FROM_ISR(x)   vTaskExitCriticalFromISR(x)

void vPortLock(uint32_t bit);
void vPortUnlock(uint32_t bit);
#define portGET_TASK_LOCK(c)      vPortLock(LOCK_TASK)
#define portRELEASE_TASK_LOCK(c)  vPortUnlock(LOCK_TASK)
#define portGET_ISR_LOCK(c)       vPortLock(LOCK_ISR)
#define portRELEASE_ISR_LOCK(c)   vPortUnlock(LOCK_ISR)

static inline UBaseType_t uxPortSetInterruptMask(void)
{
	UBaseType_t was = ulPortGetPSW() & 0x800u;
	portDISABLE_INTERRUPTS();
	return was;
}

static inline void vPortClearInterruptMask(UBaseType_t was)
{
	if (was) portENABLE_INTERRUPTS();
}

#define portSET_INTERRUPT_MASK()     uxPortSetInterruptMask()
#define portCLEAR_INTERRUPT_MASK(x)  vPortClearInterruptMask(x)

/* One core yields another through that core's mailbox, which raises its
 * private IRQ 120 — the same register the stock RTOS posts cross-core
 * requests to. */
void vPortYieldCore(BaseType_t xCoreID);
#define portYIELD_CORE(x) vPortYieldCore(x)
#define portYIELD()       vPortYieldCore(portGET_CORE_ID())

BaseType_t xPortInIsr(void);

/* Dispatch disabled on a core (port.c); the µITRON layer's dis_dsp sets it. */
extern volatile uint8_t ucDspOff[NCORES];
#define portCHECK_IF_IN_ISR()  xPortInIsr()
#define portASSERT_IF_IN_ISR() configASSERT(xPortInIsr() == pdFALSE)

#else  /* single core */

extern volatile uint32_t ulPortCriticalNesting;
#define portENTER_CRITICAL()                     \
	do {                                     \
		portDISABLE_INTERRUPTS();        \
		ulPortCriticalNesting++;         \
	} while (0)
#define portEXIT_CRITICAL()                                           \
	do {                                                          \
		if (--ulPortCriticalNesting == 0)                     \
			portENABLE_INTERRUPTS();                      \
	} while (0)
void vPortYield(void);
#define portYIELD() vPortYield()

#endif /* configNUMBER_OF_CORES */

/* An ISR already runs with its own level masked and PSW.IE clear, so the
 * from-ISR mask pair has nothing to do; making it a no-op also keeps the
 * kernel from re-enabling interrupts part-way through a handler. */
#define portSET_INTERRUPT_MASK_FROM_ISR()      0
#define portCLEAR_INTERRUPT_MASK_FROM_ISR(x)   ((void)(x))

#if configNUMBER_OF_CORES > 1
void vTaskSwitchContext(BaseType_t xCoreID);
#define portEND_SWITCHING_ISR(x)                                      \
	do {                                                          \
		if ((x) != 0) vTaskSwitchContext(portGET_CORE_ID());   \
	} while (0)
#else
void vTaskSwitchContext(void);
#define portEND_SWITCHING_ISR(x)                        \
	do {                                            \
		if ((x) != 0) vTaskSwitchContext();     \
	} while (0)
#endif
#define portYIELD_FROM_ISR(x) portEND_SWITCHING_ISR(x)

#define portTASK_FUNCTION_PROTO(f, p) void f(void *p)
#define portTASK_FUNCTION(f, p)       void f(void *p)

#endif
