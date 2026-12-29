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
#include <drivers/wifi/infineon/airoc_whd_hal_common.h>
#include <subsys/sd/sd_init.h>

#define RADIO_NODE DT_NODELABEL(wifi)
#define BUS_NODE DT_PARENT(RADIO_NODE)
#define SETTLE_US 10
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
} boot = {.stage = "pre-init", .function = -1};
static atomic_t cmd5, cmd52, cmd53, errors, last_error, last_bad_cmd;

int giga_sdhc_request(const struct device *host, struct sdhc_command *cmd, struct sdhc_data *data)
{
	int rc = sdhc_request(host, cmd, data);
	if (host != bus) return rc;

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
	boot.whd = __real_whd_wifi_on(driver, iface);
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

void radio_report(void)
{
	struct net_if *iface = net_if_lookup_by_dev(radio);
	printk("GIGA radio v2 SDMMC1=%d AIROC=%d iface=%d wifi=%d\n",
	       init_result(bus), init_result(radio), iface ? net_if_get_by_iface(iface) : 0,
	       radio_iface() != NULL);
	printk("Startup stage=%s function=%d rc=%d WHD=0x%08x\n",
	       boot.stage, boot.function, boot.result, boot.whd);
	printk("SDIO target=%u Hz gap=%u us CMD5=%d CMD52=%d CMD53=%d errors=%d last=CMD%d/%d\n",
	       boot.clock, SETTLE_US, (int)atomic_get(&cmd5), (int)atomic_get(&cmd52),
	       (int)atomic_get(&cmd53), (int)atomic_get(&errors),
	       (int)atomic_get(&last_bad_cmd), (int)atomic_get(&last_error));
}
