/* Linux test shim. The M7 uses the PSA implementation in src/auth.c. */
#include "auth.h"
#include "term_keys.h"
#include "terminal.h"
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>

bool auth_sign(unsigned slot, const uint8_t *data, size_t len, uint8_t *tag)
{
	unsigned n = 0;
	return HMAC(EVP_sha256(), node_keys[slot], 32, data, len, tag, &n) && n == 32;
}

bool auth_verify(unsigned slot, const uint8_t *data, size_t len, const uint8_t *tag)
{
	uint8_t expected[32];
	return auth_sign(slot, data, len, expected) && !CRYPTO_memcmp(tag, expected, 32);
}

bool auth_nonce(uint8_t out[16]) { return RAND_bytes(out, 16) == 1; }

unsigned field(unsigned slot, unsigned index)
{
	struct dashboard v = {0};
	session_view(&v);
	const struct node *n = &v.nodes[slot];
	unsigned values[] = {n->online, n->led, n->reports, n->pending, n->uptime, n->free_bytes};
	return values[index];
}

bool layout_check(void)
{
	static uint16_t storage[480*800 + 2];
	storage[0] = storage[480*800+1] = 123;
	struct dashboard view = {.live = true, .mounted = true, .address = "giga-terminal.local",
				 .storage = "mounted"};
	session_view(&view);
	dashboard_render(storage + 1, &view);
#ifdef GIGA_MARS
	if (!storage[1 + 360*480 + 20] || dashboard_key(60, 540) != 'a' ||
	    dashboard_key(210, 540) != 'g' || dashboard_key(400, 560) != 'm') return false;
#else
	for (int i = PREVIEW_Y; i < PREVIEW_Y + 240; i++)
		for (int j = PREVIEW_X; j < PREVIEW_X + 320; j++)
			if (storage[1 + i*480 + j] != 0) return false;
#endif
	return storage[0] == 123 && storage[480*800+1] == 123;
}
