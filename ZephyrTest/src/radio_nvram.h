#pragma once
#include <string.h>

/* Include after WHD's bus interface and chip register definitions. The host
 * test implements the same word operations against simulated radio RAM.
 */
struct radio_word_progress {
	const char *phase;
	uint32_t requested, written, verified;
	uint32_t first_bad, mismatches;
	uint32_t words_read, last_word_matches, zero_words;
	whd_result_t result;
};

/* The last firmware fragment and 1DX NVRAM each fit in one backplane window.
 * Use WHD's four-byte accessor so it selects the 32-bit window and CMD53.
 * The two resources have space up to the next word boundary. Do not read
 * beyond the source or include zero fill in the payload counters.
 */
static whd_result_t radio_write_words(whd_driver_t driver, uint32_t address,
				      const uint8_t *data, uint32_t size,
				      struct radio_word_progress *p)
{
	*p = (struct radio_word_progress){.phase = "range", .requested = size};
	if (!size || (address & 3u) ||
	    size > BACKPLANE_WINDOW_SIZE - (address & BACKPLANE_ADDRESS_MASK)) {
		p->result = WHD_BADARG;
		return p->result;
	}

	p->phase = "write";
	for (uint32_t i = 0; i < size; i += 4) {
		uint32_t word = 0;
		uint32_t n = size - i < 4 ? size - i : 4;
		memcpy(&word, data + i, n);
		p->result = whd_bus_write_backplane_value(driver, address + i, 4, word);
		if (p->result) goto failed;
		p->written += n;
	}

	/* Check the entire range on a mismatch so the first bad offset and
	 * the number of unequal bytes distinguish isolated from broad failures.
	 * Stop on transport errors. Never repeat a write of uncertain status.
	 */
	p->phase = "read";
	uint32_t last_word = 0;
	uint32_t last_offset = (size - 1) & ~3u;
	memcpy(&last_word, data + last_offset, size - last_offset);
	for (uint32_t i = 0; i < size; i += 4) {
		uint32_t word = 0;
		uint8_t *bytes = (uint8_t *)&word;
		p->result = whd_bus_read_backplane_value(driver, address + i, 4, bytes);
		if (p->result) goto failed;
		++p->words_read;
		if (word == last_word) ++p->last_word_matches;
		if (word == 0) ++p->zero_words;
		for (uint32_t j = 0; j < 4; ++j) {
			uint32_t offset = i + j;
			uint8_t expected = offset < size ? data[offset] : 0;
			if (bytes[j] != expected) {
				if (!p->mismatches) p->first_bad = offset;
				++p->mismatches;
			} else if (offset < size) {
				++p->verified;
			}
		}
	}
	if (p->mismatches) {
		p->phase = p->first_bad < size ? "mismatch" : "padding";
		p->result = WHD_WLAN_SDIO_ERROR;
	} else {
		p->phase = "done";
	}
	return p->result;

failed:
	/* A failed WHD word access can return before restoring its window. */
	(void)whd_bus_set_backplane_window(driver, CHIPCOMMON_BASE_ADDRESS);
	return p->result;
}
