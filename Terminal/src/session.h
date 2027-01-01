#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define LOG_COUNT 64
#define LOG_WIDTH 96
#define MAX_REPLY 87
#define VISIBLE 6
#define CENTRAL 2

enum command { NONE, PING, LED_ON, LED_OFF };
struct node {
	bool online, led;
	uint32_t uptime, free_bytes, reports;
	uint64_t seen;
	enum command pending;
};
struct record {
	uint32_t seconds;
	unsigned source;
	char text[LOG_WIDTH];
};
struct dashboard {
#ifdef GIGA_MARS
	char mars[LOG_WIDTH];
#endif
	struct node nodes[2];
	struct record recent[VISIBLE]; /* newest first */
	unsigned selected, count;
	char address[24], storage[16];
	bool mounted, busy, live;
	uint32_t saved;
};

extern const char *const names[3];
extern const char *const actions[4];

/* The application serializes access to this module. Time is GIGA uptime in ms. */
void add_event(uint64_t now, unsigned source, const char *text);
void session_tick(uint64_t now);
bool queue_command(uint64_t now, unsigned slot, enum command cmd);
size_t exchange(uint64_t now, const uint8_t *in, size_t len, uint8_t out[MAX_REPLY]);
void session_view(struct dashboard *view);
size_t export_log(char *buf, size_t capacity);
