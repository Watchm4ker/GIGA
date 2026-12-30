#pragma once
#include <string.h>

/* WHD declares this custom HAL entry point in whd_bus_sdio_protocol.c.
 * Include after its SDIO header. The native test provides the same interface.
 */
extern whd_result_t __real_whd_bus_sdio_cmd53(whd_driver_t, whd_bus_transfer_direction_t,
		whd_bus_function_t, sdio_transfer_mode_t, uint32_t, uint16_t, uint8_t *,
		sdio_response_needed_t, uint32_t *);

/* Zephyr 4.5.1 uses 2400-byte AIROC packet buffers. WHD asks for a whole
 * number of 64-byte blocks on the wire, but owns only the payload bytes.
 * Never read padding from, or write it into, the caller's buffer.
 */
#define RADIO_PACKET_MAX 2400u
static uint8_t packet[ROUND_UP(RADIO_PACKET_MAX, SDIO_64B_BLOCK)] __aligned(4);
static K_MUTEX_DEFINE(packet_lock);
static atomic_t padded_rx, padded_tx, padded_errors;

/* Only observe our own outgoing WIFI5 passphrase command during the single
 * join. Compare it in place with the compiled value. Store no key material.
 * WHD's SDPCM length excludes transport padding. The 12-byte SDPCM header
 * is followed by the CDC control header and a little-endian wsec_pmk_t.
 */
enum wpa_check { WPA_UNSEEN, WPA_PENDING, WPA_MATCH, WPA_DIFFERENT, WPA_FORMAT };
static const char *const wpa_checks[] = {"unseen", "pending", "match", "different", "format"};
static atomic_t wpa_request, wpa_command;

static void check_wpa_command(const uint8_t *p, size_t n)
{
	const size_t header = BUS_HEADER_LEN + sizeof(cdc_header_t);
	if (atomic_get(&wpa_command) != WPA_PENDING || n < header ||
	    p[5] != CONTROL_HEADER || p[7] != BUS_HEADER_LEN) return;
	const uint8_t *cdc = p + BUS_HEADER_LEN;
	if (sys_get_le32(cdc + offsetof(cdc_header_t, cmd)) != WLC_SET_WSEC_PMK ||
	    !(sys_get_le32(cdc + offsetof(cdc_header_t, flags)) & CDCF_IOC_SET)) return;
	const uint8_t *body = p + header;
	uint16_t frame = sys_get_le16(p);
	enum wpa_check outcome = WPA_FORMAT;
	if (frame <= n && frame == header + sizeof(wsec_pmk_t) &&
	    (frame ^ sys_get_le16(p + 2)) == UINT16_MAX &&
	    sys_get_le32(cdc + offsetof(cdc_header_t, len)) == sizeof(wsec_pmk_t) &&
	    sys_get_le16(body + offsetof(wsec_pmk_t, flags)) == WSEC_PASSPHRASE) {
		uint16_t len = sys_get_le16(body + offsetof(wsec_pmk_t, key_len));
		if (len <= WSEC_MAX_PSK_LEN)
			outcome = network_matches_passphrase(body + offsetof(wsec_pmk_t, key), len)
				? WPA_MATCH : WPA_DIFFERENT;
	}
	atomic_cas(&wpa_command, WPA_PENDING, outcome);
}

whd_result_t __wrap_whd_bus_sdio_cmd53(whd_driver_t driver, whd_bus_transfer_direction_t dir,
		whd_bus_function_t fn, sdio_transfer_mode_t mode, uint32_t address,
		uint16_t size, uint8_t *data, sdio_response_needed_t need, uint32_t *response)
{
	/* Leave function 0/1, byte mode (including the four-byte RX header)
	 * and complete blocks on their original paths.
	 */
	if (fn != WLAN_FUNCTION || mode != SDIO_BLOCK_MODE || !(size % SDIO_64B_BLOCK)) {
		return __real_whd_bus_sdio_cmd53(driver, dir, fn, mode, address,
						size, data, need, response);
	}
	if (!data || size > RADIO_PACKET_MAX || (dir != BUS_READ && dir != BUS_WRITE)) {
		atomic_inc(&padded_errors);
		return WHD_BADARG;
	}
	if (k_mutex_lock(&packet_lock, K_MSEC(CONFIG_SD_DATA_TIMEOUT))) {
		atomic_inc(&padded_errors);
		return WHD_TIMEOUT;
	}
	uint16_t wire = ROUND_UP(size, SDIO_64B_BLOCK);
	if (dir == BUS_WRITE) {
		atomic_inc(&padded_tx);
		memcpy(packet, data, size);
		memset(packet + size, 0, wire - size);
		check_wpa_command(packet, size);
	} else {
		atomic_inc(&padded_rx);
	}
	whd_result_t rc = __real_whd_bus_sdio_cmd53(driver, dir, fn, mode, address,
						  wire, packet, need, response);
	if (rc) atomic_inc(&padded_errors);
	else if (dir == BUS_READ) memcpy(data, packet, size);
	memset(packet, 0, wire);
	k_mutex_unlock(&packet_lock);
	return rc;
}
