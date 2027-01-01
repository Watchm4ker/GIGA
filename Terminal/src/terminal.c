#include "test.h"
#include "terminal.h"
#include "auth.h"
#include <zephyr/sys/printk.h>

static K_MUTEX_DEFINE(state_lock);
static atomic_t pressed;
static bool authorized;
static unsigned selected;

#ifdef GIGA_MARS
static char latest[LOG_WIDTH] = "Waiting for MARS";

void mars_report(char cmd, const char *line)
{
	char event[LOG_WIDTH];
	snprintk(event, sizeof(event), "%s %s", cmd == 'a' ? "Pause" :
		 cmd == 'g' ? "Resume" : "Status", line);
	k_mutex_lock(&state_lock, K_FOREVER);
	snprintk(latest, sizeof(latest), "%s", line);
	add_event(k_uptime_get(), CENTRAL, event);
	k_mutex_unlock(&state_lock);
}
#endif

void terminal_start(void)
{
	authorized = auth_init();
#ifdef GIGA_MARS
	if (authorized) mars_start();
#endif
	terminal_notice(authorized ? "Terminal ready" : "Authentication unavailable");
}

size_t terminal_post(const uint8_t *request, size_t len, uint8_t reply[MAX_REPLY])
{
	if (!authorized) return 0;
	k_mutex_lock(&state_lock, K_FOREVER);
	size_t size = exchange(k_uptime_get(), request, len, reply);
	k_mutex_unlock(&state_lock);
	return size;
}

size_t terminal_log(char *out, size_t capacity)
{
	k_mutex_lock(&state_lock, K_FOREVER);
	size_t size = export_log(out, capacity);
	k_mutex_unlock(&state_lock);
	return size;
}

void terminal_notice(const char *line)
{
	k_mutex_lock(&state_lock, K_FOREVER);
	add_event(k_uptime_get(), CENTRAL, line);
	k_mutex_unlock(&state_lock);
	printk("Terminal %s\n", line);
}

void terminal_press(int x, int y)
{
	char key = dashboard_key(x, y);
	if (key) atomic_cas(&pressed, 0, key);
}

static void inspect(void)
{
	struct dashboard view = {0};
	k_mutex_lock(&state_lock, K_FOREVER);
	session_tick(k_uptime_get());
	session_view(&view);
	k_mutex_unlock(&state_lock);
	for (unsigned i = 0; i < 2; i++) {
		const struct node *n = &view.nodes[i];
		printk("%c %s %s reports=%u up=%u s free=%u B LED=%u pending=%s\n",
		       i == selected ? '*' : ' ', names[i], n->online ? "online" : "offline",
		       n->reports, n->uptime, n->free_bytes, n->led, actions[n->pending]);
	}
	k_msleep(8);
	for (int i = view.count - 1; i >= 0; i--) {
		const struct record *e = &view.recent[i];
		printk("%us %s %s\n", e->seconds, names[e->source], e->text);
		if (i == 3) k_msleep(8);
	}
}

void terminal_key(uint8_t key)
{
	enum command cmd;
	switch (key) {
#ifdef GIGA_MARS
	case 'm': case 'a': case 'g':
		if (authorized) mars_command(key);
		return;
#endif
	case '1': case '2':
		selected = key - '1';
		printk("Selected %s\n", names[selected]);
		return;
	case 'p': cmd = PING; break;
	case '+': cmd = LED_ON; break;
	case '-': cmd = LED_OFF; break;
	case 'r': inspect(); return;
#ifndef GIGA_MARS
	case 's':
#endif
	case 'u': case 'w': case 'l': storage_command(key); return;
	default: return;
	}
	k_mutex_lock(&state_lock, K_FOREVER);
	bool ok = queue_command(k_uptime_get(), selected, cmd);
	k_mutex_unlock(&state_lock);
	if (ok) printk("%s queued for %s\n", actions[cmd], names[selected]);
	else terminal_notice("Offline or command pending");
}

void terminal_update(uint16_t *screen, bool live)
{
	static struct dashboard view;
	int key = atomic_set(&pressed, 0);
	if (key) terminal_key(key);
	k_mutex_lock(&state_lock, K_FOREVER);
	session_tick(k_uptime_get());
	session_view(&view);
#ifdef GIGA_MARS
	snprintk(view.mars, sizeof(view.mars), "%s", latest);
#endif
	k_mutex_unlock(&state_lock);
	if (!screen) return;
	view.selected = selected;
	view.live = live;
	view.mounted = atomic_get(&usb_ready);
	view.saved = atomic_get(&saved);
	view.busy = storage_busy();
	snprintk(view.storage, sizeof(view.storage), "%s", storage_state());
	snprintk(view.address, sizeof(view.address), "%s", terminal_address());
	dashboard_render(screen, &view);
}
