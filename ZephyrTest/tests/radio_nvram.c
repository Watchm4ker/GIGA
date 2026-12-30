/* Simulate WHD's 32-bit backplane API. Use synthetic data, never credentials. */
#include <assert.h>
#include <stdint.h>
#include <string.h>

typedef uint32_t whd_result_t;
typedef void *whd_driver_t;
#define BACKPLANE_WINDOW_SIZE 0x8000u
#define BACKPLANE_ADDRESS_MASK (BACKPLANE_WINDOW_SIZE - 1)
#define CHIPCOMMON_BASE_ADDRESS 0x18000000u
#define WHD_BADARG 1
#define WHD_WLAN_SDIO_ERROR 2
#define TIMEOUT 0xffffff8cu

enum fault { NONE, WRITE, READ, MISMATCH, ALL_BAD, REPEAT_LAST, ZEROS };
static enum fault fault;
static unsigned base, size, padded, at, writes, reads, restores;
static uint8_t ram[BACKPLANE_WINDOW_SIZE], data[634];

static whd_result_t whd_bus_set_backplane_window(whd_driver_t driver, uint32_t address)
{
	assert(driver == ram && address == CHIPCOMMON_BASE_ADDRESS);
	++restores;
	return 3; /* Cleanup must not hide the transport failure. */
}

static whd_result_t whd_bus_write_backplane_value(whd_driver_t driver, uint32_t addr,
						 uint8_t length, uint32_t word)
{
	assert(driver == ram && !reads && length == 4 && !(addr & 3));
	assert(writes < padded && addr == base + writes);
	writes += 4;
	if (fault == WRITE && addr == base + at) return TIMEOUT;
	memcpy(ram + (addr & BACKPLANE_ADDRESS_MASK), &word, 4);
	return 0;
}

static whd_result_t whd_bus_read_backplane_value(whd_driver_t driver, uint32_t addr,
						uint8_t length, uint8_t *out)
{
	assert(driver == ram && writes == padded && length == 4 && !(addr & 3));
	assert(reads < padded && addr == base + reads);
	reads += 4;
	if (fault == READ && addr == base + at) return TIMEOUT;
	memcpy(out, ram + (addr & BACKPLANE_ADDRESS_MASK), 4);
	if (fault == MISMATCH && addr == base + (at & ~3u)) out[at % 4] ^= 1;
	if (fault == ALL_BAD) {
		for (unsigned i = 0; i < 4; ++i) out[i] ^= 1;
	}
	if (fault == REPEAT_LAST) memcpy(out, ram + (base & BACKPLANE_ADDRESS_MASK) + padded - 4, 4);
	if (fault == ZEROS) memset(out, 0, 4);
	return 0;
}

#include "radio_nvram.h"

static void run(enum fault test, const char *phase, whd_result_t expected)
{
	struct radio_word_progress p;
	unsigned offset = base & BACKPLANE_ADDRESS_MASK;
	fault = test;
	writes = reads = restores = 0;
	memset(ram, 0xaa, sizeof(ram));
	assert(radio_write_words(ram, base, data, size, &p) == expected);
	assert(p.result == expected && !strcmp(p.phase, phase) && p.requested == size);
	assert(restores == (test == WRITE || test == READ));
	assert(writes == (test == WRITE ? at + 4 : padded));
	assert(reads == (test == WRITE ? 0 : test == READ ? at + 4 : padded));
	assert(p.words_read == (test == READ ? at : reads) / 4);
	assert(p.written == (test == WRITE ? at : size));
	assert(p.verified == (test == WRITE || test == ALL_BAD ? 0 :
			      test == READ ? at : size - (test == MISMATCH && at < size)));
	assert(p.mismatches == (test == ALL_BAD ? padded : test == MISMATCH));
	if (p.mismatches) assert(p.first_bad == (test == ALL_BAD ? 0 : at));
	assert(!memcmp(ram + offset, data, p.written));
	if (test != WRITE) {
		for (unsigned i = size; i < padded; ++i) assert(!ram[offset + i]);
	}
	/* In particular, the four-byte WHD NVRAM size token is outside our writes. */
	assert(ram[offset - 1] == 0xaa);
	for (unsigned i = offset + (test == WRITE ? at : padded); i < sizeof(ram); ++i) {
		assert(ram[i] == 0xaa);
	}
}

/* Synthetic tail with the same two possible matches as the v5 observation.
 * The full test compares patterns without copying the vendor image here.
 */
static void check_repeated_words(void)
{
	struct radio_word_progress p;
	base = 0x66e00;
	size = 45;
	padded = 48;
	for (unsigned i = 0; i < size; ++i) data[i] = i + 1;
	data[26] = 0;
	fault = REPEAT_LAST;
	writes = reads = restores = 0;
	assert(radio_write_words(ram, base, data, size, &p) == WHD_WLAN_SDIO_ERROR);
	assert(p.first_bad == 0 && p.verified == 2 && p.mismatches == 43);
	assert(p.words_read == 12 && p.last_word_matches == 12 && !p.zero_words);
	fault = ZEROS;
	writes = reads = restores = 0;
	assert(radio_write_words(ram, base, data, size, &p) == WHD_WLAN_SDIO_ERROR);
	assert(p.verified == 1 && p.mismatches == 44);
	assert(p.words_read == 12 && !p.last_word_matches && p.zero_words == 12);
}

static void exercise(unsigned address, unsigned length)
{
	base = address;
	size = length;
	padded = (size + 3) & ~3u;
	run(NONE, "done", 0);
	run(ALL_BAD, "mismatch", WHD_WLAN_SDIO_ERROR);
	for (at = 0; at < padded; ++at) {
		if (at % 4 == 0) {
			run(WRITE, "write", TIMEOUT);
			run(READ, "read", TIMEOUT);
		}
		run(MISMATCH, at < size ? "mismatch" : "padding", WHD_WLAN_SDIO_ERROR);
	}
}

int main(void)
{
	for (unsigned i = 0; i < sizeof(data); ++i) data[i] = (uint8_t)(i * 13);
	exercise(0x66e00, 45);
	exercise(0x7fd80, 634);
	exercise(0x100, 3);
	exercise(0x100, 4);
	check_repeated_words();
	struct radio_word_progress p;
	writes = reads = restores = 0;
	assert(radio_write_words(ram, 0x100, data, 0, &p) == WHD_BADARG);
	assert(radio_write_words(ram, 0x101, data, 4, &p) == WHD_BADARG);
	assert(radio_write_words(ram, 0x7fffc, data, 5, &p) == WHD_BADARG);
	assert(!writes && !reads && !restores && !strcmp(p.phase, "range"));
	return 0;
}
