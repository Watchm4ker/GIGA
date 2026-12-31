#include "session.h"
#include "auth.h"
#include <string.h>
#ifdef __ZEPHYR__
#include <zephyr/sys/printk.h>
#define format snprintk
#else
#include <stdio.h>
#define format snprintf
#endif

const char *const names[] = {"Feather2", "PicoW", "GIGA"};
const char *const actions[] = {"Idle", "Ping", "LED on", "LED off"};
static struct node nodes[2];
static struct record events[LOG_COUNT];
static unsigned next, count;

/* One outstanding challenge per identity. An identical retransmission gets
 * the cached response, never a second application of the report. */
struct session {
	uint64_t until, deadline, last_sample;
	uint8_t client[16], challenge[16], request_tag[32], reply[MAX_REPLY];
	uint8_t command_id[8];
	bool consumed, issued;
	size_t reply_len;
};
static struct session sessions[2];

void add_event(uint64_t now, unsigned source, const char *text)
{
	struct record *r = &events[next];
	r->seconds = (uint32_t)(now / 1000);
	r->source = source;
	format(r->text, sizeof(r->text), "%s", text);
	next = (next + 1) % LOG_COUNT;
	if (count < LOG_COUNT) count++;
}

void session_view(struct dashboard *view)
{
	memcpy(view->nodes, nodes, sizeof(nodes));
	view->count = count < VISIBLE ? count : VISIBLE;
	for (unsigned i = 0; i < view->count; i++)
		view->recent[i] = events[(next + LOG_COUNT - 1 - i) % LOG_COUNT];
}

size_t export_log(char *buf, size_t capacity)
{
	size_t pos = 0;
	for (unsigned i = 0; i < count; i++) {
		const struct record *r = &events[(next + LOG_COUNT - count + i) % LOG_COUNT];
		int n = format(buf + pos, capacity - pos, "%us\t%s\t%s\r\n",
			       (unsigned)r->seconds, names[r->source], r->text);
		if (n < 0 || (size_t)n >= capacity - pos) return 0;
		pos += n;
	}
	return pos;
}

void session_tick(uint64_t now)
{
	for (unsigned i = 0; i < 2; i++) {
		struct node *n = &nodes[i];
		if (n->online && now - n->seen >= 10000) {
			n->online = false;
			add_event(now, i, "Offline");
		}
		if (n->pending && (!n->online || now >= sessions[i].deadline)) {
			n->pending = NONE;
			add_event(now, i, "Command unconfirmed");
		}
	}
}

bool queue_command(uint64_t now, unsigned slot, enum command cmd)
{
	if (slot >= 2 || cmd < PING || cmd > LED_OFF) return false;
	session_tick(now);
	struct node *n = &nodes[slot];
	if (!n->online || n->pending) return false;
	n->pending = cmd;
	sessions[slot].deadline = now + 15000;
	sessions[slot].issued = false;
	char line[40];
	format(line, sizeof(line), "Queued %s", actions[cmd]);
	add_event(now, slot, line);
	return true;
}

static uint32_t be32(const uint8_t *b)
{
	return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
}

static void report(uint64_t now, unsigned i, const uint8_t *body, size_t text_len)
{
	struct session *s = &sessions[i];
	struct node *n = &nodes[i];
	char line[LOG_WIDTH];
	session_tick(now);
	bool fresh = !n->online;
	if (fresh) add_event(now, i, "Online");
	n->online = true;
	n->seen = now;
	n->reports++;
	n->uptime = be32(body);
	n->free_bytes = be32(body + 4);
	n->led = body[8];
	bool ack = n->pending && s->issued && !memcmp(body + 9, s->command_id, 8) &&
		   (n->pending == PING || n->led == (n->pending == LED_ON));
	if (ack) {
		format(line, sizeof(line), "Confirmed %s", actions[n->pending]);
		add_event(now, i, line);
		n->pending = NONE;
	}
	if (text_len) {
		memcpy(line, body + 17, text_len);
		line[text_len] = 0;
		add_event(now, i, line);
	}
	if (fresh || ack || now - s->last_sample >= 30000) {
		format(line, sizeof(line), "Free %uB  LED %s  Up %us", (unsigned)n->free_bytes,
		       n->led ? "on" : "off", (unsigned)n->uptime);
		add_event(now, i, line);
		s->last_sample = now;
	}
}

/* Fixed CoAP profile. CON POST /term, four-byte token, octet-stream body.
 * HMAC covers the complete encoded datagram except its final 32-byte tag.
 * Keep field offsets in sync with nodes/giga_link.py and PROTOCOL.md. */
enum { HEADER = 16, ACK = 11, PREFIX = 19, PROOF = 35, TAG = 32, REPORT = 17 };
enum { HELLO = 1, CHALLENGE, REPORT_DATA, CONTROL };
_Static_assert(ACK + PROOF + 9 + TAG == MAX_REPLY, "control reply size");

size_t exchange(uint64_t now, const uint8_t *in, size_t len, uint8_t out[MAX_REPLY])
{
	static const uint8_t path[] = {0xb4,'t','e','r','m',0x11,42,0xff};
	if (len < HEADER + PREFIX + TAG || in[0] != 0x44 || in[1] != 2 ||
	    memcmp(in + 8, path, sizeof(path))) return 0;
	const uint8_t *p = in + HEADER, *tag = in + len - TAG;
	size_t bytes = len - HEADER - TAG;
	bool hello = p[1] == HELLO;
	if (p[0] != 1 || p[2] < 1 || p[2] > 2) return 0;
	if (hello ? bytes != PREFIX :
	    (p[1] != REPORT_DATA || bytes < PROOF + REPORT || bytes > PROOF + REPORT + 48))
		return 0;
	unsigned i = p[2] - 1;
	struct session *s = &sessions[i];
	if (!auth_verify(i, in, len - TAG, tag)) return 0;
	if (now < s->until && s->reply_len && !memcmp(s->request_tag, tag, TAG)) {
		memcpy(out, s->reply, s->reply_len);
		return s->reply_len;
	}
	if (hello) {
		uint8_t nonce[16];
		if (!auth_nonce(nonce)) return 0;
		memcpy(s->client, p + 3, 16);
		memcpy(s->challenge, nonce, 16);
		s->until = now + 8000;
		s->consumed = false;
	} else {
		if (s->consumed || now >= s->until || memcmp(s->client, p + 3, 16) ||
		    memcmp(s->challenge, p + PREFIX, 16) || p[PROOF + 8] > 1) return 0;
		for (size_t k = PROOF + REPORT; k < bytes; k++)
			if (p[k] < 32 || p[k] > 126) return 0;
		s->consumed = true;
		report(now, i, p + PROOF, bytes - PROOF - REPORT);
	}
	s->reply_len = 0;
	out[0] = 0x64; /* ACK, 4 byte token */
	out[1] = 68;   /* 2.04 Changed */
	memcpy(out + 2, in + 2, 6);
	out[8] = 0xc1;
	out[9] = 42;
	out[10] = 0xff;
	memcpy(out + ACK, p, PREFIX);
	out[ACK + 1] = hello ? CHALLENGE : CONTROL;
	memcpy(out + ACK + PREFIX, s->challenge, 16);
	size_t end = ACK + PROOF;
	if (!hello) {
		enum command cmd = nodes[i].pending;
		if (cmd && !s->issued) {
			memcpy(s->command_id, s->challenge, 8);
			s->command_id[0] |= 0x80; /* zero is the initial, unacknowledged ID */
			s->issued = true;
		}
		out[end++] = cmd;
		if (cmd) memcpy(out + end, s->command_id, 8);
		else memset(out + end, 0, 8);
		end += 8;
	}
	if (!auth_sign(i, out, end, out + end)) return 0;
	s->reply_len = end + TAG;
	memcpy(s->request_tag, tag, TAG);
	memcpy(s->reply, out, s->reply_len);
	return s->reply_len;
}
