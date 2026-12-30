#pragma once
#include <string.h>

/* One scan and one join per boot. Use the original WHD result before AIROC
 * translates its security flags and recycles the record. Keep no pointers
 * into the scan buffer. Only the selected BSSID is needed until the join.
 */
static struct k_spinlock join_lock;
static whd_scan_result_callback_t scan_handler;
static struct {
	whd_mac_t bssid;
	int16_t rssi;
	uint8_t channel;
	uint32_t security, eligible;
	bool complete;
} best_ap;

static bool eligible_ap(const whd_scan_result_t *r)
{
	static const uint8_t zero[6];
	const uint32_t required = WPA2_SECURITY | AES_ENABLED;
	const uint32_t allowed = required | FBT_ENABLED | WPA3_SECURITY | WPA_SECURITY |
				 TKIP_ENABLED | WPA2_SHA256_SECURITY;
	uint32_t security = r->security;
	return network_matches_ssid(r->SSID.value, r->SSID.length) &&
	       r->bss_type == WHD_BSS_TYPE_INFRASTRUCTURE &&
	       r->band == WHD_802_11_BAND_2_4GHZ && r->channel >= 1 && r->channel <= 14 &&
	       !(r->BSSID.octet[0] & 1u) && memcmp(r->BSSID.octet, zero, sizeof(zero)) &&
	       (security & required) == required && !(security & ~allowed);
}

static void start_ap_scan(whd_scan_result_callback_t cb)
{
	k_spinlock_key_t k = k_spin_lock(&join_lock);
	memset(&best_ap, 0, sizeof(best_ap));
	scan_handler = cb;
	k_spin_unlock(&join_lock, k);
}

static void observe_ap_scan(whd_scan_result_t **result, void *user, whd_scan_status_t status)
{
	const whd_scan_result_t *r = result ? *result : NULL;
	k_spinlock_key_t k = k_spin_lock(&join_lock);
	whd_scan_result_callback_t cb = scan_handler;
	if (status == WHD_SCAN_INCOMPLETE && r && eligible_ap(r)) {
		if (!best_ap.eligible || r->signal_strength > best_ap.rssi) {
			best_ap.bssid = r->BSSID;
			best_ap.channel = r->channel;
			best_ap.rssi = r->signal_strength;
			best_ap.security = r->security;
		}
		++best_ap.eligible;
	} else if (status != WHD_SCAN_INCOMPLETE) {
		best_ap.complete = status == WHD_SCAN_COMPLETED_SUCCESSFULLY;
	}
	k_spin_unlock(&join_lock, k);
	cb(result, user, status);
}

/* The join code clears the status on failure before the API returns.
 * Snapshot the last few transitions after WHD has processed each event.
 * Do not copy the event payload, MAC, SSID, or any credential material.
 */
struct join_event {
	uint32_t ms, type, status, reason, mask;
	bool link_up;
};
struct join_trace {
	struct join_event events[12];
	uint32_t count, start, elapsed;
	bool started, active, directed;
};
static struct join_trace trace;

static bool begin_join(whd_scan_result_t *ap, const whd_ssid_t *ssid, whd_security_t auth)
{
	k_spinlock_key_t k = k_spin_lock(&join_lock);
	bool directed = ssid && network_matches_ssid(ssid->value, ssid->length) &&
			auth == WHD_SECURITY_WPA2_AES_PSK && best_ap.complete && best_ap.eligible;
	if (directed) {
		ap->SSID = *ssid;
		ap->BSSID = best_ap.bssid;
		ap->channel = best_ap.channel;
		ap->band = WHD_802_11_BAND_2_4GHZ;
		ap->bss_type = WHD_BSS_TYPE_INFRASTRUCTURE;
		/* The scan flags can include transition modes and fast roaming.
		 * Always pass the requested WPA2-AES profile to WHD.
		 */
		ap->security = auth;
	}
	memset(&best_ap.bssid, 0, sizeof(best_ap.bssid));
	best_ap.complete = false;
	trace = (struct join_trace){.start = k_uptime_get_32(), .started = true, .active = true,
				    .directed = directed};
	k_spin_unlock(&join_lock, k);
	return directed;
}

static void end_join(void)
{
	k_spinlock_key_t k = k_spin_lock(&join_lock);
	trace.elapsed = k_uptime_get_32() - trace.start;
	trace.active = false;
	k_spin_unlock(&join_lock, k);
}

/* The pinned WIFI5 implementation exports this list from whd_wifi_api.c.
 * Only intercept that registration. Pass through the original callback's
 * context and return value, including its semaphore teardown on completion.
 */
extern const whd_event_num_t join_events[];
extern __typeof__(whd_management_set_event_handler) __real_whd_management_set_event_handler;
static whd_event_handler_t join_handler;

static void *observe_join(whd_interface_t iface, const whd_event_header_t *event,
			  const uint8_t *data, void *user)
{
	uint32_t type = event->event_type;
	if (type != WLC_E_ASSOC && type != WLC_E_REASSOC && type != WLC_E_PRUNE)
		user = join_handler(iface, event, data, user);

	if (iface && iface->whd_driver && event->bsscfgidx == iface->bsscfgidx &&
	    event->bsscfgidx < WHD_INTERFACE_MAX) {
		k_spinlock_key_t k = k_spin_lock(&join_lock);
		if (trace.active) {
			struct join_event *e = &trace.events[trace.count++ % ARRAY_SIZE(trace.events)];
			e->ms = k_uptime_get_32() - trace.start;
			e->type = type;
			e->status = event->status;
			e->reason = event->reason;
			e->link_up = (event->flags & 1u) != 0;
			e->mask = iface->whd_driver->internal_info.whd_join_status[event->bsscfgidx];
		}
		k_spin_unlock(&join_lock, k);
	}
	return user;
}

whd_result_t __wrap_whd_management_set_event_handler(whd_interface_t iface,
		const whd_event_num_t *events, whd_event_handler_t handler, void *user,
		uint16_t *index)
{
	if (events != join_events || !handler)
		return __real_whd_management_set_event_handler(iface, events, handler, user, index);

	/* WHD copies the list at registration. The three extra events are for
	 * observation only and never enter WHD's join state machine.
	 */
	whd_event_num_t list[WHD_MAX_EVENT_SUBSCRIPTION];
	size_t n = 0;
	while (events[n] != WLC_E_NONE) {
		if (n + 4 >= ARRAY_SIZE(list))
			return __real_whd_management_set_event_handler(iface, events, handler, user, index);
		list[n] = events[n];
		++n;
	}
	list[n++] = WLC_E_ASSOC;
	list[n++] = WLC_E_REASSOC;
	list[n++] = WLC_E_PRUNE;
	list[n] = WLC_E_NONE;
	join_handler = handler;
	return __real_whd_management_set_event_handler(iface, list, observe_join, user, index);
}

static const char *join_event_name(const struct join_event *e)
{
	switch (e->type) {
	case WLC_E_SET_SSID: return "SET_SSID";
	case WLC_E_AUTH: return "AUTH";
	case WLC_E_ASSOC: return "ASSOC";
	case WLC_E_REASSOC: return "REASSOC";
	case WLC_E_PRUNE: return "PRUNE";
	case WLC_E_LINK: return e->link_up ? "LINK_UP" : "LINK_DOWN";
	case WLC_E_DEAUTH_IND: return "DEAUTH";
	case WLC_E_DISASSOC_IND: return "DISASSOC";
	case WLC_E_PSK_SUP:
		switch (e->status) {
		case WLC_SUP_KEYED: return "KEYED";
		case WLC_SUP_KEYXCHANGE_WAIT_M1: return "WAIT_M1";
		case WLC_SUP_KEYXCHANGE_WAIT_M3: return "WAIT_M3";
		case WLC_SUP_KEYXCHANGE_WAIT_G1: return "WAIT_G1";
		default: return "PSK_SUP";
		}
	default: return "OTHER";
	}
}

static void report_join(void)
{
	k_spinlock_key_t k = k_spin_lock(&join_lock);
	struct join_trace log = trace;
	unsigned eligible = best_ap.eligible, channel = best_ap.channel, security = best_ap.security;
	int signal = best_ap.rssi;
	k_spin_unlock(&join_lock, k);
	if (!log.started) return;

	uint32_t ms = log.active ? k_uptime_get_32() - log.start : log.elapsed;
	printk("Join mode=%s candidates=%u ch=%u RSSI=%d advertised=0x%08x ms=%u events=%u\n",
	       log.directed ? "specific" : "ssid", eligible, channel, signal, security, ms, log.count);
	unsigned count = MIN(log.count, ARRAY_SIZE(log.events));
	for (unsigned i = 0; i < count; ++i) {
		if (i % 4 == 0) k_msleep(8);
		unsigned seq = log.count - count + i;
		const struct join_event *e = &log.events[seq % ARRAY_SIZE(log.events)];
		printk("Join #%u +%u ms %s status=%u reason=%u mask=0x%03x\n",
		       seq + 1, e->ms, join_event_name(e), e->status, e->reason, e->mask);
	}
	k_msleep(8);
}
