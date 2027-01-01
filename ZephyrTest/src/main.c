#include "test.h"
#ifdef GIGA_TERMINAL
#include "terminal.h"
#else
#define PREVIEW_X 80
#define PREVIEW_Y 260
#endif
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/video.h>
#include <zephyr/input/input.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>

#define DEVICE(label) DEVICE_DT_GET(DT_NODELABEL(label))
#define PANEL_W 480
#define PANEL_H 800
static const struct device *const console = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
static uint16_t *screen;
#ifndef GIGA_MARS
static const struct device *const dcmi = DEVICE(dcmi);
static uint8_t __aligned(32) Z_GENERIC_SECTION(SDRAM1) queued_frame[FRAME_BYTES];
static uint16_t __aligned(32) Z_GENERIC_SECTION(SDRAM1) preview[HEIGHT][WIDTH];
static K_MUTEX_DEFINE(frame_lock);
#endif
static atomic_t tx, ty;
atomic_t frames, touches;
static bool high_first = true;
static int display_rc, touch_rc, camera_rc;
static uint32_t last_frame;

static void touch(struct input_event *e, void *user_data)
{
	if (e->type == INPUT_EV_ABS && e->code == INPUT_ABS_X) atomic_set(&tx, e->value);
	if (e->type == INPUT_EV_ABS && e->code == INPUT_ABS_Y) atomic_set(&ty, e->value);
	if (e->type == INPUT_EV_KEY && e->code == INPUT_BTN_TOUCH && e->value)
		atomic_inc(&touches);
#ifdef GIGA_TERMINAL
	/* GT911 reports another press for every movement until release. */
	static bool down;
	if (e->type == INPUT_EV_KEY && e->code == INPUT_BTN_TOUCH) {
		if (!down && e->value) terminal_press(atomic_get(&tx), atomic_get(&ty));
		down = e->value != 0;
	}
#endif
}
INPUT_CALLBACK_DEFINE(DEVICE(gt911), touch, NULL);

static void rect(int x, int y, int w, int h, uint16_t color)
{
	if (!screen) return;
	for (int row = MAX(0, y); row < MIN(y + h, PANEL_H); row++)
		for (int col = MAX(0, x); col < MIN(x + w, PANEL_W); col++)
			screen[row * PANEL_W + col] = color;
}

static int start_display(void)
{
	const struct device *lcd = DEVICE(zephyr_lcd_controller);
	const struct device *order[] = {DEVICE(zephyr_mipi_dsi), lcd, DEVICE(st7701)};
	for (int i = 0; i < ARRAY_SIZE(order); i++) {
		int rc = device_init(order[i]);
		if (rc) {
			printk("Display %s init=%d\n", order[i]->name, rc);
			return rc;
		}
	}
	struct display_capabilities cap;
	display_get_capabilities(lcd, &cap);
	if (cap.x_resolution != PANEL_W || cap.y_resolution != PANEL_H ||
	    cap.current_pixel_format != PIXEL_FORMAT_RGB_565) return -ENOTSUP;
	screen = display_get_framebuffer(lcd);
	if (!screen) return -ENOMEM;
	rect(0, 0, PANEL_W, PANEL_H, 0x0843);
#ifndef GIGA_TERMINAL
	const uint16_t bars[] = {0xf800, 0x07e0, 0x001f, 0xffff, 0x0000, 0xffe0};
	for (int i = 0; i < ARRAY_SIZE(bars); i++) rect(i * 80, 0, 80, 120, bars[i]);
	rect(76, 256, WIDTH + 8, HEIGHT + 8, 0xffff);
	rect(80, 260, WIDTH, HEIGHT, 0);
#endif
	return display_blanking_off(lcd);
}

#ifndef GIGA_MARS
static int start_camera(void)
{
	const struct device *pwm = DEVICE(pwm1);
	uint64_t rate;
	int rc = device_is_ready(pwm) ? pwm_get_cycles_per_sec(pwm, 3, &rate) : -ENODEV;
	if (rc) return rc;
	uint32_t period = DIV_ROUND_CLOSEST(rate, 12000000);
	rc = pwm_set_cycles(pwm, 3, period, period / 2, PWM_POLARITY_NORMAL);
	if (rc) return rc;
	k_msleep(10);
	rc = device_init(DEVICE(gc2145));
	if (rc) {
		printk("GC2145 0x3c init=%d\n", rc);
		return rc;
	}
	rc = device_init(dcmi);
	if (rc) return rc;
	struct video_format fmt = {
		.type = VIDEO_BUF_TYPE_OUTPUT, .pixelformat = VIDEO_PIX_FMT_RGB565,
		.width = WIDTH, .height = HEIGHT,
	};
	rc = video_set_format(dcmi, &fmt);
	if (rc) return rc;
	if (fmt.pitch != WIDTH * 2 || fmt.width != WIDTH || fmt.height != HEIGHT ||
	    fmt.pixelformat != VIDEO_PIX_FMT_RGB565) return -ENOTSUP;
	/* Zephyr 4.5.1 keeps the first buffer for circular DMA and copies
	 * complete frames to the second one for the application.
	 */
	uint8_t *buffers[] = {camera_dma_frame, queued_frame};
	for (size_t i = 0; i < ARRAY_SIZE(buffers); i++) {
		struct video_buffer *b = video_import_buffer(buffers[i], FRAME_BYTES);
		if (!b) return -ENOMEM;
		b->type = VIDEO_BUF_TYPE_OUTPUT;
		rc = video_enqueue(dcmi, b);
		if (rc) return rc;
	}
	return video_stream_start(dcmi, VIDEO_BUF_TYPE_OUTPUT);
}

static void capture(void)
{
	struct video_buffer *b = NULL;
	int rc = video_dequeue(dcmi, &b, K_NO_WAIT);
	if (rc == -EAGAIN) return;
	if (rc || !b || b->bytesused != FRAME_BYTES) {
		camera_rc = rc ? rc : -EIO;
		return;
	}
	k_mutex_lock(&frame_lock, K_FOREVER);
	const uint8_t *p = b->buffer;
	for (int y = 0; y < HEIGHT; y++) {
		for (int x = 0; x < WIDTH; x++, p += 2)
			preview[y][x] = high_first ? sys_get_be16(p) : sys_get_le16(p);
		if (screen) memcpy(screen + (y + PREVIEW_Y) * PANEL_W + PREVIEW_X, preview[y], WIDTH * 2);
	}
	last_frame = k_uptime_get_32();
	atomic_inc(&frames);
	k_mutex_unlock(&frame_lock);
	camera_rc = video_enqueue(dcmi, b);
}

bool copy_frame(uint16_t *pixels)
{
	k_mutex_lock(&frame_lock, K_FOREVER);
	bool fresh = (int)atomic_get(&frames) && k_uptime_get_32() - last_frame < 2000;
	if (fresh) memcpy(pixels, preview, FRAME_BYTES);
	k_mutex_unlock(&frame_lock);
	return fresh;
}

#else
bool copy_frame(uint16_t *pixels) { return false; }
#endif

static void report(void)
{
	printk("Run %us LCD=%d GT911=%d touch=%d (%d,%d) GC2145=%d frames=%d %s %s USB=%s saved=%d\n",
	       k_uptime_get_32() / 1000, display_rc, touch_rc, (int)atomic_get(&touches),
	       (int)atomic_get(&tx), (int)atomic_get(&ty), camera_rc, (int)atomic_get(&frames),
	       high_first ? "MSB" : "LSB", (int)atomic_get(&frames) &&
	       k_uptime_get_32() - last_frame < 2000 ? "live" : "NO RECENT FRAME",
	       storage_state(), (int)atomic_get(&saved));
}

int main(void)
{
	printk("GIGA R1 M7 / Zephyr / early Wi-Fi\n");
#ifdef GIGA_TERMINAL
	terminal_start();
#endif
	clock_check_start();
	network_start();
	clock_check_after_wifi();
	network_report();
	display_rc = start_display();
	touch_rc = device_init(DEVICE(gt911));
#ifdef GIGA_MARS
	camera_rc = -ENODEV;
#else
	camera_rc = start_camera();
#endif
	storage_start();
#ifdef GIGA_TERMINAL
#ifdef GIGA_MARS
	printk("MARS m status, a pause, g resume, u probe, l log\n");
#else
	printk("1 Feather2, 2 PicoW, p ping, + LED on, - LED off, r report, u probe, l log, s snapshot, n network, i devices\n");
#endif
#else
	printk("n network, i devices, t clocks, j IRQ test, h heartbeat on/off, b swap bytes, u probe, w write test, s save BMP\n");
	int old_touch = 0;
#endif
	bool heartbeat = false;
	int64_t next_report = 0, next_draw = 0;
	for (;;) {
		uint8_t ch;
		if (device_is_ready(console) && !uart_poll_in(console, &ch)) {
			switch (ch) {
			case 'n': network_report(); break;
			case 'i': report(); break;
#ifndef GIGA_TERMINAL
			case 'j': irq_probe_start(); break;
			case 't':
				if (irq_probe_running()) printk("Wait for End j\n");
				else clock_check_report();
				break;
#else
			case 't': clock_check_report(); break;
#endif
			case 'h':
				heartbeat = !heartbeat;
				next_report = k_uptime_get() + 5000;
				printk("Heartbeat %s\n", heartbeat ? "on" : "off");
				break;
			case 'b': high_first = !high_first; report(); break;
#ifdef GIGA_TERMINAL
			default: terminal_key(ch); break;
#else
			case 'u': case 'w': case 's': storage_command(ch); break;
			default: break;
#endif
			}
		}
#ifndef GIGA_TERMINAL
		irq_probe_poll();
#endif
#ifndef GIGA_MARS
		if (!camera_rc) {
			int rc = camera_dma_poll();

			if (rc < 0) camera_rc = rc;
			else if (!rc) capture();
		}
#endif
		int64_t now = k_uptime_get();
		if (now >= next_draw) {
			next_draw = now + 100;
			bool live = (int)atomic_get(&frames) && (uint32_t)now - last_frame < 2000;
#ifdef GIGA_TERMINAL
			terminal_update(screen, live);
#else
			bool flags[] = {(int)atomic_get(&wifi_up), (int)atomic_get(&touches), live,
					(int)atomic_get(&usb_ready)};
			for (int i = 0; i < 4; i++)
				rect(12 + i * 120, 164, 96, 36, flags[i] ? 0x07e0 : 0xfbc0);
			rect(0, 760, PANEL_W, 12, 0x0843);
			rect((now / 100 % 30) * 16, 760, 16, 12, 0x07ff);
			if (old_touch != (int)atomic_get(&touches)) {
				old_touch = (int)atomic_get(&touches);
				int x = (int)atomic_get(&tx), y = (int)atomic_get(&ty);
				printk("Touch %d,%d\n", x, y);
				rect(x - 12, y - 12, 25, 25, 0xf81f);
			}
#endif
		}
		if (heartbeat && now >= next_report) {
			report();
			next_report = now + 5000;
		}
		k_msleep(10);
	}
	return 0;
}
