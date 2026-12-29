#pragma once

/* Include after WHD's bus interface and chip register definitions. The host
 * test supplies the same operations against simulated backplane memory.
 */
struct nvram_progress {
	const char *phase;
	uint32_t requested, written, verified;
	whd_result_t result;
};

/* V3 timed out on a 512-byte function 1 write after the firmware. For the
 * small board configuration only, WHD's one-byte register operations select
 * CMD52. Use the window and offset WHD would use for a bulk transfer. WHD
 * still owns the aligned placement, size token and release of the radio CPU.
 */
static whd_result_t radio_write_nvram(whd_driver_t driver, uint32_t address,
				      const uint8_t *data, uint32_t size, struct nvram_progress *p)
{
	uint32_t offset = address & BACKPLANE_ADDRESS_MASK;

	p->requested += size;
	/* The pinned 1DX configuration fits entirely in the final window. */
	if (!size || size > BACKPLANE_WINDOW_SIZE - offset) {
		p->phase = "range";
		p->result = WHD_BADARG;
		return p->result;
	}

	p->phase = "window";
	whd_result_t rc = whd_bus_set_backplane_window(driver, address);
	if (rc) goto restore;

	p->phase = "write";
	for (uint32_t i = 0; i < size; ++i) {
		rc = whd_bus_write_register_value(driver, BACKPLANE_FUNCTION, offset + i, 1, data[i]);
		if (rc) goto restore;
		++p->written;
	}

	/* A separate pass catches an address that did not advance on writes. */
	p->phase = "read";
	for (uint32_t i = 0; i < size; ++i) {
		uint8_t value;
		rc = whd_bus_read_register_value(driver, BACKPLANE_FUNCTION, offset + i, 1, &value);
		if (rc) goto restore;
		if (value != data[i]) {
			p->phase = "mismatch";
			rc = WHD_WLAN_SDIO_ERROR;
			goto restore;
		}
		++p->verified;
	}

restore:
	/* Restore WHD's default window even on failure. Keep the first error. */
	p->result = whd_bus_set_backplane_window(driver, CHIPCOMMON_BASE_ADDRESS);
	if (rc) {
		p->result = rc;
	} else {
		p->phase = p->result ? "restore" : "done";
	}
	return p->result;
}
