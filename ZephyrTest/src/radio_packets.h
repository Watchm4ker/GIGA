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
