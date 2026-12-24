/* The spliced load: this kernel under the camera's own software.
 *
 * Where main.c is a demonstration — three tasks of its own and the
 * self-tests — this is the harness.  It is reached from c_start's last call
 * (board/splice.S) with everything the camera's boot does before its kernel
 * already done, creates the camera's whole configuration with the camera's
 * real task entry points, and starts the scheduler; the three TA_ACT tasks,
 * BOOT_CPU0 / BOOT_CPU1 / BOOT_CPU2, then carry the camera's own boot on,
 * one per core.
 *
 * Every entry point of the stock kernel that this one does not answer yet has
 * a trap stub at it (abi/traps.S), so what comes out of the console is the
 * camera naming the service calls it wants, in the order it wants them, with
 * the arguments it passes.  That list is the work that is left, measured
 * instead of guessed.
 *
 * It is not expected to boot a camera: 77 of the 90 entry points answer E_OK
 * and do nothing.  It is expected to say what to implement next. */
#include "FreeRTOS.h"
#include "task.h"
#include "board.h"
#include "itron.h"
#include "abi.h"

struct cam_result { unsigned tsk, sem, flg, mbf, dtq, mbx, failed, floored;
                    uint32_t heap_before, heap_after; };
void cam_config_create(struct cam_result *r);

/* Where the camera's own tasks are.
 *
 * Every task carries the camera's name for it (config/camera.c puts it in the
 * TCB), so this is the picture of a boot: which tasks are running or ready,
 * and how many are waiting, dormant or gone.  A boot that stops with nothing
 * trapped stops *somewhere*, and this is what says where — the tasks that
 * are still moving, and the ones that should be and are not. */
#define SNAP_MAX 280

static void vSnapshot(void)
{
	static TaskStatus_t st[SNAP_MAX];
	unsigned n = uxTaskGetSystemState(st, SNAP_MAX, NULL);
	unsigned ready = 0, blocked = 0, susp = 0, run = 0, dead = 0;

	for (unsigned i = 0; i < n; i++)
		switch (st[i].eCurrentState) {
		case eRunning:   run++; break;
		case eReady:     ready++; break;
		case eBlocked:   blocked++; break;
		case eSuspended: susp++; break;
		default:         dead++; break;
		}
	kputs("[tasks] ");
	kputs(xTaskGetSchedulerState() == taskSCHEDULER_SUSPENDED
	      ? "SCHEDULER SUSPENDED " : "");
	kputs("t=");
	kputu((uint32_t)xTaskGetTickCount());
	kputs("ms  ");
	kputu(run);
	kputs(" running, ");
	kputu(ready);
	kputs(" ready, ");
	kputu(blocked);
	kputs(" waiting, ");
	kputu(susp);
	kputs(" dormant, ");
	kputu(dead);
	kputs(" gone;");
	for (unsigned c = 0; c < NCORES; c++) {
		kputs(" cpu");
		kputu(c);
		kputc('=');
		kputs(pcTaskGetName(xTaskGetCurrentTaskHandleForCore(c)));
		if (ucDspOff[c]) kputs("(nodsp)");
	}
	kputc(':');
	for (unsigned i = 0; i < n; i++) {
		if (st[i].eCurrentState != eRunning && st[i].eCurrentState != eReady)
			continue;
		kputc(' ');
		kputs(st[i].pcTaskName);
		kputc(st[i].eCurrentState == eRunning ? '*' : '+');
	}
	kputc('\n');
}

/* The traps and the task picture, once a second each. */
static void vTrapWatch(void *pv)
{
	(void)pv;
	for (;;) {
		vTaskDelay(pdMS_TO_TICKS(1000));
		abi_trap_summary();
		vSnapshot();
	}
}

void ksplice_main(void)
{
	static struct cam_result r;

	board_core_init();
	kputs("\nopen kernel spliced into the E-M10's own firmware\n");
	kputs("FreeRTOS ");
	kputs(tskKERNEL_VERSION_NUMBER);
	kputs(", ");
	kputu(configNUMBER_OF_CORES);
	kputs(" cores, tick ");
	kputu(configTICK_RATE_HZ);
	kputs(" Hz, heap ");
	kputu(configTOTAL_HEAP_SIZE / 1024);
	kputs(" KiB\n");

	itron_init();
	abi_init();

	cam_config_create(&r);
	kputs("splice: created ");
	kputu(r.tsk);
	kputs(" tasks (the camera's own entry points), ");
	kputu(r.sem);
	kputs(" semaphores, ");
	kputu(r.flg);
	kputs(" event flags, ");
	kputu(r.mbf);
	kputs(" message buffers, ");
	kputu(r.dtq);
	kputs(" data queues, ");
	kputu(r.mbx);
	kputs(" mailboxes (");
	kputu(r.failed);
	kputs(" refused), ");
	kputu((configTOTAL_HEAP_SIZE - (uint32_t)xPortGetFreeHeapSize()) / 1024);
	kputs(" KiB of heap, ");
	kputu((uint32_t)xPortGetFreeHeapSize() / 1024);
	kputs(" KiB left\n");

	xTaskCreate(vTrapWatch, "trapwatch", 1024, NULL, 1, NULL);

	kputs("splice: starting the scheduler; the camera's boot tasks take it from here\n");
	vTaskStartScheduler();
	kputs("splice: the scheduler returned, which means the heap ran out\n");
	for (;;) { }
}

/* The idle task halts the core (CPUM bit 3), as the camera's own idle tasks
 * do; em10emu then jumps virtual time to the next timer event. */
void vApplicationIdleHook(void)
{
	REG(0x8040) = 8;
}

void vApplicationStackOverflowHook(TaskHandle_t t, char *name)
{
	(void)t;
	kputs("\n*** stack overflow in ");
	kputs(name);
	kputc('\n');
	abi_trap_summary();
	for (;;) { }
}

void vApplicationMallocFailedHook(void)
{
	kputs("\n*** out of heap\n");
	abi_trap_summary();
	for (;;) { }
}

void vAssertCalled(const char *file, int line)
{
	portDISABLE_INTERRUPTS();
	kputs("\n*** assert ");
	kputs(file);
	kputc(':');
	kputu((uint32_t)line);
	kputc('\n');
	abi_trap_summary();
	for (;;) { }
}
