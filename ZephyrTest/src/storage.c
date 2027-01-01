/* The USB-A host and FatFs run exclusively on this thread. */
#include "test.h"
#ifdef GIGA_TERMINAL
#include "terminal.h"
static atomic_t operation;
bool storage_busy(void) { return atomic_get(&operation) != 0; }
#endif
#include <zephyr/drivers/gpio.h>
#include <stm32h7xx_hal.h>
#include <tusb.h>
#include <string.h>

BUILD_ASSERT(!IS_ENABLED(CONFIG_DCACHE), "USB-A DMA buffers require cache maintenance if enabled");
K_MSGQ_DEFINE(commands, 1, 1, 1);
static K_THREAD_STACK_DEFINE(stack, 7168);
static struct k_thread thread;
static uint8_t device;
static uint32_t insertion, session;
static bool failed, busy, success;
static uint8_t __aligned(32) bounce[IO_BYTES];
#ifdef GIGA_MARS
static uint16_t __aligned(32) Z_GENERIC_SECTION(SDRAM1) snapshot[4096];
#else
static uint16_t __aligned(32) Z_GENERIC_SECTION(SDRAM1) snapshot[WIDTH * HEIGHT];
#endif
atomic_t usb_ready, saved;
enum { STARTING, NO_DRIVE, DETECTED, INIT_ERROR, TIMEOUT, IO_ERROR };
static atomic_t state;
enum msc_phase { COMMAND, DATA, STATUS };
static struct {
	enum msc_phase phase;
	bool write;
	uint32_t sector, count, bytes, start;
} io;

static bool usb_dma(void)
{
	return (USB1_OTG_HS->GAHBCFG & USB_OTG_GAHBCFG_DMAEN) != 0;
}

const char *storage_state(void)
{
	static const char *const names[] = {
		"starting", "no-drive", "detected", "init-error", "timeout", "io-error"
	};
	return atomic_get(&usb_ready) ? "mounted" : names[atomic_get(&state)];
}

uint32_t tusb_time_millis_api(void) { return k_uptime_get_32(); }
void tusb_time_delay_ms_api(uint32_t ms) { k_msleep(ms); }

static void host_irq(const void *arg)
{
	tuh_int_handler(1, true);
}

static bool host_init(void)
{
	const struct device *a = DEVICE_DT_GET(DT_NODELABEL(gpioa));
	if (!device_is_ready(a) || gpio_pin_configure(a, 15, GPIO_OUTPUT_INACTIVE))
		return false;
	/* USB-C uses OTG_FS and has already selected the shared 48 MHz source.
	 * OTG_HS uses its embedded FS PHY, PB14/15 AF12, VBUS switch PA15. */
	__HAL_RCC_GPIOB_CLK_ENABLE();
	__HAL_RCC_USB1_OTG_HS_CLK_ENABLE();
	MODIFY_REG(GPIOB->AFR[1], 0xff000000u, 0xcc000000u);
	CLEAR_BIT(GPIOB->PUPDR, 0xf0000000u);
	CLEAR_BIT(GPIOB->OTYPER, BIT(14) | BIT(15));
	SET_BIT(GPIOB->OSPEEDR, 0xf0000000u);
	MODIFY_REG(GPIOB->MODER, 0xf0000000u, 0xa0000000u);
	IRQ_CONNECT(OTG_HS_IRQn, 3, host_irq, NULL, 0);
	if (!tuh_init(1)) return false;
	return gpio_pin_set(a, 15, 1) == 0;
}

void tuh_msc_mount_cb(uint8_t addr)
{
	device = addr;
	if (!failed) atomic_set(&state, DETECTED);
	insertion++;
	atomic_clear(&usb_ready);
	printk("USB-A enumerated, block bytes=%u sectors=%u. Send u to probe exFAT/FAT32.\n",
	       (unsigned)tuh_msc_get_block_size(addr, 0), (unsigned)tuh_msc_get_block_count(addr, 0));
}

void tuh_msc_umount_cb(uint8_t addr)
{
	device = 0;
	if (!failed) atomic_set(&state, NO_DRIVE);
	insertion++;
	atomic_clear(&usb_ready);
	printk("USB-A removed\n");
}

static bool complete(uint8_t addr, const tuh_msc_complete_data_t *cb)
{
	success = busy && !failed && addr == device && cb->cbw && cb->csw &&
		  cb->csw->signature == MSC_CSW_SIGNATURE &&
		  cb->csw->tag == cb->cbw->tag && cb->csw->status == MSC_CSW_STATUS_PASSED &&
		  cb->csw->data_residue == 0;
	if (!success && cb->csw)
		printk("USB-A CSW status=%u residue=%u\n", cb->csw->status,
		       (unsigned)cb->csw->data_residue);
	busy = false;
	return true;
}

static void stop_io(const char *reason, bool timeout)
{
	static const char *const phases[] = {"command", "data", "status"};
	/* Never reuse bounce or submit another command after ambiguous completion. */
	failed = true;
	busy = false;
	atomic_clear(&usb_ready);
	atomic_set(&state, timeout ? TIMEOUT : IO_ERROR);
	printk("USB-A %s %s LBA=%u blocks=%u bytes=%u phase=%s file=%s elapsed=%u ms DMA=%d\n",
	       reason, io.write ? "WRITE10" : "READ10", io.sector, io.count, io.bytes,
	       phases[io.phase], media_activity(), k_uptime_get_32() - io.start, usb_dma());
	printk("USB-A stopped. Reset before another probe. Check the drive before writing.\n");
}

/* TinyUSB 0.20 advances to status even after an unsuccessful data phase.
 * Check all three completions for our READ/WRITE(10) commands. Enumeration
 * and other class traffic continue through the original callback.
 */
extern __typeof__(msch_xfer_cb) __real_msch_xfer_cb;
bool __wrap_msch_xfer_cb(uint8_t addr, uint8_t ep, xfer_result_t result, uint32_t length)
{
	if (failed) return false;
	if (!busy || addr != device) return __real_msch_xfer_cb(addr, ep, result, length);
	bool in = io.phase == STATUS || (io.phase == DATA && !io.write);
	uint32_t expected = io.phase == COMMAND ? sizeof(msc_cbw_t) :
			    io.phase == DATA ? io.bytes : sizeof(msc_csw_t);
	if (result != XFER_RESULT_SUCCESS || length != expected || !!(ep & TUSB_DIR_IN_MASK) != in) {
		printk("USB-A endpoint=%02x result=%d received=%u expected=%u\n",
		       ep, result, length, expected);
		stop_io("transfer error", false);
		return false;
	}
	bool ok = __real_msch_xfer_cb(addr, ep, result, length);
	if (!ok) stop_io("stage rejected", false);
	else if (busy && io.phase != STATUS) io.phase++;
	return ok;
}

bool media_connected(void)
{
	return !failed && device && session == insertion && tuh_msc_mounted(device);
}

bool media_transfer(uint32_t sector, uint8_t *dst, const uint8_t *src, unsigned count)
{
	if (!media_connected() || !count) return false;
	uint32_t bytes = tuh_msc_get_block_size(device, 0);
	if (!bytes || count > sizeof(bounce) / bytes) return false;
	io.phase = COMMAND;
	io.write = src != NULL;
	io.sector = sector;
	io.count = count;
	io.bytes = bytes * count;
	io.start = k_uptime_get_32();
	busy = true;
	success = false;
	if (src) memcpy(bounce, src, count * bytes);
	bool sent = src ? tuh_msc_write10(device, 0, bounce, sector, count, complete, 0)
			: tuh_msc_read10(device, 0, bounce, sector, count, complete, 0);
	if (!sent) {
		stop_io("submission failed", false);
		return false;
	}
	/* Allow a longer programming pause on flash media, with a hard stop. */
	uint32_t limit_ms = src ? 10000 : 4000;
	while (busy && media_connected()) {
		tuh_task_ext(0, false);
		if (busy && k_uptime_get_32() - io.start >= limit_ms) {
			stop_io("timeout", true);
			return false;
		}
		if (busy) k_msleep(1);
	}
	busy = false;
	if (!media_connected()) return false;
	if (!success) {
		stop_io("bad status", false);
		return false;
	}
	if (dst) memcpy(dst, bounce, count * bytes);
	return true;
}

static void worker(void *a, void *b, void *c)
{
	if (!host_init()) {
		atomic_set(&state, INIT_ERROR);
		printk("USB-A host init failed\n");
		return;
	}
	atomic_set(&state, NO_DRIVE);
	while (true) {
		if (!failed) tuh_task_ext(0, false);
		char cmd;
		if (!k_msgq_get(&commands, &cmd, K_NO_WAIT)) {
			if (failed) {
				printk("USB-A stopped. Reset the GIGA before another probe.\n");
			} else if (cmd == 'u') {
				atomic_clear(&usb_ready);
				session = insertion;
				printk("USB-A v3 DMA=%d write-limit=1 sector\n", usb_dma());
				if (!media_connected()) {
					printk("Connect an exFAT or FAT32 USB drive and send u\n");
				} else if (media_probe(tuh_msc_get_block_count(device, 0),
						       tuh_msc_get_block_size(device, 0))) {
					/* TinyUSB already adds one to READ CAPACITY's last LBA. */
					atomic_set(&usb_ready, 1);
				}
			} else if (!atomic_get(&usb_ready) || !media_connected())
				printk("Run u on this drive first\n");
			else if (cmd == 's' && !copy_frame(snapshot)) {
				printk("No fresh frame. Use w for a storage-only write test.\n");
#ifdef GIGA_TERMINAL
				terminal_notice("No fresh camera frame");
#endif
			} else {
				printk("Saving - leave drive connected\n");
				bool ok;
#ifdef GIGA_TERMINAL
				if (cmd == 'l') {
					/* Reuse this worker's private snapshot buffer. Release
					 * the terminal lock before the first USB transfer. */
					char *text = (char *)snapshot;
					size_t bytes = terminal_log(text, sizeof(snapshot));
					ok = media_save_log(text, bytes);
				} else
#endif
					ok = media_save(cmd == 's' ? snapshot : NULL);
				if (!ok) {
					atomic_clear(&usb_ready);
					printk("Write or verification failed. Check drive before retrying.\n");
				} else {
					atomic_inc(&saved);
#ifdef GIGA_TERMINAL
					terminal_notice(cmd == 's' ? "BMP verified" :
							cmd == 'l' ? "Log verified" : "Test verified");
#endif
				}
			}
#ifdef GIGA_TERMINAL
			if (failed || !atomic_get(&usb_ready)) terminal_notice("USB unavailable - check drive");
			else if (cmd == 'u') terminal_notice("USB ready");
			atomic_clear(&operation);
#endif
		}
		k_msleep(1);
	}
}

void storage_start(void)
{
	k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), worker,
			NULL, NULL, NULL, 6, 0, K_NO_WAIT);
}

void storage_command(char cmd)
{
#ifdef GIGA_TERMINAL
	int current = atomic_get(&state);
	if (current == INIT_ERROR || current == TIMEOUT || current == IO_ERROR) {
		terminal_notice("USB stopped - reset GIGA");
		return;
	}
	if (cmd != 'u' && !atomic_get(&usb_ready)) {
		terminal_notice("Probe USB first");
		return;
	}
	if (!atomic_cas(&operation, 0, 1)) return;
	if (k_msgq_put(&commands, &cmd, K_NO_WAIT)) atomic_clear(&operation);
#else
	if (k_msgq_put(&commands, &cmd, K_NO_WAIT)) printk("USB busy\n");
#endif
}
