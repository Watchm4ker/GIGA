#include "auth.h"
#include "term_keys.h"
#include <psa/crypto.h>
#include <zephyr/random/random.h>

#define ALG PSA_ALG_HMAC(PSA_ALG_SHA_256)
static mbedtls_svc_key_id_t key[2];

bool auth_init(void)
{
	if (psa_crypto_init() != PSA_SUCCESS) return false;
	psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
	psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
	psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_VERIFY_MESSAGE);
	psa_set_key_algorithm(&attr, ALG);
	for (unsigned i = 0; i < 2; i++) {
		if (psa_import_key(&attr, node_keys[i], sizeof(node_keys[i]), &key[i]) != PSA_SUCCESS)
			return false;
	}
	return true;
}

bool auth_sign(unsigned slot, const uint8_t *data, size_t len, uint8_t *tag)
{
	size_t n;
	return psa_mac_compute(key[slot], ALG, data, len, tag, 32, &n) == PSA_SUCCESS && n == 32;
}

bool auth_verify(unsigned slot, const uint8_t *data, size_t len, const uint8_t *tag)
{
	return psa_mac_verify(key[slot], ALG, data, len, tag, 32) == PSA_SUCCESS;
}

bool auth_nonce(uint8_t out[16])
{
	return sys_csrand_get(out, 16) == 0;
}
