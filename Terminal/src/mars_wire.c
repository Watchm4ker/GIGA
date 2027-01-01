#include "terminal.h"
#include "auth.h"
#include <string.h>
#ifdef __ZEPHYR__
#include <zephyr/net/socket.h>
#else
#include <sys/socket.h>
#define zsock_send send
#define zsock_recv recv
#endif

static bool transfer(int fd, uint8_t *p, size_t len, bool writing)
{
	while (len) {
		int n = writing ? zsock_send(fd, p, len, 0) : zsock_recv(fd, p, len, 0);
		if (n <= 0) return false;
		p += n;
		len -= n;
	}
	return true;
}

bool mars_transact(int fd, char cmd, char *line)
{
	uint8_t hello[22], data[52 + LOG_WIDTH], tag[32], len;
	if (!transfer(fd, hello, sizeof(hello), false) || memcmp(hello, "MARSW1", 6))
		return false;
	memcpy(data, hello + 6, 16);
	/* MARSW1 uses a little-endian 32-bit operation code. */
	data[16] = cmd == 'a' ? 1 : cmd == 'g' ? 2 : 0;
	data[17] = data[18] = 0;
	data[19] = 0x50;
	if (!auth_nonce(data + 20) || !auth_nonce(data + 36) ||
	    !auth_sign(2, data, 52, tag) || !transfer(fd, data + 16, 36, true) ||
	    !transfer(fd, tag, 32, true) || !transfer(fd, &len, 1, false) ||
	    !len || len >= LOG_WIDTH || !transfer(fd, data + 52, len, false) ||
	    !transfer(fd, tag, 32, false) || !auth_verify(2, data, 52 + len, tag))
		return false;
	memcpy(line, data + 52, len);
	line[len] = 0;
	return true;
}
