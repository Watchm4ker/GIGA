/* Exercise the application adapter with exact-size synthetic WHD buffers. */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef void *whd_driver_t;
typedef uint32_t whd_result_t;
typedef enum { BUS_READ, BUS_WRITE } whd_bus_transfer_direction_t;
typedef enum { BUS_FUNCTION, BACKPLANE_FUNCTION, WLAN_FUNCTION } whd_bus_function_t;
typedef enum { SDIO_BLOCK_MODE, SDIO_BYTE_MODE = 4 } sdio_transfer_mode_t;
typedef enum { RESPONSE_NEEDED, NO_RESPONSE } sdio_response_needed_t;
typedef unsigned atomic_t;
#define SDIO_64B_BLOCK 64u
#define WHD_BADARG 5
#define WHD_TIMEOUT 2
#define ROUND_UP(x, n) (((x) + (n) - 1) / (n) * (n))
#define __aligned(n) __attribute__((aligned(n)))
#define atomic_inc(p) (++*(p))
#define atomic_get(p) (*(p))
static bool atomic_cas(atomic_t *p, unsigned before, unsigned after)
{
	if (*p != before) return false;
	*p = after;
	return true;
}
#define BUS_HEADER_LEN 12
#define CONTROL_HEADER 0
#define CDCF_IOC_SET 2
#define WLC_SET_WSEC_PMK 268
#define WSEC_PASSPHRASE 1
#define WSEC_MAX_PSK_LEN 64
typedef struct { uint32_t cmd, len, flags, status; } cdc_header_t;
typedef struct { uint16_t key_len, flags; uint8_t key[65]; } wsec_pmk_t;
static uint16_t sys_get_le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t sys_get_le32(const uint8_t *p)
{
	return sys_get_le16(p) | ((uint32_t)sys_get_le16(p + 2) << 16);
}
static bool network_matches_passphrase(const uint8_t *key, size_t len)
{
	return len == 9 && !memcmp(key, "test-only", len);
}
#define K_MUTEX_DEFINE(name) int name
#define CONFIG_SD_DATA_TIMEOUT 10000
#define K_MSEC(n) (n)
static int busy;
static int k_mutex_lock(int *lock, int ms)
{
	assert(!*lock && ms == CONFIG_SD_DATA_TIMEOUT);
	if (busy) return -1;
	*lock = 1;
	return 0;
}
static void k_mutex_unlock(int *lock)
{
	assert(*lock);
	*lock = 0;
}
#include "radio_packets.h"

static unsigned calls, result, length, wire_size;
static uint8_t *payload;
static uint32_t response_word;
static whd_bus_function_t function;
static sdio_transfer_mode_t transfer;
static whd_bus_transfer_direction_t direction;

whd_result_t __real_whd_bus_sdio_cmd53(whd_driver_t driver, whd_bus_transfer_direction_t dir,
		whd_bus_function_t fn, sdio_transfer_mode_t mode, uint32_t address,
		uint16_t size, uint8_t *data, sdio_response_needed_t need, uint32_t *response)
{
	assert(driver == &calls && fn == function && mode == transfer && dir == direction);
	assert(address == 0 && need == RESPONSE_NEEDED && response == &response_word);
	assert(size == wire_size && !calls++);
	if (wire_size == length) {
		assert(data == payload && !packet_lock);
	} else {
		assert(data == packet && packet_lock && !(size % 64));
		if (dir == BUS_WRITE) {
			assert(!memcmp(data, payload, length));
			for (unsigned i = length; i < size; ++i) assert(data[i] == 0);
		}
	}
	if (dir == BUS_READ) memset(data, 0x5a, size);
	return result;
}

static whd_result_t send_packet(void)
{
	return __wrap_whd_bus_sdio_cmd53(&calls, direction, function, transfer,
					 0, length, payload, RESPONSE_NEEDED, &response_word);
}

static void check(unsigned n, unsigned expected, unsigned rc)
{
	calls = 0;
	length = n;
	wire_size = expected;
	result = rc;
	payload = malloc(n);
	assert(payload);
	memset(payload, 0xa5, n);
	assert(send_packet() == rc && calls == 1 && !packet_lock);
	uint8_t value = (direction == BUS_READ && !rc) ? 0x5a : 0xa5;
	for (unsigned i = 0; i < n; ++i) assert(payload[i] == value);
	for (unsigned i = 0; i < sizeof(packet); ++i) assert(!packet[i]);
	free(payload);
}

static void check_command(void)
{
	/* 98-byte SDPCM frame plus four trailing bytes in the WHD allocation. */
	uint8_t tx[102] = {98, 0, 0x9d, 0xff, 1, 0, 0, 12, [12] = 12, 1,
			  [16] = 70, [20] = 2, [28] = 9, 0, 1};
	memcpy(tx + 32, "test-only", 9);
	wpa_request = WPA_MATCH;
	assert(!strcmp(wpa_checks[wpa_request], "match"));
	wpa_command = WPA_PENDING;
	for (unsigned n = 0; n < 98; ++n) {
		uint8_t *short_tx = malloc(n + 1);
		assert(short_tx);
		memcpy(short_tx + 1, tx, n);
		check_wpa_command(short_tx + 1, n);
		assert(wpa_command == (n < 28 ? WPA_PENDING : WPA_FORMAT));
		wpa_command = WPA_PENDING;
		free(short_tx);
	}
	tx[5] = 2;
	check_wpa_command(tx, sizeof(tx));
	tx[5] = 0;
	tx[12]++;
	check_wpa_command(tx, sizeof(tx));
	assert(wpa_command == WPA_PENDING);
	tx[12]--;
	tx[28] = 255;
	check_wpa_command(tx, sizeof(tx));
	assert(wpa_command == WPA_FORMAT);
	tx[28] = 9;
	for (unsigned i = 32; i < 41; ++i) {
		wpa_command = WPA_PENDING;
		tx[i] ^= 1;
		check_wpa_command(tx, sizeof(tx));
		assert(wpa_command == WPA_DIFFERENT);
		tx[i] ^= 1;
	}
	wpa_command = WPA_PENDING;
	payload = tx;
	length = sizeof(tx);
	wire_size = 128;
	function = WLAN_FUNCTION;
	direction = BUS_WRITE;
	transfer = SDIO_BLOCK_MODE;
	result = calls = 0;
	assert(!send_packet() && calls == 1 && wpa_command == WPA_MATCH);
	assert(!memcmp(tx + 32, "test-only", 9));
	for (unsigned i = 0; i < wire_size; ++i) assert(!packet[i]);
}

int main(void)
{
	for (unsigned d = 0; d < 2; ++d) {
		direction = d ? BUS_WRITE : BUS_READ;
		transfer = SDIO_BLOCK_MODE;
		function = BUS_FUNCTION;
		check(100, 100, 0);
		function = BACKPLANE_FUNCTION;
		check(512, 512, 0);
		check(100, 100, 0);
		function = WLAN_FUNCTION;
		transfer = SDIO_BYTE_MODE;
		for (unsigned n = 1; n < 64; ++n) check(n, n, 0);
		transfer = SDIO_BLOCK_MODE;
		for (unsigned n = 64; n <= RADIO_PACKET_MAX; ++n)
			check(n, ((n + 63) / 64) * 64, 0);
		/* A failed read may touch the scratch buffer, never the destination. */
		check(100, 128, 0xfffffffbU);
	}
	assert(padded_rx == 2301 && padded_tx == 2301 && padded_errors == 2);
	calls = 0;
	uint8_t byte = 0;
	payload = &byte;
	length = 2401;
	assert(send_packet() == WHD_BADARG);
	length = 100;
	busy = 1;
	assert(send_packet() == WHD_TIMEOUT);
	busy = 0;
	payload = NULL;
	assert(send_packet() == WHD_BADARG);
	assert(!calls && !packet_lock && padded_errors == 5);
	check_command();
}
