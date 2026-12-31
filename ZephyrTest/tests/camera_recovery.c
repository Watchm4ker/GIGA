/* Drive the production callbacks without an STM32 or a sensor. The linked
 * M7 tests check the real device tree, DMA buffers and IRQ vector table.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef unsigned atomic_t;
typedef struct { uint32_t CR, IER, ICR; } registers;
typedef struct { uint32_t State, ErrorCode; } DMA_HandleTypeDef;
typedef struct {
	registers *Instance;
	DMA_HandleTypeDef *DMA_Handle;
	uint32_t State, ErrorCode;
} DCMI_HandleTypeDef;
static struct { uint32_t M0AR, NDTR; } stream;
static registers regs;
static DMA_HandleTypeDef dma;
static DCMI_HandleTypeDef camera = {&regs, &dma, 0, 0};
static bool isr, locked, masked[2], cleared[2];
static uint32_t now, started, stopped, forwarded, aborted;
static int fail_start, fail_stop;

enum { DCMI_IRQn, DMA2_Stream0_IRQn };
enum { HAL_OK, HAL_DMA_STATE_READY, HAL_DMA_STATE_BUSY, HAL_DMA_STATE_ABORT,
       HAL_DCMI_STATE_ERROR };
enum { HAL_DCMI_ERROR_NONE = 0, HAL_DCMI_ERROR_OVR = 1, HAL_DCMI_ERROR_SYNC = 2,
       HAL_DMA_ERROR_TE = 1, HAL_DMA_ERROR_FE = 2, HAL_DMA_ERROR_DME = 4 };
enum { DCMI_MODE_CONTINUOUS = 0, DCMI_CR_CAPTURE = 1, DCMI_IT_FRAME = 1,
       DCMI_FLAG_FRAMERI = 1, DCMI_FLAG_OVRRI = 2, DCMI_FLAG_ERRRI = 4,
       DCMI_FLAG_LINERI = 8, DCMI_FLAG_VSYNCRI = 16 };
#define DMA2_Stream0 (&stream)
#define BUILD_ASSERT(...)
#define __aligned(n) __attribute__((aligned(n)))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define __HAL_DCMI_DISABLE(h) ((h)->Instance->CR = 0)
#define __HAL_DCMI_DISABLE_IT(h, bits) ((h)->Instance->IER &= ~(bits))
#define __HAL_DCMI_CLEAR_FLAG(h, bits) ((h)->Instance->ICR = (bits))
#define printk printf
static uint32_t k_uptime_get_32(void) { return now; }
static unsigned irq_lock(void) { assert(!locked); locked = true; return 1; }
static void irq_unlock(unsigned key) { assert(key && locked); locked = false; }
static void irq_disable(unsigned n) { assert(isr); masked[n] = true; }
static void irq_enable(unsigned n) { assert(started && !isr && locked); masked[n] = false; }
static void NVIC_ClearPendingIRQ(unsigned n) { assert(masked[n]); cleared[n] = true; }
static void HAL_DMA_Abort(DMA_HandleTypeDef *d) { assert(!isr && d == &dma); aborted++; }
static int HAL_DCMI_Stop(DCMI_HandleTypeDef *h)
{
	assert(!isr && !locked && masked[0] && masked[1] && h == &camera);
	assert(!(regs.CR & DCMI_CR_CAPTURE));
	stopped++;
	dma.State = HAL_DMA_STATE_READY;
	return fail_stop;
}
static int HAL_DCMI_Start_DMA(DCMI_HandleTypeDef *h, uint32_t mode, uint32_t dst, uint32_t n)
{
	assert(!isr && !locked && masked[0] && masked[1] && cleared[0] && cleared[1]);
	assert(h == &camera && !h->ErrorCode && !(regs.IER & DCMI_IT_FRAME) && regs.ICR == 31);
	assert(mode == DCMI_MODE_CONTINUOUS && dst == stream.M0AR && n == 38400);
	started++;
	return fail_start;
}
void giga_dcmi_frame(DCMI_HandleTypeDef *h) { assert(h == &camera); forwarded++; }

#include "camera_dma.c"

static void fault(unsigned dcmi_error, unsigned dma_error)
{
	assert(!masked[0] && !masked[1] && !pending);
	regs = (registers){DCMI_CR_CAPTURE, 31, 0};
	stream.M0AR = (uint32_t)(uintptr_t)camera_dma_frame;
	stream.NDTR = 1234;
	camera.ErrorCode = dcmi_error;
	dma.ErrorCode = dma_error;
	isr = true;
	HAL_DCMI_ErrorCallback(&camera);
	isr = false;
	assert(masked[0] && masked[1] && pending && !(regs.CR & DCMI_CR_CAPTURE));
	assert(last_words == 1234 && last_dcmi == dcmi_error && last_dma == dma_error);
}

int main(void)
{
	HAL_DCMI_FrameEventCallback(&camera);
	camera.State = HAL_DCMI_STATE_ERROR;
	HAL_DCMI_FrameEventCallback(&camera);
	camera.State = 0;
	dma.State = HAL_DMA_STATE_ABORT;
	HAL_DCMI_FrameEventCallback(&camera);
	assert(forwarded == 1 && stats.discarded == 2);
	dma.State = HAL_DMA_STATE_READY;
	now = UINT32_MAX - 50;
	fault(HAL_DCMI_ERROR_OVR, 0);
	HAL_DCMI_FrameEventCallback(&camera);
	assert(forwarded == 1 && stats.discarded == 3);
	regs.CR |= DCMI_CR_CAPTURE; /* hardware defers the clear until end of frame */
	for (int i = 0; i < 123; i++, now++) assert(camera_dma_poll() == 1);
	assert(!started && !stopped && stats.overrun == 1);
	regs.CR = 0;
	assert(!camera_dma_poll() && !camera_dma_poll() && started == 1 && stopped == 1);
	assert(stats.peak_ms == 123 && stats.restarts == 1 && !masked[0] && !masked[1]);
	camera_dma_reset_stats();
	fault(HAL_DCMI_ERROR_SYNC, HAL_DMA_ERROR_TE | HAL_DMA_ERROR_FE | HAL_DMA_ERROR_DME);
	assert(!camera_dma_poll() && total == 2 && stats.faults == 1 && !stats.overrun);
	assert(stats.sync == 1 && stats.transfer == 1 && stats.fifo == 1 && stats.direct == 1);
	camera_dma_report();
	assert(!stats.faults && total == 2);

	for (int trial = 0; trial < 4; trial++) {
		/* A latched failure requires a reset between trials. */
		failed = 0;
		started = stopped = 0;
		masked[0] = masked[1] = cleared[0] = cleared[1] = false;
		fail_stop = trial == 1;
		fail_start = trial == 2;
		dma.State = HAL_DMA_STATE_BUSY;
		fault(HAL_DCMI_ERROR_OVR, 0);
		if (trial == 0) {
			regs.CR |= DCMI_CR_CAPTURE;
			now += 499;
			assert(camera_dma_poll() == 1);
			now++;
		}
		if (trial == 3) stream.M0AR ^= 32U;
		int rc = trial == 0 ? -ETIMEDOUT : -EIO;
		assert(camera_dma_poll() == rc && camera_dma_poll() == rc);
		assert(masked[0] && masked[1] && !pending && !locked);
		assert(stopped == (trial != 0) && started == (trial == 2));
	}
	assert(aborted == 1);
}
