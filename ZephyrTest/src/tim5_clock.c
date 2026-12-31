/* GIGA R1 M7, Zephyr 4.5.1. Keep elapsed time in a free-running 32-bit
 * counter. A late interrupt delays the wakeup without losing whole periods.
 */
#include "test.h"
#include <zephyr/init.h>
#include <zephyr/irq.h>
#include <stm32h7xx_hal.h>

#define TIMER DT_CHOSEN(zephyr_system_timer)
#define RCC_NODE DT_NODELABEL(rcc)
#define TIMER_HZ (CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC / DT_PROP(RCC_NODE, hpre))
#define CYCLES_PER_COUNT (CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC / TIMER_HZ)

BUILD_ASSERT(IS_ENABLED(CONFIG_GIGA_TIM5_CLOCK) && IS_ENABLED(CONFIG_TICKLESS_KERNEL));
BUILD_ASSERT(!IS_ENABLED(CONFIG_PM) && !IS_ENABLED(CONFIG_SMP));
BUILD_ASSERT(DT_SAME_NODE(TIMER, DT_NODELABEL(timers5)) && DT_IRQN(TIMER) == TIM5_IRQn);
BUILD_ASSERT(DT_CHILD_NUM_STATUS_OKAY(TIMER) == 0, "Reserve all of TIM5 for the M7");
/* With D2PPRE1 = 2 the H747 timer clock equals HCLK for either TIMPRE. */
BUILD_ASSERT(DT_PROP(RCC_NODE, d1cpre) == 1 && DT_PROP(RCC_NODE, d2ppre1) == 2);
BUILD_ASSERT(DT_PROP(TIMER, st_prescaler) == 0 && TIMER_HZ == 240000000U);
BUILD_ASSERT(TIMER_HZ % CONFIG_SYS_CLOCK_TICKS_PER_SEC == 0);
BUILD_ASSERT(CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC % TIMER_HZ == 0);

static inline uint32_t timer_driver_cycle_get(void)
{
	return TIM5->CNT;
}

static inline void timer_driver_set_compare(uint32_t target)
{
	TIM5->CCR1 = target;
	/* Retire any previous match. Zephyr reads CNT back after this write
	 * and retries if the new deadline has already passed.
	 */
	TIM5->SR = 0;
}

#define TIMER_CORE_BACKEND_COMPARE_EXACT
#define TIMER_CORE_COUNTER_WIDTH 32
#define TIMER_CORE_CYCLES_PER_SEC TIMER_HZ
#define TIMER_CORE_HAVE_CYCLE_GET_32
#define TIMER_CORE_HAVE_CYCLE_GET_64
#include "system_timer_generic.h"

/* Only the public cycle API uses the M7's units. Zephyr schedules directly
 * in TIM5 counts, 24,000 per tick. Uptime requires no correction factor.
 */
uint32_t sys_clock_cycle_get_32(void)
{
	return timer_driver_cycle_get() * CYCLES_PER_COUNT;
}

uint64_t sys_clock_cycle_get_64(void)
{
	return timer_core_cycle_get() * CYCLES_PER_COUNT;
}

static struct latency {
	uint32_t irqs, late_ms, peak;
	uint64_t late_counts;
} window;

static void tim5_isr(const void *arg)
{
	ARG_UNUSED(arg);
	if (!(TIM5->SR & TIM_SR_CC1IF)) {
		return; /* NVIC pending from a superseded comparison */
	}
	uint32_t lag = TIM5->CNT - TIM5->CCR1;

	TIM5->SR = 0;
	window.irqs++;
	if (lag >= TIMER_HZ / 1000U) {
		window.late_ms++;
		window.late_counts += lag;
	}
	window.peak = MAX(window.peak, lag);
	timer_core_announce();
}

static struct latency take_window(void)
{
	unsigned int key = irq_lock();
	struct latency s = window;
	window = (struct latency){0};
	irq_unlock(key);
	return s;
}

void tim5_clock_reset(void)
{
	(void)take_window();
}

void tim5_clock_report(void)
{
	struct latency s = take_window();

	uint32_t mean = s.late_ms ? (uint32_t)(s.late_counts / s.late_ms) : 0;

	printk("TIM5 Hz=%u irqs=%u late_1ms=%u peak_late_us=%u mean_late_us=%u (since boot, t or j)\n",
	       (unsigned)TIMER_HZ, s.irqs, s.late_ms, s.peak / (TIMER_HZ / USEC_PER_SEC),
	       mean / (TIMER_HZ / USEC_PER_SEC));
}

static int tim5_clock_init(void)
{
	/* No SysTick handler in this image. Stop any bootloader tick. */
	SysTick->CTRL = 0;
	SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;
	__HAL_RCC_TIM5_CLK_ENABLE();
	__HAL_RCC_TIM5_CLK_SLEEP_ENABLE();
	__HAL_RCC_TIM5_FORCE_RESET();
	__HAL_RCC_TIM5_RELEASE_RESET();
	TIM5->PSC = 0;
	TIM5->ARR = UINT32_MAX;
	TIM5->EGR = TIM_EGR_UG;
	TIM5->SR = 0;
	/* Reset mode for CC1 is output compare, no preload and no pin drive. */
	IRQ_CONNECT(DT_IRQN(TIMER), DT_IRQ(TIMER, priority), tim5_isr, NULL, 0);
	NVIC_ClearPendingIRQ(TIM5_IRQn);
	TIM5->CR1 = TIM_CR1_CEN;
	timer_core_init();
	TIM5->DIER = TIM_DIER_CC1IE;
	irq_enable(DT_IRQN(TIMER));
	return 0;
}

SYS_INIT(tim5_clock_init, PRE_KERNEL_2, CONFIG_SYSTEM_CLOCK_INIT_PRIORITY);
