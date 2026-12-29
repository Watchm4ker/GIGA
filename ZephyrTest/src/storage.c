/* The USB-A host and FatFs run exclusively on this thread. */
#include "test.h"
#include <zephyr/drivers/gpio.h>
#include <stm32h7xx_hal.h>
#include <tusb.h>
#include <string.h>

K_MSGQ_DEFINE(commands, 1, 1, 1);
static K_THREAD_STACK_DEFINE(stack, 7168);
static struct k_thread thread;
static uint8_t device;
static uint32_t insertion, session;
static bool failed, busy, success;
static uint8_t __aligned(32) bounce[IO_BYTES];
static uint16_t __aligned(32) Z_GENERIC_SECTION(SDRAM1) snapshot[WIDTH * HEIGHT];
atomic_t usb_ready, saved;
enum { STARTING, NO_DRIVE, DETECTED, INIT_ERROR, TIMEOUT };
static atomic_t state;

const char *storage_state(void)
{
	static const char *const names[] = {"starting", "no-drive", "detected", "init-error", "timeout"};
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
	success = addr == device && cb->csw && cb->csw->signature == MSC_CSW_SIGNATURE &&
		  cb->csw->tag == cb->cbw->tag && cb->csw->status == MSC_CSW_STATUS_PASSED &&
		  cb->csw->data_residue == 0;
	busy = false;
	return true;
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
	busy = true;
	success = false;
	if (src) memcpy(bounce, src, count * bytes);
	bool sent = src ? tuh_msc_write10(device, 0, bounce, sector, count, complete, 0)
			: tuh_msc_read10(device, 0, bounce, sector, count, complete, 0);
	if (!sent) return false;
	int64_t end = k_uptime_get() + 4000;
	while (busy && media_connected()) {
		tuh_task_ext(0, false);
		if (busy && k_uptime_get() >= end) {
			/* A late completion must never target a reused application buffer. */
			failed = true;
			atomic_set(&state, TIMEOUT);
			atomic_clear(&usb_ready);
			printk("USB-A timeout, reset before retrying\n");
			return false;
		}
		if (busy) k_msleep(1);
	}
	if (!media_connected() || !success) return false;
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
		tuh_task_ext(0, false);
		char cmd;
		if (!k_msgq_get(&commands, &cmd, K_NO_WAIT)) {
			if (cmd == 'u') {
				atomic_clear(&usb_ready);
				session = insertion;
				if (!media_connected()) {
					printk("Connect an exFAT or FAT32 USB drive and send u\n");
				} else if (media_probe(tuh_msc_get_block_count(device, 0),
						       tuh_msc_get_block_size(device, 0))) {
					/* TinyUSB already adds one to READ CAPACITY's last LBA. */
					atomic_set(&usb_ready, 1);
				}
			} else if (!atomic_get(&usb_ready) || !media_connected())
				printk("Run u on this drive first\n");
			else if (cmd == 's' && !copy_frame(snapshot))
				printk("No fresh frame. Use w for a storage-only write test.\n");
			else {
				printk("Saving - leave drive connected\n");
				if (!media_save(cmd == 's' ? snapshot : NULL)) {
					atomic_clear(&usb_ready);
					printk("Write or verification failed. Check drive before retrying.\n");
				} else {
					atomic_inc(&saved);
				}
			}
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
	if (k_msgq_put(&commands, &cmd, K_NO_WAIT)) printk("USB busy\n");
}
