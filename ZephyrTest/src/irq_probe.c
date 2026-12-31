/* A local, bounded observation of the M7 while TIM5 is waiting for service. */
#include "test.h"
#include "irq_samples.h"
#include <zephyr/irq.h>
#include <zephyr/linker/linker-defs.h>
#include <stm32h7xx_hal.h>
#include <string.h>

#define WATCH DT_NODELABEL(timers7)
#define WINDOW_MS 10000U

BUILD_ASSERT(DT_IRQN(WATCH) == TIM7_IRQn && DT_CHILD_NUM_STATUS_OKAY(WATCH) == 0);
BUILD_ASSERT(DT_PROP(WATCH, st_prescaler) + 1U == WATCH_COUNTS_US);
BUILD_ASSERT(CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC / DT_PROP(DT_NODELABEL(rcc), hpre) ==
	     WATCH_COUNTS_US * USEC_PER_SEC);
BUILD_ASSERT(CONFIG_ZERO_LATENCY_LEVELS == 1 && !IS_ENABLED(CONFIG_PM));

static enum { OFF, BASELINE, OBSERVING } phase;
static uint32_t started, start_frames;
static volatile struct irq_samples samples;

/* Enter directly from the vector table. EXC_RETURN bit 2 selects the stack
 * holding the interrupted exception frame. Get it before a C prologue can
 * move MSP. Tail-branch with LR intact for a normal hardware exception return.
 */
__attribute__((naked)) void tim7_probe_isr(void)
{
	__asm__ volatile("tst lr, #4\n"
			 "ite eq\n"
			 "mrseq r0, msp\n"
			 "mrsne r0, psp\n"
			 "b tim7_probe_sample\n");
}

/* No kernel calls or shared kernel data. Only the private sample array is
 * written here. Thread code touches it with the sampler disabled.
 */
static __attribute__((used, noinline)) void tim7_probe_sample(const struct arch_esf *frame)
{
	TIM7->SR = 0;
	uint32_t status = TIM5->SR;
	uint32_t compare = TIM5->CCR1;
	uint32_t now = TIM5->CNT;
	uint32_t pc = frame->basic.pc;

	/* Retain only code addresses in this image, never register contents. */
	if (pc < (uintptr_t)__text_region_start || pc >= (uintptr_t)__text_region_end) pc = 0;
	irq_sample_record(&samples, now, compare, (status & TIM_SR_CC1IF) != 0,
			  frame->basic.xpsr & xPSR_ISR_Msk, pc, __get_BASEPRI() != 0);
	if (samples.count >= 15000U) TIM7->CR1 = 0; /* Even if main stops polling */
	__DSB();
}

static void observer_on(void)
{
	memset((void *)&samples, 0, sizeof(samples));
	__HAL_RCC_TIM7_CLK_ENABLE();
	__HAL_RCC_TIM7_CLK_SLEEP_ENABLE();
	__HAL_RCC_TIM7_FORCE_RESET();
	__HAL_RCC_TIM7_RELEASE_RESET();
	TIM7->PSC = DT_PROP(WATCH, st_prescaler);
	TIM7->ARR = WATCH_PERIOD_US - 1U;
	TIM7->EGR = TIM_EGR_UG;
	TIM7->SR = 0;
	IRQ_DIRECT_CONNECT(DT_IRQN(WATCH), 0, tim7_probe_isr, IRQ_ZERO_LATENCY);
	NVIC_ClearPendingIRQ(TIM7_IRQn);
	TIM7->DIER = TIM_DIER_UIE;
	irq_enable(TIM7_IRQn);
}

static void observer_off(void)
{
	/* irq_lock() cannot mask a zero-latency interrupt. */
	irq_disable(TIM7_IRQn);
	__DSB();
	__ISB();
	TIM7->CR1 = 0;
	TIM7->DIER = 0;
	TIM7->SR = 0;
	NVIC_ClearPendingIRQ(TIM7_IRQn);
	__HAL_RCC_TIM7_CLK_DISABLE();
}

static const char *context_name(unsigned int vector)
{
	switch ((int)vector - 16) {
	case -16: return "thread";
	case -5: return "SVC";
	case -2: return "PendSV";
	case SDMMC1_IRQn: return "SDMMC1";
	case TIM5_IRQn: return "TIM5";
	case DMA2_Stream0_IRQn: return "camera-DMA";
	case DCMI_IRQn: return "DCMI";
	case LTDC_IRQn: return "LTDC";
	case OTG_HS_IRQn: return "USB-A";
	case OTG_FS_IRQn: return "USB-C";
	case I2C4_EV_IRQn: return "I2C4";
	default: return vector < 16 ? "exception" : "IRQ";
	}
}

static void report_samples(void)
{
	printk("TIM7 samples=%u overdue=%u gaps=%u peak_gap_us=%u\n",
	       samples.count, samples.overdue, samples.gaps, samples.max_gap / WATCH_COUNTS_US);
	for (int rank = 1; rank <= 3; rank++) {
		unsigned int v = 0;

		for (unsigned int i = 1; i < WATCH_VECTORS; i++) {
			if (samples.vector[i].hits > samples.vector[v].hits) v = i;
		}
		struct irq_bucket b = samples.vector[v];

		if (!b.hits) break;
		printk("Late #%d %s vector=%u irq=%d samples=%u basepri=%u worst_us=%u pc=0x%08x\n",
		       rank, context_name(v), v, v < 16 ? -1 : (int)v - 16,
		       b.hits, b.masked, b.worst / WATCH_COUNTS_US, b.pc);
		samples.vector[v].hits = 0;
	}
}

static void begin_window(void)
{
	camera_dma_reset_stats();
	tim5_clock_reset();
	started = k_uptime_get_32();
	start_frames = atomic_get(&frames);
}

bool irq_probe_running(void)
{
	return phase != OFF;
}

void irq_probe_start(void)
{
	if (irq_probe_running()) {
		printk("Wait for End j\n");
		return;
	}
	printk("IRQ test v8.6 / 10 s baseline then 10 s sampled / leave preview running\n");
	printk("Map isr=0x%08x end=0x%08x\n", (uint32_t)(uintptr_t)tim7_probe_isr,
	       (uint32_t)(uintptr_t)__text_region_end);
	phase = BASELINE;
	begin_window();
}

void irq_probe_poll(void)
{
	if (phase == OFF) return;
	uint32_t elapsed = k_uptime_get_32() - started;

	if (elapsed < WINDOW_MS) return;
	if (phase == OBSERVING) observer_off();
	printk("%s ms=%u frames=%u\n", phase == BASELINE ? "Baseline" : "Sampled",
	       elapsed, (uint32_t)atomic_get(&frames) - start_frames);
	tim5_clock_report();
	camera_dma_report();
	if (phase == BASELINE) {
		phase = OBSERVING;
		observer_on();
		printk("IRQ priorities TIM7=%u TIM5=%u DCMI=%u DMA2_Stream0=%u\n",
		       NVIC_GetPriority(TIM7_IRQn), NVIC_GetPriority(TIM5_IRQn),
		       NVIC_GetPriority(DCMI_IRQn), NVIC_GetPriority(DMA2_Stream0_IRQn));
		begin_window();
		TIM7->CR1 = TIM_CR1_CEN;
	} else {
		phase = OFF;
		report_samples();
		printk("End j\n");
	}
}
