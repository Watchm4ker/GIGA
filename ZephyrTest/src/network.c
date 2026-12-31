#include "test.h"
#ifdef GIGA_TERMINAL
#include "terminal.h"
#endif
#include <zephyr/net/coap.h>
#include <zephyr/net/dns_sd.h>
#include <zephyr/net/mdns_responder.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/fdtable.h>
#include <string.h>

#if __has_include("../arduino_secrets.h")
#include "../arduino_secrets.h"
#else
#include "../arduino_secrets.example.h"
#endif

static const uint8_t ssid[] = SECRET_SSID;
static const uint8_t pass[] = SECRET_PASS;
#ifdef GIGA_TERMINAL
BUILD_ASSERT(sizeof(ssid) > 1 && sizeof(ssid) <= 33 && sizeof(pass) >= 9 && sizeof(pass) <= 64,
	     "Set the local Wi-Fi header before building the terminal");
#endif
static const char txt[] = "\x06" "path=/";
DNS_SD_REGISTER_TCP_SERVICE(giga_http, CONFIG_NET_HOSTNAME, "_http", "local", txt, 80);
static K_SEM_DEFINE(scanned, 0, 1);
static K_SEM_DEFINE(joined, 0, 1);
static K_SEM_DEFINE(early, 0, 1);
static struct net_mgmt_event_callback callback;
static atomic_t seen, matches, http_ok, coap_ok, listeners;
static atomic_t poll_calls, poll_errors, poll_errno, accepted, datagrams;
static atomic_t mdns_result = ATOMIC_INIT(-EINPROGRESS);
static atomic_t up_result = ATOMIC_INIT(-EINPROGRESS);
static atomic_t scan_result = ATOMIC_INIT(-EINPROGRESS);
static atomic_t join_result = ATOMIC_INIT(-EINPROGRESS);
atomic_t wifi_up;
static int64_t start;

static bool configured(void)
{
	return sizeof(ssid) > 1 && sizeof(ssid) <= 33 && sizeof(pass) >= 9 && sizeof(pass) <= 64;
}

bool network_matches_ssid(const uint8_t *name, size_t length)
{
	return configured() && name && length == sizeof(ssid) - 1 && !memcmp(name, ssid, length);
}

static void event(struct net_mgmt_event_callback *cb, uint64_t id, struct net_if *iface)
{
	if (iface != radio_iface()) return;
	if (id == NET_EVENT_WIFI_SCAN_RESULT) {
		const struct wifi_scan_result *r = cb->info;
		atomic_inc(&seen);
		if (r && network_matches_ssid(r->ssid, r->ssid_length)) atomic_inc(&matches);
	} else if (id == NET_EVENT_WIFI_SCAN_DONE) {
		const struct wifi_status *s = cb->info;
		atomic_set(&scan_result, s ? s->status : 0);
		k_sem_give(&scanned);
	} else if (id == NET_EVENT_WIFI_CONNECT_RESULT) {
		const struct wifi_status *s = cb->info;
		atomic_set(&join_result, s ? s->status : -EIO);
		atomic_set(&wifi_up, (int)atomic_get(&join_result) == 0);
		k_sem_give(&joined);
	} else if (id == NET_EVENT_WIFI_DISCONNECT_RESULT) {
		atomic_clear(&wifi_up);
	}
}

static void connection_report(void)
{
	if (!configured()) {
		printk("Offline - set local arduino_secrets.h and rebuild\n");
		return;
	}
	struct net_if *iface = radio_iface();
	if (!iface) {
		printk("Radio unavailable before scan. Check SDMMC1, AIROC and startup stage below.\n");
		return;
	}
	char ip[46] = "-", ip6[46] = "-";
#ifdef GIGA_TERMINAL
	struct net_in6_addr *global = net_if_ipv6_get_global_addr(NET_ADDR_PREFERRED, &iface);
	if (global) net_addr_ntop(NET_AF_INET6, global, ip, sizeof(ip));
	const char *family = "IPv6";
#else
	struct net_in_addr *v4 = net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED);
	if (v4) net_addr_ntop(NET_AF_INET, v4, ip, sizeof(ip));
	const char *family = "IPv4";
#endif
	struct net_in6_addr *v6 = net_if_ipv6_get_ll(iface, NET_ADDR_PREFERRED);
	if (v6) net_addr_ntop(NET_AF_INET6, v6, ip6, sizeof(ip6));
	printk("Wi-Fi up=%d scan=%d seen=%d matches=%d join=%d link=%d %s=%s IPv6-LL=%s\n",
	       (int)atomic_get(&up_result), (int)atomic_get(&scan_result),
	       (int)atomic_get(&seen), (int)atomic_get(&matches),
	       (int)atomic_get(&join_result), (int)atomic_get(&wifi_up), family, ip, ip6);
	printk(CONFIG_NET_HOSTNAME ".local listeners=%d/4 HTTP=%d CoAP=%d\n",
	       (int)atomic_get(&listeners), (int)atomic_get(&http_ok), (int)atomic_get(&coap_ok));
	if (atomic_get(&wifi_up)) {
		struct net_in_addr group4 = {.s_addr = net_htonl(0xe00000fb)}; /* 224.0.0.251 */
		struct net_in6_addr group6;
		net_ipv6_addr_create(&group6, 0xff02, 0, 0, 0, 0, 0, 0, 0xfb);
		bool joined4 = net_if_ipv4_maddr_is_joined(net_if_ipv4_maddr_lookup(&group4, &iface));
		bool joined6 = net_if_ipv6_maddr_is_joined(net_if_ipv6_maddr_lookup(&group6, &iface));
		printk("Services v8.1 polls=%u errors=%u last_errno=%d accepted=%u datagrams=%u\n",
		       (unsigned)atomic_get(&poll_calls), (unsigned)atomic_get(&poll_errors),
		       (int)atomic_get(&poll_errno), (unsigned)atomic_get(&accepted),
		       (unsigned)atomic_get(&datagrams));
		printk("mDNS enable=%d joined4=%d joined6=%d DNS rx=%u tx=%u drop=%u\n",
		       (int)atomic_get(&mdns_result), joined4, joined6, iface->stats.dns.recv,
		       iface->stats.dns.sent, iface->stats.dns.drop);
	}
}

void network_report(void)
{
	/* CDC poll_out drops characters once its current 512-byte buffer fills.
	 * Put the link first and let the delayed USB work run between groups.
	 * Never wait on a terminal to open or on host flow control.
	 */
	connection_report();
	k_msleep(8);
	radio_report();
	printk("End n\n");
}

#define STATUS_BYTES 224

static int status(char *out, size_t capacity)
{
	uint32_t us;
	int rc = clock_check_read(&us);
	uint32_t ms = k_uptime_get_32();

	return snprintk(out, capacity,
		"{\"board\":\"GIGA-R1\",\"uptime_ms\":%u,\"frames\":%d,\"touches\":%d,"
		"\"mounted\":%d,\"saved\":%d,\"http\":%d,\"coap\":%d,"
		"\"tim2_us\":%u,\"tim2_rc\":%d}\n",
		ms, (int)atomic_get(&frames), (int)atomic_get(&touches),
		(int)atomic_get(&usb_ready), (int)atomic_get(&saved),
		(int)atomic_get(&http_ok), (int)atomic_get(&coap_ok), us, rc);
}

static int listen_on(bool ipv6, bool tcp)
{
	int fd = zsock_socket(ipv6 ? NET_AF_INET6 : NET_AF_INET,
			      tcp ? NET_SOCK_STREAM : NET_SOCK_DGRAM,
			      tcp ? NET_IPPROTO_TCP : NET_IPPROTO_UDP);
	uint16_t port = htons(tcp ? 80 : 5683);
	int rc = -1;
	if (fd < 0) goto fail;
	if (ipv6) {
		int yes = 1;
		struct net_sockaddr_in6 a = {.sin6_family = NET_AF_INET6, .sin6_port = port};
		if (zsock_setsockopt(fd, NET_IPPROTO_IPV6, ZSOCK_IPV6_V6ONLY, &yes, sizeof(yes)))
			goto fail;
		rc = zsock_bind(fd, (struct net_sockaddr *)&a, sizeof(a));
	} else {
		struct net_sockaddr_in a = {.sin_family = NET_AF_INET, .sin_port = port};
		rc = zsock_bind(fd, (struct net_sockaddr *)&a, sizeof(a));
	}
	if (!rc && (!tcp || (!zsock_listen(fd, 2) &&
	    !zsock_fcntl(fd, ZVFS_F_SETFL, ZVFS_O_NONBLOCK)))) {
		atomic_inc(&listeners);
		return fd;
	}
fail:
	printk("IPv%d port %d listener failed errno=%d\n", ipv6 ? 6 : 4, ntohs(port), errno);
	if (fd >= 0) zsock_close(fd);
	return -1;
}

/* Cap both the total header size and the time any single client can occupy us. */
static void http(int server)
{
	int fd = zsock_accept(server, NULL, NULL);
	if (fd < 0) return;
	atomic_inc(&accepted);
	char request[1024], body[STATUS_BYTES], reply[384];
	size_t used = 0;
	int64_t until = k_uptime_get() + 1400;
	while (used < sizeof(request) - 1 && k_uptime_get() < until) {
		int n = zsock_recv(fd, request + used, sizeof(request) - 1 - used, ZSOCK_MSG_DONTWAIT);
		if (n < 0 && errno == EAGAIN) {
			k_msleep(10);
			continue;
		}
		if (n <= 0) break;
		used += n;
		request[used] = 0;
		if (!strstr(request, "\r\n\r\n")) continue;
		bool ok = !strncmp(request, "GET / HTTP/1.", 13);
		int len = ok ? status(body, sizeof(body)) : 0;
		if (len < 0 || len >= sizeof(body)) break;
		int size = snprintk(reply, sizeof(reply),
			"HTTP/1.1 %s\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n"
			"Connection: close\r\nContent-Length: %d\r\n\r\n%s",
			ok ? "200 OK" : "404 Not Found", len, ok ? body : "");
		if (size > 0 && size < sizeof(reply) &&
		    zsock_send(fd, reply, size, ZSOCK_MSG_DONTWAIT) == size && ok)
			atomic_inc(&http_ok);
		break;
	}
	zsock_close(fd);
}

#ifdef GIGA_TERMINAL
const char *terminal_address(void)
{
	struct net_if *iface = radio_iface();
	if (!iface || !atomic_get(&wifi_up)) return "No Wi-Fi";
	if (!net_if_ipv6_get_ll(iface, NET_ADDR_PREFERRED)) return "No IPv6";
	if (atomic_get(&mdns_result)) return "No mDNS";
	return CONFIG_NET_HOSTNAME ".local";
}
#endif

/* Public GET /status and, in the terminal profile only, authenticated POST /term. */
static void coap(int fd)
{
	struct net_sockaddr_storage peer;
	net_socklen_t addrlen = sizeof(peer);
	uint8_t buf[256], out[256];
	struct coap_packet req, ack;
	struct coap_option path[2];
	char body[STATUS_BYTES];
	int n = zsock_recvfrom(fd, buf, sizeof(buf), ZSOCK_MSG_DONTWAIT,
			       (struct net_sockaddr *)&peer, &addrlen);
	if (n >= 0) atomic_inc(&datagrams);
#ifdef GIGA_TERMINAL
	if (n >= 4 && n < sizeof(buf) && buf[1] == COAP_METHOD_POST) {
		if (peer.ss_family != NET_AF_INET6) return;
		size_t len = terminal_post(buf, n, out);
		if (len && zsock_sendto(fd, out, len, ZSOCK_MSG_DONTWAIT,
				       (struct net_sockaddr *)&peer, addrlen) == len) atomic_inc(&coap_ok);
		return;
	}
#endif
	if (n <= 0 || n >= sizeof(buf) || coap_packet_parse(&req, buf, n, NULL, 0) ||
	    coap_header_get_version(&req) != 1 || coap_header_get_type(&req) != COAP_TYPE_CON ||
	    coap_header_get_code(&req) != COAP_METHOD_GET ||
	    coap_find_options(&req, COAP_OPTION_URI_PATH, path, 2) != 1 ||
	    path[0].len != 6 || memcmp(path[0].value, "status", 6)) return;
	n = status(body, sizeof(body));
	if (n < 0 || n >= sizeof(body) ||
	    coap_ack_init(&ack, &req, out, sizeof(out), COAP_RESPONSE_CODE_CONTENT) ||
	    coap_append_option_int(&ack, COAP_OPTION_CONTENT_FORMAT, COAP_CONTENT_FORMAT_APP_JSON) ||
	    coap_packet_append_payload_marker(&ack) ||
	    coap_packet_append_payload(&ack, (const uint8_t *)body, n)) return;
	if (zsock_sendto(fd, out, ack.offset, ZSOCK_MSG_DONTWAIT,
			 (struct net_sockaddr *)&peer, addrlen) == ack.offset) atomic_inc(&coap_ok);
}

static void worker(void *a, void *b, void *c)
{
	struct net_if *iface = radio_iface();
	if (!iface) goto done;
	net_mgmt_init_event_callback(&callback, event, NET_EVENT_WIFI_SCAN_RESULT |
		NET_EVENT_WIFI_SCAN_DONE | NET_EVENT_WIFI_CONNECT_RESULT |
		NET_EVENT_WIFI_DISCONNECT_RESULT);
	net_mgmt_add_event_callback(&callback);
	radio_phase_set(RADIO_UP);
	int rc = net_if_up(iface);
	atomic_set(&up_result, rc == -EALREADY ? 0 : rc);
	if (rc && rc != -EALREADY) {
		printk("Interface up error %d\n", rc);
		goto done;
	}
	radio_phase_set(RADIO_SCAN);
	rc = net_mgmt(NET_REQUEST_WIFI_SCAN, iface, NULL, 0);
	if (rc || k_sem_take(&scanned, K_SECONDS(12))) {
		atomic_set(&scan_result, rc ? rc : -ETIMEDOUT);
	}
	/* Keep AIROC in charge of the link and DHCP. Its WHD join call can use
	 * the strongest eligible node from this boot's completed scan.
	 */
	struct wifi_connect_req_params join = {
		.ssid = ssid, .ssid_length = sizeof(ssid) - 1,
		.psk = pass, .psk_length = sizeof(pass) - 1,
		.security = WIFI_SECURITY_TYPE_PSK, .channel = WIFI_CHANNEL_ANY,
		.band = WIFI_FREQ_BAND_UNKNOWN, .mfp = WIFI_MFP_OPTIONAL, .timeout = 12,
	};
	radio_phase_set(RADIO_JOIN);
	rc = net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &join, sizeof(join));
	if (rc || k_sem_take(&joined, K_SECONDS(15))) {
		atomic_set(&join_result, rc ? rc : -ETIMEDOUT);
		goto done;
	}
	if (!(int)atomic_get(&wifi_up)) goto done;
	radio_phase_set(RADIO_LINK);

	/* WIFI_STA_AUTO_DHCPV4 starts DHCP. IPv6 works even without a DHCP lease. */
	struct zsock_pollfd p[4];
	BUILD_ASSERT(CONFIG_ZVFS_POLL_MAX >= ARRAY_SIZE(p), "Need one poll slot per listener");
	for (size_t i = 0; i < ARRAY_SIZE(p); i++) {
		p[i] = (struct zsock_pollfd){.fd = listen_on(i & 1, i < 2), .events = ZSOCK_POLLIN};
	}
	while (k_uptime_get() - start < 11500) {
#ifdef GIGA_TERMINAL
		if (net_if_ipv6_get_ll(iface, NET_ADDR_PREFERRED)) break;
#else
		if (net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED)) break;
#endif
		k_msleep(100);
	}
	k_sem_give(&early);
	/* On this board the radio starts dormant. Enable the responder on the
	 * associated interface after the address wait and HTTP bind.
	 */
	if (atomic_get(&wifi_up)) atomic_set(&mdns_result, mdns_responder_enable_iface(iface));
	while ((int)atomic_get(&wifi_up)) {
		atomic_inc(&poll_calls);
		int ready = zsock_poll(p, ARRAY_SIZE(p), 200);
		if (ready < 0) {
			atomic_set(&poll_errno, errno);
			atomic_inc(&poll_errors);
			k_msleep(100);
			continue;
		}
		if (!ready) continue;
		for (size_t i = 0; i < ARRAY_SIZE(p); i++) {
			if (!(p[i].revents & ZSOCK_POLLIN)) continue;
			if (i < 2) http(p[i].fd);
			else coap(p[i].fd);
		}
	}
	for (size_t i = 0; i < ARRAY_SIZE(p); i++) if (p[i].fd >= 0) zsock_close(p[i].fd);
	atomic_clear(&listeners);
done:
	radio_phase_set(RADIO_IDLE);
	k_sem_give(&early);
}

#ifdef GIGA_TERMINAL
static K_THREAD_STACK_DEFINE(stack, 10240);
#else
static K_THREAD_STACK_DEFINE(stack, 6144);
#endif
static struct k_thread thread;

void network_start(void)
{
	if (!configured()) {
		radio_phase_set(RADIO_IDLE);
		printk("Offline - check arduino_secrets.h (SSID 1-32, WPA2 passphrase 8-63 bytes)\n");
		return;
	}
	start = k_uptime_get();
	k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), worker,
			NULL, NULL, NULL, 5, 0, K_NO_WAIT);
	int rc = k_sem_take(&early, K_SECONDS(12));
	printk("Early Wi-Fi %s after %u ms\n", rc ? "pending" : "finished",
	       (uint32_t)(k_uptime_get() - start));
}
