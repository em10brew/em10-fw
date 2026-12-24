/* A demonstration load for the open kernel on the E-M10's SoC: three tasks at
 * two priorities, a queue and a mutex between them, driven by the camera's own
 * hardware timer.  Everything it prints comes out of the debug console pad the
 * camera's shell uses, so em10emu shows it as [uart0]. */
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "board.h"
#include "itron.h"
#include "abi.h"

static QueueHandle_t xWork;
static SemaphoreHandle_t xPrint;

static void lock(void)   { xSemaphoreTake(xPrint, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(xPrint); }

static void stamp(const char *who)
{
	kputs("[t=");
	kputu((uint32_t)xTaskGetTickCount());
	kputs("ms cpu");
	kputu(board_core_id());
	kputs("] ");
	kputs(who);
}

/* Three tasks, one pinned to each core, hammering one counter under one
 * mutex: if the cross-core lock were wrong the total would come up short. */
#define SHARE_EACH 2000
static volatile uint32_t ulShared;
static SemaphoreHandle_t xShareDone;

static void vShareTask(void *pv)
{
	(void)pv;
	for (int i = 0; i < SHARE_EACH; i++) {
		xSemaphoreTake(xPrint, portMAX_DELAY);
		ulShared++;
		xSemaphoreGive(xPrint);
	}
	xSemaphoreGive(xShareDone);
	vTaskDelete(NULL);
}

/* The interrupt-registration facility, proved with a second timer channel at
 * level 2 — above the kernel's own level 4.  It also measures the dispatch
 * depth it is entered at, which is how the port's claim that nothing nests is
 * checked rather than assumed: a handler runs with PSW.IE clear, so a
 * higher-level interrupt waits for the current one to return. */
static volatile uint32_t ulAuxIrq;
extern volatile uint32_t ulIsrNest[NCORES];       /* port/port.c */
static volatile uint32_t ulAuxNest;

static void vAuxIsr(unsigned irq, void *arg)
{
	uint32_t n = ulIsrNest[board_core_id()];
	(void)irq; (void)arg;
	REG(TIMER_IST) = 1u << (AUX_CH - 1);
	ulAuxIrq++;
	if (n > ulAuxNest) ulAuxNest = n;
}

static void vIrqCheck(void)
{
	board_timer_start(AUX_CH, 1000);                  /* 1 kHz */
	board_irq_register(TIMER_IRQ(AUX_CH), 0, 2, vAuxIsr, NULL);
	vTaskDelay(pdMS_TO_TICKS(200));
	board_irq_unregister(TIMER_IRQ(AUX_CH), 0);
	board_timer_stop(AUX_CH);
	lock();
	kputs("irq: IRQ ");
	kputu(TIMER_IRQ(AUX_CH));
	kputs(" at level 2 fired ");
	kputu(ulAuxIrq);
	kputs(" times in 200 ms (want ~200), counted ");
	kputu(board_irq_count(TIMER_IRQ(AUX_CH)));
	kputs(" by the dispatcher, entered at depth ");
	kputu(ulAuxNest);
	kputs(ulAuxNest == 1 ? " (nothing nests)\n" : " (NESTED)\n");
	unlock();
	vTaskDelay(pdMS_TO_TICKS(50));
	lock();
	kputs(ulAuxIrq == board_irq_count(TIMER_IRQ(AUX_CH))
	      ? "irq: stopped cleanly after unregister\n"
	      : "irq: FAIL counts disagree\n");
	unlock();
}

static void vShareCheck(void)
{
	xShareDone = xSemaphoreCreateCounting(NCORES, 0);
	for (unsigned c = 0; c < NCORES; c++) {
		TaskHandle_t h;
		xTaskCreate(vShareTask, "share", 192, NULL, 4, &h);
		vTaskCoreAffinitySet(h, 1u << c);
	}
	for (unsigned c = 0; c < NCORES; c++)
		xSemaphoreTake(xShareDone, portMAX_DELAY);
	lock();
	kputs("smp: ");
	kputu(ulShared);
	kputs(ulShared == NCORES * SHARE_EACH ? " == " : " != ");
	kputu(NCORES * SHARE_EACH);
	kputs(" increments across 3 cores under one mutex\n");
	unlock();
}

/* Produces work for the higher-priority consumer, which preempts it. */
static void vProducer(void *pv)
{
	uint32_t n = 0;
	(void)pv;
	for (;;) {
		vTaskDelay(pdMS_TO_TICKS(100));
		n++;
		lock();
		stamp("producer: send ");
		kputu(n);
		kputc('\n');
		unlock();
		xQueueSend(xWork, &n, 0);
	}
}

/* Higher priority than the producer, so it runs the moment a message lands. */
static void vConsumer(void *pv)
{
	uint32_t n;
	(void)pv;
	for (;;) {
		if (xQueueReceive(xWork, &n, portMAX_DELAY) == pdTRUE) {
			lock();
			stamp("consumer: got ");
			kputu(n);
			kputs(", stack left ");
			kputu(uxTaskGetStackHighWaterMark(NULL));
			kputs(", heap ");
			kputu((uint32_t)xPortGetFreeHeapSize());
			kputc('\n');
			unlock();
		}
	}
}

/* The µITRON layer's self-test, run once at the highest priority in use. */
void itron_selftest(void);

/* The camera's own kernel configuration, instantiated on this kernel. */
struct cam_result { unsigned tsk, sem, flg, mbf, dtq, mbx, failed, floored;
                    uint32_t heap_before, heap_after; };
void cam_config_create(struct cam_result *r);
void cam_config_check(void);

static void vCameraConfig(void)
{
	static struct cam_result r;

	cam_config_create(&r);
	lock();
	kputs("cam: created ");
	kputu(r.tsk);
	kputs(" tasks, ");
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
	kputs(" refused, ");
	kputu(r.floored);
	kputs(" stacks grown to the minimum), ");
	kputu((r.heap_before - r.heap_after) / 1024);
	kputs(" KiB of heap\n");
	cam_config_check();
	unlock();
}

static void vSelfTest(void *pv)
{
	(void)pv;
	/* The camera's configuration goes in first, so it gets the ids it
	 * really has and the self-test's own objects land above them. */
	vCameraConfig();
	itron_selftest();
	abi_selftest();
	vShareCheck();
	vIrqCheck();
	vTaskDelete(NULL);
}

static void vTicker(void *pv)
{
	(void)pv;
	for (;;) {
		vTaskDelay(pdMS_TO_TICKS(250));
		lock();
		stamp("ticker\n");
		unlock();
	}
}

void kmain(void)
{
	board_core_init();
	kputs("\nopen kernel on the E-M10 (TruePic VII, MN103S)\n");
	kputs("FreeRTOS ");
	kputs(tskKERNEL_VERSION_NUMBER);
	kputs(", ");
	kputu(configNUMBER_OF_CORES);
	kputs(" cores, tick ");
	kputu(configTICK_RATE_HZ);
	kputs(" Hz\n");

	itron_init();
	abi_init();
	xWork = xQueueCreate(4, sizeof(uint32_t));
	xPrint = xSemaphoreCreateMutex();
	configASSERT(xWork && xPrint);

	/* Pinned one per core, the way the camera's own tasks are: its object
	 * ids carry the core that owns them. */
	TaskHandle_t h;
	xTaskCreate(vSelfTest, "selftest", 384, NULL, 5, NULL);
	xTaskCreate(vConsumer, "consumer", 256, NULL, 3, &h);
	vTaskCoreAffinitySet(h, 1u << 0);
	xTaskCreate(vProducer, "producer", 256, NULL, 2, &h);
	vTaskCoreAffinitySet(h, 1u << 1);
	xTaskCreate(vTicker, "ticker", 256, NULL, 2, &h);
	vTaskCoreAffinitySet(h, 1u << 2);

	kputs("starting the scheduler\n");
	vTaskStartScheduler();
	kputs("scheduler returned: out of heap\n");
	for (;;) { }
}

/* The idle task halts the core (CPUM bit 3), the way the camera's own idle
 * tasks do; em10emu then jumps virtual time to the next timer event. */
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
	for (;;) { }
}

void vApplicationMallocFailedHook(void)
{
	kputs("\n*** out of heap\n");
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
	for (;;) { }
}
