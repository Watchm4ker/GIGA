#pragma once
#include <zephyr/drivers/sdhc.h>

/* Included only for subsys/sd. The adapter itself calls the original
 * inline function in the application translation unit.
 */
int giga_sdhc_request(const struct device *host, struct sdhc_command *cmd,
		      struct sdhc_data *data);
#define sdhc_request giga_sdhc_request
