#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/* Three MN103S cores.  The camera's own kernel runs them as three separate
 * kernels with cross-core IPC; this runs them as one SMP kernel and gets the
 * same effect for the camera's model by pinning each task to a core with
 * vTaskCoreAffinitySet, which is what the µITRON layer does with the core
 * number an object id carries. */
#define configNUMBER_OF_CORES           3
#define configUSE_CORE_AFFINITY         1
#define configRUN_MULTIPLE_PRIORITIES   1
#define configUSE_PASSIVE_IDLE_HOOK     0

#define configUSE_PREEMPTION            1
#define configUSE_TIME_SLICING          1
#define configUSE_IDLE_HOOK             1
#define configUSE_TICK_HOOK             0
#define configTICK_RATE_HZ              1000
/* 1..16 is the priority range the camera's own kernel takes, so a µITRON
 * shim on top of this can map priorities one to one. */
#define configMAX_PRIORITIES            16
/* The camera's own interrupt handlers run on the stack of whatever task they
 * interrupt — the idle task included, whose stack is this size — so the
 * spliced build gives every task at least 2 KiB.  768 bytes overflowed IDLE0
 * as soon as the camera's drivers started registering handlers. */
#ifdef SPLICE
#define configMINIMAL_STACK_SIZE        512
#else
#define configMINIMAL_STACK_SIZE        192
#endif
/* The camera's own configuration is 206 task stacks (608 KiB as it sizes
 * them) and 260 message buffers (118 KiB), so the heap has room for all of
 * it and the objects' own structures.  The spliced build has to fit the whole
 * of .bss in the 1.75 MB of block 00 padding it is linked into
 * (board/splice.ld), so its heap is smaller — 760 KiB of it goes on the
 * camera's configuration, which leaves about as much again for what the
 * camera's own code creates while it boots. */
#ifdef SPLICE
#define configTOTAL_HEAP_SIZE           (1536 * 1024)
#else
#define configTOTAL_HEAP_SIZE           (2 * 1024 * 1024)
#endif
#define configMAX_TASK_NAME_LEN         16
#define configUSE_16_BIT_TICKS          0
#define configIDLE_SHOULD_YIELD         1
#define configUSE_MUTEXES               1
#define configUSE_RECURSIVE_MUTEXES     1
#define configUSE_COUNTING_SEMAPHORES   1
#define configUSE_TASK_NOTIFICATIONS    1
#define configCHECK_FOR_STACK_OVERFLOW  2
#define configUSE_MALLOC_FAILED_HOOK    1
#define configSUPPORT_DYNAMIC_ALLOCATION 1
#define configSUPPORT_STATIC_ALLOCATION 0
#define configUSE_TIMERS                1
#define configTIMER_TASK_PRIORITY       (configMAX_PRIORITIES - 2)
#define configTIMER_QUEUE_LENGTH        8
#define configTIMER_TASK_STACK_DEPTH    192
#define configUSE_CO_ROUTINES           0
#define configUSE_TRACE_FACILITY        1
#define configUSE_STATS_FORMATTING_FUNCTIONS 0
#define configSTACK_DEPTH_TYPE          uint32_t

#define INCLUDE_vTaskPrioritySet        1
#define INCLUDE_uxTaskPriorityGet       1
#define INCLUDE_vTaskDelete             1
#define INCLUDE_vTaskSuspend            1
#define INCLUDE_vTaskDelayUntil         1
#define INCLUDE_vTaskDelay              1
#define INCLUDE_xTaskGetSchedulerState  1
#define INCLUDE_uxTaskGetStackHighWaterMark 1
#define INCLUDE_xTaskAbortDelay         1

void vAssertCalled(const char *file, int line);
#define configASSERT(x) \
	do { if (!(x)) vAssertCalled(__FILE__, __LINE__); } while (0)

#endif
