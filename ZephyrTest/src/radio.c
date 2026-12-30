/* Record radio bring-up before the USB serial port is available.
 * No command arguments, data buffers, addresses or credentials are logged.
 */
#include "test.h"
#include <zephyr/drivers/sdhc.h>
#include <zephyr/net/net_if.h>
#include <zephyr/sd/sd.h>
#include <zephyr/sd/sdio.h>
#include <zephyr/sys/printk.h>
#include <whd_wifi_api.h>
#include <whd_resource_if.h>
#include <whd_chip_constants.h>
#include <bus_protocols/whd_bus_protocol_interface.h>
#include <bus_protocols/whd_chip_reg.h>
#include <drivers/wifi/infineon/airoc_whd_hal_common.h>
#include <subsys/sd/sd_init.h>
#include "radio_nvram.h"

#define RADIO_NODE DT_NODELABEL(wifi)
#define BUS_NODE DT_PARENT(RADIO_NODE)
#define SETTLE_US 10
#define FW_CHUNK 512u
#define FW_BULK_SIZE (FW_IMAGE_SIZE / FW_CHUNK * FW_CHUNK)
/* WHD's resources.h embeds the binary. Refer to its existing symbol only. */
extern const unsigned char wifi_firmware_image_data[];
BUILD_ASSERT(!IS_ENABLED(CONFIG_SDHC_STM32_DMA_MODE), "Radio FIFO checks require polling");
static const struct device *const radio = DEVICE_DT_GET(RADIO_NODE);
static const struct device *const bus = DEVICE_DT_GET(BUS_NODE);

/* All initialization hooks run before main(). The command counters remain
 * active as the WHD thread moves packets after startup.
 */
static struct {
	const char *stage;
	int function;
	int result;
	uint32_t whd;
	uint32_t clock;
	uint32_t chip_id, width;
} boot = {.stage = "pre-init", .function = -1};
static atomic_t cmd5, cmd52, cmd53, errors, last_error, last_bad_cmd;
static atomic_t fault_info, fault_ms, first_r5;
static atomic_t fifo_fault;

/* SDMMC1 requests are serialized by the SD stack. Count actual 32-bit reads
 * from the controller, including the final word of a short transfer. The
 * counter wraps naturally. Neither the data nor the FIFO address is logged.
 */
static volatile uint32_t fifo_words;
extern __typeof__(SDMMC_ReadFIFO) __real_SDMMC_ReadFIFO;
uint32_t __wrap_SDMMC_ReadFIFO(const SDMMC_TypeDef *instance)
{
	uint32_t word = __real_SDMMC_ReadFIFO(instance);
	if (instance == SDMMC1) ++fifo_words;
	return word;
}

/* WHD supplies a resource block and synchronously copies it to the radio.
 * Match the actual buffer, not a command number or a hard-coded address.
 */
static struct {
	bool active;
	const uint8_t *pending;
	uint32_t size;
	whd_resource_type_t type;
	uint32_t firmware, base, checked;
	const char *bulk_phase;
	struct radio_word_progress tail, nvram;
} download;

int giga_sdhc_request(const struct device *host, struct sdhc_command *cmd, struct sdhc_data *data)
{
	if (host != bus) return sdhc_request(host, cmd, data);
	/* Zephyr 4.5.1 sends combined native/SPI types. STM32 checks R5 flags
	 * using an exact type match. Select native R5 for the GIGA SDIO host
	 * so a rejected CMD53 can fail before waiting for DMA completion.
	 */
	uint32_t type = cmd->response_type;
	bool r5 = (cmd->opcode == SDIO_RW_DIRECT || cmd->opcode == SDIO_RW_EXTENDED) &&
		  (type & SDHC_NATIVE_RESPONSE_MASK) == SD_RSP_TYPE_R5;
	if (r5) cmd->response_type = SD_RSP_TYPE_R5;
	uint32_t start = k_uptime_get_32();
	uint32_t before = fifo_words;
	int rc = sdhc_request(host, cmd, data);
	cmd->response_type = type;
	if (r5) {
		uint32_t flags = cmd->response[0] & SDMMC_SDIO_R5_ERRORBITS;
		if (flags) {
			atomic_cas(&first_r5, 0, (cmd->opcode << 16) | flags);
			if (!rc) rc = -EIO;
		}
	}
	if (!rc && cmd->opcode == SDIO_RW_EXTENDED && data &&
	    !(cmd->arg & BIT(SDIO_CMD_ARG_RW_SHIFT))) {
		uint32_t expected = DIV_ROUND_UP(data->blocks * data->block_size, 4u);
		uint32_t received = fifo_words - before;
		if (received != expected) {
			atomic_cas(&fifo_fault, 0, (expected << 16) | (received & 0xffffu));
			rc = -EIO;
		}
	}

	/* GIGA's radio runs from its internal sleep clock. Leave the same
	 * gap between SDIO commands as the Arduino GIGA Zephyr variant.
	 */
	k_busy_wait(SETTLE_US);
	switch (cmd->opcode) {
	case SDIO_SEND_OP_COND: atomic_inc(&cmd5); break;
	case SDIO_RW_DIRECT: atomic_inc(&cmd52); break;
	case SDIO_RW_EXTENDED: atomic_inc(&cmd53); break;
	default: break;
	}
	/* The radio is allowed to time out on the legacy CMD8 probe. */
	if (rc && !(cmd->opcode == SD_SEND_IF_COND && rc == -ETIMEDOUT)) {
		if (cmd->opcode == SDIO_RW_EXTENDED && data) {
			/* Keep direction, function, transfer mode and size only. */
			uint32_t bytes = data->blocks * data->block_size;
			atomic_set(&fault_info, (cmd->arg & 0xf8000000u) | (bytes & 0x07ffffffu));
			atomic_set(&fault_ms, k_uptime_get_32() - start);
		}
		atomic_set(&last_bad_cmd, cmd->opcode);
		atomic_set(&last_error, rc);
		atomic_inc(&errors);
	}
	return rc;
}

/* Use the actual declarations from the pinned Zephyr and WHD headers. */
extern __typeof__(airoc_wifi_power_on) __real_airoc_wifi_power_on;
extern __typeof__(sd_init) __real_sd_init;
extern __typeof__(sdio_card_init) __real_sdio_card_init;
extern __typeof__(sdio_init_func) __real_sdio_init_func;
extern __typeof__(sdio_set_block_size) __real_sdio_set_block_size;
extern __typeof__(whd_init) __real_whd_init;
extern __typeof__(whd_bus_sdio_attach) __real_whd_bus_sdio_attach;
extern __typeof__(whd_wifi_on) __real_whd_wifi_on;
extern __typeof__(whd_get_resource_block) __real_whd_get_resource_block;
extern __typeof__(whd_bus_transfer_backplane_bytes) __real_whd_bus_transfer_backplane_bytes;

uint32_t __wrap_whd_get_resource_block(whd_driver_t driver, whd_resource_type_t type,
				       uint32_t index, const uint8_t **data, uint32_t *size)
{
	uint32_t rc = __real_whd_get_resource_block(driver, type, index, data, size);
	if (download.active) {
		download.pending = NULL;
		if (!rc && (type == WHD_RESOURCE_WLAN_FIRMWARE || type == WHD_RESOURCE_WLAN_NVRAM)) {
			if (type == WHD_RESOURCE_WLAN_FIRMWARE && index == 0) {
				boot.chip_id = whd_chip_get_chip_id(driver);
			}
			download.pending = *data;
			download.size = *size;
			download.type = type;
		}
	}
	return rc;
}

/* After the word test passes, check all the preceding blocks in a separate
 * pass, while WHD still holds the radio CPU in reset. This also catches a
 * backplane window that wrapped and overwrote an earlier block.
 */
static whd_result_t verify_firmware_blocks(whd_driver_t driver)
{
	static uint8_t block[FW_CHUNK] __aligned(4);
	download.bulk_phase = "read";
	for (uint32_t i = 0; i < FW_BULK_SIZE; i += FW_CHUNK) {
		whd_result_t rc = __real_whd_bus_transfer_backplane_bytes(
			driver, BUS_READ, download.base + i, FW_CHUNK, block);
		if (rc) return rc;
		const uint8_t *expected = wifi_firmware_image_data + i;
		if (memcmp(block, expected, FW_CHUNK)) {
			download.bulk_phase = "mismatch";
			for (uint32_t j = 0; j < FW_CHUNK && block[j] == expected[j]; ++j) {
				++download.checked;
			}
			return WHD_WLAN_SDIO_ERROR;
		}
		download.checked += FW_CHUNK;
	}
	download.bulk_phase = "done";
	return WHD_SUCCESS;
}

whd_result_t __wrap_whd_bus_transfer_backplane_bytes(whd_driver_t driver,
		whd_bus_transfer_direction_t direction, uint32_t address, uint32_t size, uint8_t *data)
{
	if (!download.active || direction != BUS_WRITE || !download.pending ||
	    data != download.pending || !size || size > download.size) {
		return __real_whd_bus_transfer_backplane_bytes(driver, direction, address, size, data);
	}
	download.pending = NULL;
	if (download.type == WHD_RESOURCE_WLAN_NVRAM) {
		return radio_write_words(driver, address, data, size, &download.nvram);
	}

	/* WHD supplies 1024-byte firmware blocks and a final short block.
	 * Keep all complete 512-byte writes. The final 45 bytes of 4343WA1
	 * exercise the same verified word path as NVRAM, avoiding a lone CMD52.
	 */
	if (!download.firmware) download.base = address;
	while (size >= FW_CHUNK) {
		whd_result_t rc = __real_whd_bus_transfer_backplane_bytes(driver, direction,
									 address, FW_CHUNK, data);
		if (rc) return rc;
		download.firmware += FW_CHUNK;
		address += FW_CHUNK;
		data += FW_CHUNK;
		size -= FW_CHUNK;
	}
	if (size) {
		whd_result_t rc = radio_write_words(driver, address, data, size, &download.tail);
		download.firmware += download.tail.written;
		if (rc) return rc;
	}
	if (download.firmware == FW_IMAGE_SIZE) return verify_firmware_blocks(driver);
	return WHD_SUCCESS;
}

int __wrap_airoc_wifi_power_on(const struct device *dev)
{
	boot.stage = "power";
	boot.result = __real_airoc_wifi_power_on(dev);
	return boot.result;
}

int __wrap_sdio_card_init(struct sd_card *card)
{
	int rc = __real_sdio_card_init(card);
	if (card->sdhc == bus) {
		boot.stage = "sdio-card";
		boot.result = rc;
	}
	return rc;
}

int __wrap_sd_init(const struct device *host, struct sd_card *card)
{
	if (host != bus) return __real_sd_init(host, card);
	boot.stage = "sd-init";
	int rc = __real_sd_init(host, card);
	/* sd_init reduces SDIO identification errors to -ENOTSUP. Preserve
	 * the inner result for the report, without changing the driver's rc.
	 */
	if (!boot.result) boot.result = rc;
	boot.clock = card->bus_io.clock;
	boot.width = card->bus_io.bus_width;
	return rc;
}

int __wrap_sdio_init_func(struct sd_card *card, struct sdio_func *func, enum sdio_func_num num)
{
	int rc = __real_sdio_init_func(card, func, num);
	if (card->sdhc == bus) {
		boot.stage = "sdio-function";
		boot.function = num;
		boot.result = rc;
	}
	return rc;
}

int __wrap_sdio_set_block_size(struct sdio_func *func, uint16_t size)
{
	int rc = __real_sdio_set_block_size(func, size);
	if (func->card->sdhc == bus) {
		boot.stage = "block-size";
		boot.function = func->num;
		boot.result = rc;
	}
	return rc;
}

whd_result_t __wrap_whd_init(whd_driver_t *driver, whd_init_config_t *config,
			     whd_resource_source_t *resources, whd_buffer_funcs_t *buffers,
			     whd_netif_funcs_t *network)
{
	boot.stage = "whd-init";
	boot.function = -1;
	boot.whd = __real_whd_init(driver, config, resources, buffers, network);
	return boot.whd;
}

whd_result_t __wrap_whd_bus_sdio_attach(whd_driver_t driver, whd_sdio_config_t *config,
					whd_sdio_t *sdio)
{
	boot.stage = "whd-attach";
	boot.whd = __real_whd_bus_sdio_attach(driver, config, sdio);
	return boot.whd;
}

whd_result_t __wrap_whd_wifi_on(whd_driver_t driver, whd_interface_t *iface)
{
	boot.stage = "whd-on";
	download.active = true;
	boot.whd = __real_whd_wifi_on(driver, iface);
	download.active = false;
	download.pending = NULL;
	return boot.whd;
}

static int init_result(const struct device *dev)
{
	if (device_is_ready(dev)) return 0;
	return dev->state->init_res ? -(int)dev->state->init_res : -EINPROGRESS;
}

struct net_if *radio_iface(void)
{
	if (!device_is_ready(radio)) return NULL;
	struct net_if *iface = net_if_lookup_by_dev(radio);
	return iface && net_if_is_wifi(iface) ? iface : NULL;
}

static void report_words(const char *name, const struct radio_word_progress *p)
{
	printk("%s CMD53/4 phase=%s verified=%u/%u rc=0x%08x\n", name,
	       p->phase ? p->phase : "not-started", p->verified, p->requested, p->result);
	if (p->mismatches) {
		printk("%s first-bad=%u mismatches=%u (includes padding)\n",
		       name, p->first_bad, p->mismatches);
		printk("%s words-read=%u match-last-write=%u zero=%u\n",
		       name, p->words_read, p->last_word_matches, p->zero_words);
	}
}

void radio_report(void)
{
	struct net_if *iface = net_if_lookup_by_dev(radio);
	printk("GIGA radio v6 SDMMC1=%d AIROC=%d iface=%d wifi=%d\n",
	       init_result(bus), init_result(radio), iface ? net_if_get_by_iface(iface) : 0,
	       radio_iface() != NULL);
	printk("Startup stage=%s function=%d rc=%d WHD=0x%08x\n",
	       boot.stage, boot.function, boot.result, boot.whd);
	printk("SDMMC1 polling width=%u chip-id=%u fifo-words=%u\n",
	       boot.width, boot.chip_id, fifo_words);
	uint32_t fault = atomic_get(&fifo_fault);
	if (fault) printk("FIFO word count expected=%u got=%u\n", fault >> 16, fault & 0xffffu);
	printk("WHD confirmed bytes firmware=%u nvram=%u firmware-max-chunk=512\n",
	       download.firmware, download.nvram.written);
	report_words("FW tail", &download.tail);
	printk("FW blocks phase=%s verified=%u/%u\n",
	       download.bulk_phase ? download.bulk_phase : "not-started",
	       download.checked, (unsigned)FW_BULK_SIZE);
	report_words("NVRAM", &download.nvram);
	printk("SDIO target=%u Hz gap=%u us CMD5=%d CMD52=%d CMD53=%d errors=%d last=CMD%d/%d\n",
	       boot.clock, SETTLE_US, (int)atomic_get(&cmd5), (int)atomic_get(&cmd52),
	       (int)atomic_get(&cmd53), (int)atomic_get(&errors),
	       (int)atomic_get(&last_bad_cmd), (int)atomic_get(&last_error));
	uint32_t r5 = atomic_get(&first_r5);
	if (r5) printk("First R5 error CMD%u flags=0x%04x\n", r5 >> 16, r5 & 0xffffu);
	uint32_t info = atomic_get(&fault_info);
	if (info) {
		printk("CMD53 failure %s function=%u %s bytes=%u elapsed=%u ms\n",
		       info & BIT(SDIO_CMD_ARG_RW_SHIFT) ? "write" : "read",
		       (info >> SDIO_CMD_ARG_FUNC_NUM_SHIFT) & 7u,
		       info & BIT(SDIO_EXTEND_CMD_ARG_BLK_SHIFT) ? "block" : "byte",
		       info & 0x07ffffffu, (unsigned)atomic_get(&fault_ms));
	}
}
