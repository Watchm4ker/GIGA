/* Simulate the pinned WHD backplane calls without a radio or vendor data. */
#include <assert.h>
#include <stdint.h>
#include <string.h>

typedef uint32_t whd_result_t;
typedef void *whd_driver_t;
#define BACKPLANE_FUNCTION 1
#define BACKPLANE_WINDOW_SIZE 0x8000u
#define BACKPLANE_ADDRESS_MASK (BACKPLANE_WINDOW_SIZE - 1)
#define CHIPCOMMON_BASE_ADDRESS 0x18000000u
#define WHD_BADARG 1
#define WHD_WLAN_SDIO_ERROR 2

enum { BASE = 0x7fd80, OFFSET = 0x7d80, SIZE = 634, TIMEOUT = 0xffffff8cu };
enum fault { NONE, WINDOW, WRITE, READ, MISMATCH, RESTORE, BOTH };
static enum fault fault;
static unsigned windows, writes, reads, at;
static uint8_t ram[BACKPLANE_WINDOW_SIZE], data[SIZE];

static whd_result_t whd_bus_set_backplane_window(whd_driver_t driver, uint32_t address)
{
	assert(driver == ram);
	if (++windows == 1) {
		assert(address == BASE);
		return fault == WINDOW ? TIMEOUT : 0;
	}
	assert(windows == 2 && address == CHIPCOMMON_BASE_ADDRESS);
	return fault == RESTORE || fault == BOTH ? 3 : 0;
}

static whd_result_t whd_bus_write_register_value(whd_driver_t driver, unsigned fn,
						uint32_t addr, uint8_t length, uint32_t value)
{
	assert(driver == ram && windows == 1 && !reads && fn == 1 && length == 1);
	assert(writes < SIZE && addr == OFFSET + writes && value == data[writes]);
	if (writes++ == at && (fault == WRITE || fault == BOTH)) return TIMEOUT;
	ram[addr] = value;
	return 0;
}

static whd_result_t whd_bus_read_register_value(whd_driver_t driver, unsigned fn,
					       uint32_t addr, uint8_t length, uint8_t *value)
{
	assert(driver == ram && windows == 1 && writes == SIZE && fn == 1 && length == 1);
	assert(reads < SIZE && addr == OFFSET + reads);
	unsigned index = reads++;
	if (index == at && fault == READ) return TIMEOUT;
	*value = ram[addr] ^ (index == at && fault == MISMATCH);
	return 0;
}

#include "radio_nvram.h"

static void run(enum fault test, const char *phase, whd_result_t expected,
		unsigned written, unsigned verified)
{
	struct nvram_progress p = {0};
	fault = test;
	windows = writes = reads = 0;
	memset(ram, 0xaa, sizeof(ram));
	assert(radio_write_nvram(ram, BASE, data, SIZE, &p) == expected);
	assert(p.result == expected && !strcmp(p.phase, phase) && p.requested == SIZE);
	assert(windows == 2 && p.written == written && p.verified == verified);
	assert(writes == written + (test == WRITE || test == BOTH));
	assert(reads == verified + (test == READ || test == MISMATCH));
	assert(!memcmp(ram + OFFSET, data, written));
	assert(ram[OFFSET - 1] == 0xaa);
	for (unsigned i = OFFSET + written; i < sizeof(ram); ++i) assert(ram[i] == 0xaa);
}

int main(void)
{
	for (unsigned i = 0; i < SIZE; ++i) data[i] = (uint8_t)(i * 13);
	run(NONE, "done", 0, SIZE, SIZE);
	run(WINDOW, "window", TIMEOUT, 0, 0);
	run(RESTORE, "restore", 3, SIZE, SIZE);
	for (at = 0; at < SIZE; ++at) {
		run(WRITE, "write", TIMEOUT, at, 0);
		run(BOTH, "write", TIMEOUT, at, 0);
		run(READ, "read", TIMEOUT, SIZE, at);
		run(MISMATCH, "mismatch", WHD_WLAN_SDIO_ERROR, SIZE, at);
	}
	struct nvram_progress p = {0};
	windows = 0;
	assert(radio_write_nvram(ram, BASE + 7, data, SIZE, &p) == WHD_BADARG);
	assert(!windows && !strcmp(p.phase, "range"));
	return 0;
}
