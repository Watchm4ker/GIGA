/* GIGA M7, GC2145 continuous QVGA only. See the two per-source callback
 * renames in CMakeLists.txt and the pinned Zephyr 4.5.1 DCMI driver.
 */
#include "test.h"
#ifdef GIGA_MARS
void camera_dma_report(void) { printk("Camera offline\n"); }
#else
#include <zephyr/drivers/dma/dma_stm32.h>
#include <zephyr/irq.h>
#include <stm32h7xx_hal.h>

#define CAMERA DT_NODELABEL(dcmi)
#define CONTROLLER DT_DMAS_CTLR_BY_IDX(CAMERA, 0)
#define DMA_IRQ DMA2_Stream0_IRQn
#define STOP_LIMIT_MS 500U

BUILD_ASSERT(DT_SAME_NODE(CONTROLLER, DT_NODELABEL(dma2)));
BUILD_ASSERT(DT_DMAS_CELL_BY_IDX(CAMERA, 0, channel) == STM32_DMA_STREAM_OFFSET);
BUILD_ASSERT(DT_IRQ_BY_IDX(CONTROLLER, 0, irq) == DMA_IRQ);
BUILD_ASSERT(DT_IRQ_BY_IDX(CONTROLLER, 0, priority) == DT_IRQ(CAMERA, priority));
BUILD_ASSERT(!DT_PROP(CAMERA, snapshot_mode) && !IS_ENABLED(CONFIG_DCACHE));
BUILD_ASSERT(FRAME_BYTES % 32 == 0 && FRAME_BYTES / 4 <= UINT16_MAX);
BUILD_ASSERT(CONFIG_SRAM_BASE_ADDRESS == 0x24000000U);

/* Ordinary BSS is DMA-accessible AXI SRAM. LTDC and the preview remain in
 * external SDRAM. Never hand DMA a pointer obtained from a fault register.
 */
uint8_t __aligned(32) camera_dma_frame[FRAME_BYTES];
void giga_dcmi_frame(DCMI_HandleTypeDef *h);

static struct camera_stats {
	uint32_t faults, overrun, sync, transfer, fifo, direct, discarded;
	uint32_t restarts, peak_ms;
} stats;
static uint32_t total, last_dcmi, last_dma, last_words;
static int failed;
static DCMI_HandleTypeDef *pending;
static uint32_t requested;

void HAL_DCMI_FrameEventCallback(DCMI_HandleTypeDef *h)
{
	/* HAL can deliver FRAME in the same interrupt as an overrun while
	 * the asynchronous DMA abort is still waiting for its own IRQ.
	 */
	if (pending || h->State == HAL_DCMI_STATE_ERROR ||
	    h->DMA_Handle->State == HAL_DMA_STATE_ABORT) {
		stats.discarded++;
		return;
	}
	giga_dcmi_frame(h);
}

void HAL_DCMI_ErrorCallback(DCMI_HandleTypeDef *h)
{
	/* These two IRQs share a priority. Leave TIM5, USB and the radio
	 * running while the peripheral finishes the capture-stop request.
	 */
	irq_disable(DCMI_IRQn);
	irq_disable(DMA_IRQ);
	last_dcmi = h->ErrorCode;
	last_dma = h->DMA_Handle->ErrorCode;
	last_words = DMA2_Stream0->NDTR;
	total++;
	stats.faults++;
	stats.overrun += !!(last_dcmi & HAL_DCMI_ERROR_OVR);
	stats.sync += !!(last_dcmi & HAL_DCMI_ERROR_SYNC);
	stats.transfer += !!(last_dma & HAL_DMA_ERROR_TE);
	stats.fifo += !!(last_dma & HAL_DMA_ERROR_FE);
	stats.direct += !!(last_dma & HAL_DMA_ERROR_DME);
	h->Instance->CR &= ~DCMI_CR_CAPTURE;
	requested = k_uptime_get_32();
	pending = h;
}

static int halt_camera(DCMI_HandleTypeDef *h, int rc)
{
	/* A failed restart is terminal until reset. Keep both IRQs masked. */
	__HAL_DCMI_DISABLE(h);
	if (h->DMA_Handle->State == HAL_DMA_STATE_BUSY) {
		(void)HAL_DMA_Abort(h->DMA_Handle);
	}
	pending = NULL;
	failed = rc;
	return rc;
}

/* Called once per main loop. Only the main thread touches the stream
 * during recovery. Return 1 while draining, 0 when ready or a latched error.
 */
int camera_dma_poll(void)
{
	unsigned int key = irq_lock();
	DCMI_HandleTypeDef *h = pending;
	irq_unlock(key);

	if (!h) return failed;
	uint32_t ms = k_uptime_get_32() - requested;

	if (h->Instance->CR & DCMI_CR_CAPTURE) {
		if (ms < STOP_LIMIT_MS) return 1;
		return halt_camera(h, -ETIMEDOUT);
	}
	stats.peak_ms = MAX(stats.peak_ms, ms);
	/* CAPTURE is low and neither camera ISR can re-enable it. The HAL
	 * can now finish its normal stop without waiting another frame.
	 */
	if (HAL_DCMI_Stop(h) != HAL_OK || h->DMA_Handle->State != HAL_DMA_STATE_READY ||
	    DMA2_Stream0->M0AR != (uint32_t)(uintptr_t)camera_dma_frame) {
		return halt_camera(h, -EIO);
	}
	/* Drop only stale events from the aborted transfer. The HAL enables
	 * FRAME on DMA completion of the next full buffer.
	 */
	__HAL_DCMI_DISABLE_IT(h, DCMI_IT_FRAME);
	__HAL_DCMI_CLEAR_FLAG(h, DCMI_FLAG_FRAMERI | DCMI_FLAG_OVRRI | DCMI_FLAG_ERRRI |
				DCMI_FLAG_LINERI | DCMI_FLAG_VSYNCRI);
	NVIC_ClearPendingIRQ(DCMI_IRQn);
	NVIC_ClearPendingIRQ(DMA_IRQ);
	h->ErrorCode = HAL_DCMI_ERROR_NONE;
	if (HAL_DCMI_Start_DMA(h, DCMI_MODE_CONTINUOUS, (uint32_t)(uintptr_t)camera_dma_frame,
			       FRAME_BYTES / 4) != HAL_OK) {
		return halt_camera(h, -EIO);
	}
	/* An immediate new fault must be able to mask both lines together.
	 * Do not let it run between the two enables.
	 */
	key = irq_lock();
	stats.restarts++;
	pending = NULL;
	irq_enable(DMA_IRQ);
	irq_enable(DCMI_IRQn);
	irq_unlock(key);
	return 0;
}

void camera_dma_reset_stats(void)
{
	unsigned int key = irq_lock();
	stats = (struct camera_stats){0};
	irq_unlock(key);
}

void camera_dma_report(void)
{
	unsigned int key = irq_lock();
	struct camera_stats s = stats;
	uint32_t count = total, dcmi = last_dcmi, dma = last_dma, words = last_words;
	bool waiting = pending != NULL;
	bool internal = DMA2_Stream0->M0AR == (uint32_t)(uintptr_t)camera_dma_frame;
	stats = (struct camera_stats){0};
	irq_unlock(key);

	printk("Camera DMA target=%s faults=%u overrun=%u sync=%u TE=%u FE=%u DME=%u discarded=%u\n",
	       internal ? "AXI" : "other", s.faults, s.overrun, s.sync, s.transfer,
	       s.fifo, s.direct, s.discarded);
	printk("Recovery restarts=%u waiting=%u peak_ms=%u rc=%d total=%u last_dcmi=0x%x last_dma=0x%x remaining=%u\n",
	       s.restarts, waiting, s.peak_ms, failed, count, dcmi, dma, words);
}
#endif
