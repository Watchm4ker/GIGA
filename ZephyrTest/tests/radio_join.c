/* Exercise the production scan and join wrappers with synthetic WIFI5 callbacks. */
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define WHD_INTERFACE_MAX 3
#define WHD_MAX_EVENT_SUBSCRIPTION 33
enum {
	WPA_SECURITY = 0x00200000, WPA2_SECURITY = 0x00400000, WPA2_SHA256_SECURITY = 0x00800000,
	WPA3_SECURITY = 0x01000000, FBT_ENABLED = 0x40000000, TKIP_ENABLED = 2, AES_ENABLED = 4,
	WHD_SECURITY_WPA2_AES_PSK = WPA2_SECURITY | AES_ENABLED,
	WHD_BSS_TYPE_INFRASTRUCTURE = 0, WHD_802_11_BAND_2_4GHZ = 1
};
typedef uint32_t whd_result_t, whd_security_t;
typedef struct { uint8_t octet[6]; } whd_mac_t;
typedef struct { uint8_t length, value[32]; } whd_ssid_t;
typedef struct {
	whd_ssid_t SSID;
	whd_mac_t BSSID;
	int16_t signal_strength;
	uint8_t band, channel, bss_type;
	whd_security_t security;
} whd_scan_result_t;
typedef enum { WHD_SCAN_INCOMPLETE, WHD_SCAN_COMPLETED_SUCCESSFULLY, WHD_SCAN_ABORTED }
	whd_scan_status_t;
typedef void (*whd_scan_result_callback_t)(whd_scan_result_t **, void *, whd_scan_status_t);
typedef enum {
	WLC_E_SET_SSID, WLC_E_LINK, WLC_E_AUTH, WLC_E_DEAUTH_IND, WLC_E_DISASSOC_IND,
	WLC_E_PSK_SUP, WLC_E_CSA_COMPLETE_IND, WLC_E_ASSOC, WLC_E_REASSOC, WLC_E_PRUNE, WLC_E_NONE
} whd_event_num_t;
enum { WLC_SUP_KEYXCHANGE_WAIT_M1 = 260, WLC_SUP_KEYED = 262,
       WLC_SUP_KEYXCHANGE_WAIT_M3 = 264, WLC_SUP_KEYXCHANGE_WAIT_G1 = 266 };
typedef struct { uint32_t event_type, status, reason, flags, bsscfgidx; } whd_event_header_t;
struct driver { struct { uint32_t whd_join_status[WHD_INTERFACE_MAX]; } internal_info; };
typedef struct iface { struct driver *whd_driver; uint8_t bsscfgidx; } *whd_interface_t;
typedef void *(*whd_event_handler_t)(whd_interface_t, const whd_event_header_t *,
				    const uint8_t *, void *);
whd_result_t whd_management_set_event_handler(whd_interface_t, const whd_event_num_t *,
		whd_event_handler_t, void *, uint16_t *);

static uint32_t now;
static char output[2048];
static unsigned received, forwarded;
struct k_spinlock { bool held; };
typedef int k_spinlock_key_t;
static int k_spin_lock(struct k_spinlock *l) { assert(!l->held); l->held = true; return 1; }
static void k_spin_unlock(struct k_spinlock *l, int key)
{
	assert(l->held && key == 1);
	l->held = false;
}
static uint32_t k_uptime_get_32(void) { return now; }
static void k_msleep(unsigned ms) { now += ms; }
static void printk(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	size_t pos = strlen(output), avail = sizeof(output) - pos;
	int n = vsnprintf(output + pos, avail, fmt, args);
	assert(n >= 0 && (size_t)n < avail);
	va_end(args);
}
static bool network_matches_ssid(const uint8_t *name, size_t len)
{
	return len == 4 && !memcmp(name, "test", 4);
}

#include "radio_join.h"

static void recycle(whd_scan_result_t **result, void *user, whd_scan_status_t status)
{
	assert(!join_lock.held && user == &received);
	if (status == WHD_SCAN_INCOMPLETE) {
		memset(*result, 0, sizeof(**result));
		++received;
	}
}

static void deliver(whd_scan_result_t ap)
{
	whd_scan_result_t *p = &ap;
	observe_ap_scan(&p, &received, WHD_SCAN_INCOMPLETE);
	assert(!ap.channel);
}

static void scan(void)
{
	const whd_security_t auth = WHD_SECURITY_WPA2_AES_PSK;
	const whd_scan_result_t peer = {
		.SSID = {4, "test"}, .BSSID = {{2, 3, 4, 5, 6, 7}}, .channel = 2,
		.band = WHD_802_11_BAND_2_4GHZ, .security = auth, .signal_strength = -20,
	};
	whd_scan_result_t ap = {0}, r;
	start_ap_scan(recycle);
	deliver(peer);
	assert(!begin_join(&ap, &peer.SSID, auth)); /* No completion callback. */
	end_join();
	start_ap_scan(recycle);
	deliver(peer);
	observe_ap_scan(NULL, &received, WHD_SCAN_ABORTED);
	assert(!begin_join(&ap, &peer.SSID, auth));
	end_join();
	start_ap_scan(recycle);
	r = peer; r.SSID.length = 3; deliver(r);
	r = peer; r.band = 2; deliver(r);
	r = peer; r.security = WPA2_SECURITY | TKIP_ENABLED; deliver(r);
	r = peer; r.security = 0; deliver(r);
	r = peer; r.security |= 0x02000000; deliver(r); /* Enterprise */
	r = peer; r.BSSID.octet[0] = 1; deliver(r);
	r = peer; memset(&r.BSSID, 0, sizeof(r.BSSID)); deliver(r);
	assert(!best_ap.eligible);
	const int dbm[] = {-66, -30, -56, -45};
	for (unsigned i = 0; i < ARRAY_SIZE(dbm); ++i) {
		r = peer;
		r.BSSID.octet[5] = i;
		r.security |= FBT_ENABLED;
		r.signal_strength = dbm[i];
		deliver(r);
	}
	observe_ap_scan(NULL, &received, WHD_SCAN_COMPLETED_SUCCESSFULLY);
	assert(received == 13 && best_ap.eligible == 4);
	assert(begin_join(&ap, &peer.SSID, auth));
	assert(ap.security == auth && ap.channel == 2 && ap.BSSID.octet[5] == 1);
	assert(!best_ap.bssid.octet[0] && !best_ap.complete);
}

const whd_event_num_t join_events[] = { WLC_E_SET_SSID, WLC_E_LINK, WLC_E_AUTH, WLC_E_DEAUTH_IND,
	WLC_E_DISASSOC_IND, WLC_E_PSK_SUP, WLC_E_CSA_COMPLETE_IND, WLC_E_NONE };
static whd_event_handler_t callback;
static struct driver driver;
static struct iface station = {&driver, 0};
static void *original(whd_interface_t iface, const whd_event_header_t *e,
		      const uint8_t *data, void *user)
{
	assert(!join_lock.held && iface == &station && !data && user == &forwarded);
	++forwarded;
	uint32_t *mask = driver.internal_info.whd_join_status;
	if (e->event_type == WLC_E_AUTH) *mask |= 2;
	if (e->event_type == WLC_E_LINK) *mask |= 4;
	if (e->event_type == WLC_E_PSK_SUP) {
		*mask |= 0x80;
		return NULL; /* WHD releases the semaphore context. */
	}
	return user;
}

whd_result_t __real_whd_management_set_event_handler(whd_interface_t iface,
		const whd_event_num_t *events, whd_event_handler_t fn, void *user, uint16_t *idx)
{
	assert(iface == &station && user == &forwarded);
	if (fn != original) {
		size_t n = ARRAY_SIZE(join_events) - 1;
		assert(!memcmp(events, join_events, n * sizeof(*events)));
		assert(events[n] == WLC_E_ASSOC && events[n+1] == WLC_E_REASSOC &&
		       events[n+2] == WLC_E_PRUNE && events[n+3] == WLC_E_NONE);
	}
	callback = fn;
	*idx = 5;
	return 42;
}

static void event(whd_event_header_t e)
{
	now += 10;
	void *result = callback(&station, &e, NULL, &forwarded);
	assert(result == (e.event_type == WLC_E_PSK_SUP ? NULL : &forwarded));
}

int main(void)
{
	report_join();
	assert(!*output);
	scan();
	const whd_event_num_t other[] = {WLC_E_AUTH, WLC_E_NONE};
	uint16_t idx;
	assert(__wrap_whd_management_set_event_handler(&station, other, original,
						      &forwarded, &idx) == 42 && callback == original);
	assert(__wrap_whd_management_set_event_handler(&station, join_events, original,
						      &forwarded, &idx) == 42 && idx == 5);
	event((whd_event_header_t){.event_type = WLC_E_ASSOC, .bsscfgidx = WHD_INTERFACE_MAX});
	assert(!trace.count);
	for (int i = 0; i < 10; ++i) event((whd_event_header_t){.event_type = WLC_E_PRUNE});
	event((whd_event_header_t){.event_type = WLC_E_AUTH});
	event((whd_event_header_t){.event_type = WLC_E_ASSOC});
	event((whd_event_header_t){.event_type = WLC_E_LINK, .flags = 1});
	event((whd_event_header_t){.event_type = WLC_E_PSK_SUP, .status = 264, .reason = 527});
	assert(forwarded == 3);
	driver.internal_info.whd_join_status[0] = 0;
	end_join();
	event((whd_event_header_t){.event_type = WLC_E_REASSOC});
	report_join();
	assert(strstr(output, "mode=specific candidates=4 ch=2 RSSI=-30") && !strstr(output, "test"));
	assert(strstr(output, "events=14\nJoin #3 ") && strstr(output, "LINK_UP"));
	assert(strstr(output, "Join #14 +150 ms WAIT_M3 status=264 reason=527 mask=0x086"));
	char copy[sizeof(output)];
	strcpy(copy, output);
	output[0] = 0;
	report_join();
	assert(!strcmp(output, copy));
	return 0;
}
