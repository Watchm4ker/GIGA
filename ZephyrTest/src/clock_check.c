/* Compare kernel time with TIM2, which counts even when an interrupt is late.
 * Both use the board clock tree. The PC provides the independent time base.
 */
#include "test.h"
#include <zephyr/drivers/counter.h>
#include <zephyr/irq.h>
#include <zephyr/timing/timing.h>
#include <stm32h7xx_hal.h>

BUILD_ASSERT(DT_IRQN(DT_NODELABEL(dcmi)) == DCMI_IRQn);
BUILD_ASSERT(DT_IRQ(DT_NODELABEL(dcmi), priority) > CONFIG_CORTEX_M_SYSTICK_INTERRUPT_PRIORITY,
	     "SysTick must be able to preempt the DCMI frame callback");

static const struct device *const ref = DEVICE_DT_GET(DT_NODELABEL(clock_ref));
static int ref_rc = -EAGAIN;
static uint32_t ref_hz, early_us, early_ms;

int clock_check_read(uint32_t *us)
{
	*us = 0;
	return ref_rc ? ref_rc : counter_get_value(ref, us);
}

void clock_check_start(void)
{
	/* Start once, before the networking thread. Never reset a running counter. */
	if (!device_is_ready(ref)) {
		ref_rc = -ENODEV;
		return;
	}
	ref_hz = counter_get_frequency(ref);
	if (ref_hz != USEC_PER_SEC || counter_get_top_value(ref) != UINT32_MAX) {
		ref_rc = -ERANGE;
		return;
	}
	ref_rc = counter_start(ref);
	if (!ref_rc) {
		ref_rc = counter_get_value(ref, &early_us);
		early_ms = k_uptime_get_32();
	}
}

void clock_check_after_wifi(void)
{
	uint32_t now;

	if (!clock_check_read(&now)) {
		early_ms = k_uptime_get_32() - early_ms;
		early_us = now - early_us;
	}
}

/* The continuous-mode driver brackets the FIFO work and full-frame copy
 * with Suspend and Resume in a single, non-reentrant DCMI interrupt.
 * Include the wait inside Suspend. Some callbacks have no free buffer.
 */
static struct {
	uint32_t start, suspended, cycles;
	bool valid;
} sample;

static struct frame_stats {
	uint64_t elapsed_us, suspend_us, kernel_us;
	uint32_t callbacks, peak_us, errors;
} stats;

HAL_StatusTypeDef __real_HAL_DCMI_Suspend(DCMI_HandleTypeDef *handle);
HAL_StatusTypeDef __real_HAL_DCMI_Resume(DCMI_HandleTypeDef *handle);

HAL_StatusTypeDef __wrap_HAL_DCMI_Suspend(DCMI_HandleTypeDef *handle)
{
	sample.valid = clock_check_read(&sample.start) == 0;
	sample.cycles = k_cycle_get_32();
	HAL_StatusTypeDef rc = __real_HAL_DCMI_Suspend(handle);

	sample.valid = sample.valid && rc == HAL_OK && !clock_check_read(&sample.suspended);
	return rc;
}

HAL_StatusTypeDef __wrap_HAL_DCMI_Resume(DCMI_HandleTypeDef *handle)
{
	HAL_StatusTypeDef rc = __real_HAL_DCMI_Resume(handle);
	uint32_t cycles = k_cycle_get_32() - sample.cycles;
	uint32_t end;

	if (sample.valid && rc == HAL_OK && !clock_check_read(&end)) {
		/* Unsigned per-callback deltas tolerate either counter rolling over. */
		uint32_t elapsed = end - sample.start;

		stats.callbacks++;
		stats.elapsed_us += elapsed;
		stats.peak_us = MAX(stats.peak_us, elapsed);
		stats.suspend_us += sample.suspended - sample.start;
		stats.kernel_us += k_cyc_to_us_floor32(cycles);
	} else {
		stats.errors++;
	}
	sample.valid = false;
	return rc;
}

static uint32_t preempt_priority(IRQn_Type irq)
{
	uint32_t preempt, sub;

	NVIC_DecodePriority(NVIC_GetPriority(irq), NVIC_GetPriorityGrouping(), &preempt, &sub);
	return preempt;
}

static void report_frame_timing(void)
{
	/* Only the snapshot needs protection on this single-core image. */
	unsigned int key = irq_lock();
	struct frame_stats s = stats;
	irq_unlock(key);
	uint32_t n = MAX(s.callbacks, 1U);

	printk("IRQ preempt SysTick=%u DCMI=%u (lower runs first)\n",
	       preempt_priority(SysTick_IRQn), preempt_priority(DCMI_IRQn));
	printk("DCMI callbacks=%u mean_us=%u suspend_us=%u kernel_us=%u peak_us=%u errors=%u\n",
	       s.callbacks, (uint32_t)(s.elapsed_us / n), (uint32_t)(s.suspend_us / n),
	       (uint32_t)(s.kernel_us / n), s.peak_us, s.errors);
}

void clock_check_report(void)
{
	/* Never read SysTick->CTRL here. That would clear the driver's COUNTFLAG.
	 * The RCC fields describe the current dividers, not a measured frequency.
	 */
	printk("Clock v8.3 kernel=%u CMSIS=%u ticks/s=%u TIM2=%u Hz rc=%d\n",
	       sys_clock_hw_cycles_per_sec(), (unsigned)SystemCoreClock,
	       CONFIG_SYS_CLOCK_TICKS_PER_SEC, ref_hz, ref_rc);
	printk("RCC SWS=%u PLLsrc=%u M=%u N=%u P=%u D1CFGR=%08x D2CFGR=%08x\n",
	       (unsigned)FIELD_GET(RCC_CFGR_SWS, RCC->CFGR),
	       (unsigned)FIELD_GET(RCC_PLLCKSELR_PLLSRC, RCC->PLLCKSELR),
	       (unsigned)FIELD_GET(RCC_PLLCKSELR_DIVM1, RCC->PLLCKSELR),
	       (unsigned)FIELD_GET(RCC_PLL1DIVR_N1, RCC->PLL1DIVR) + 1U,
	       (unsigned)FIELD_GET(RCC_PLL1DIVR_P1, RCC->PLL1DIVR) + 1U,
	       (unsigned)RCC->D1CFGR, (unsigned)RCC->D2CFGR);
	report_frame_timing();
	if (ref_rc) return;
	printk("Early Wi-Fi kernel=%u ms TIM2=%u us\n", early_ms, early_us);

	/* A short, awake sample only on a local 't'. Interrupts stay enabled.
	 * DWT is a core cycle counter, not a wall clock across sleep.
	 */
	timing_init();
	timing_start();
	uint32_t a, b;
	int rc = clock_check_read(&a);
	timing_t d0 = timing_counter_get();
	uint32_t k0 = k_cycle_get_32();
	k_busy_wait(10000);
	uint32_t cycles = k_cycle_get_32() - k0;
	timing_t d1 = timing_counter_get();
	int end_rc = clock_check_read(&b);
	timing_stop();
	if (rc || end_rc || a == b) {
		printk("TIM2 read failed or stalled (%d, %d)\n", rc, end_rc);
		return;
	}
	printk("Awake TIM2=%u us DWT=%u cycles kernel=%u cycles\n",
	       b - a, (unsigned)timing_cycles_get(&d0, &d1), cycles);
}
