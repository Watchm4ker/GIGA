#include "test.h"
#include "terminal.h"
#include "auth.h"
#include "mars_config.h"
#include <zephyr/net/socket.h>
#include <string.h>

/* One outstanding transaction. Never retry a control after a lost reply. */
static atomic_t pending;
static K_SEM_DEFINE(wake, 0, 1);
static K_THREAD_STACK_DEFINE(mars_stack, 4096);
static struct k_thread mars_thread;

void mars_command(char key)
{
	if (atomic_cas(&pending, 0, key)) k_sem_give(&wake);
	else terminal_notice("MARS command pending");
}

static bool request(char cmd, char *line)
{
	struct net_sockaddr_in addr = {.sin_family = NET_AF_INET, .sin_port = htons(9475)};
	struct zsock_timeval timeout = {.tv_sec = 4};
	if (zsock_inet_pton(NET_AF_INET, MARS_IP, &addr.sin_addr) != 1) return false;
	int fd = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TCP);
	if (fd < 0) return false;
	bool ok = !zsock_setsockopt(fd, ZSOCK_SOL_SOCKET, ZSOCK_SO_RCVTIMEO, &timeout, sizeof(timeout)) &&
		  !zsock_setsockopt(fd, ZSOCK_SOL_SOCKET, ZSOCK_SO_SNDTIMEO, &timeout, sizeof(timeout)) &&
		  !zsock_connect(fd, (struct net_sockaddr *)&addr, sizeof(addr)) &&
		  mars_transact(fd, cmd, line);
	zsock_close(fd);
	return ok;
}

static void monitor(void *a, void *b, void *c)
{
	unsigned samples = 0;
	for (;;) {
		char line[LOG_WIDTH];
		char cmd = atomic_clear(&pending);
		if (!atomic_get(&wifi_up) || !request(cmd, line))
			strcpy(line, "MARS offline or auth failed");
		mars_report(cmd, line);
		if (++samples >= 20 && atomic_get(&usb_ready) && !storage_busy()) {
			storage_command('l');
			samples = 0;
		}
		k_sem_take(&wake, K_SECONDS(10));
	}
}

void mars_start(void)
{
	k_thread_create(&mars_thread, mars_stack, K_THREAD_STACK_SIZEOF(mars_stack),
			monitor, NULL, NULL, NULL, 7, 0, K_NO_WAIT);
}
