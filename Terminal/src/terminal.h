#pragma once
#include "session.h"
#define PREVIEW_X 16
#define PREVIEW_Y 350

#ifdef GIGA_MARS
bool mars_transact(int fd, char cmd, char *line);
void mars_start(void);
void mars_command(char key);
void mars_report(char cmd, const char *line);
#endif
void terminal_start(void);
void terminal_press(int x, int y);
void terminal_key(uint8_t key);
void terminal_update(uint16_t *framebuffer, bool live);
size_t terminal_post(const uint8_t *request, size_t len, uint8_t reply[MAX_REPLY]);
size_t terminal_log(char *out, size_t capacity);
void terminal_notice(const char *line);
const char *terminal_address(void);
bool storage_busy(void);

void dashboard_render(uint16_t *screen, const struct dashboard *view);
char dashboard_key(int x, int y);
