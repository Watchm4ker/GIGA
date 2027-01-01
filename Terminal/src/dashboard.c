/* Portrait RGB565 framebuffer. The MCP profile owns the preview area. */
#include "terminal.h"
#include <string.h>
#ifdef __ZEPHYR__
#include <zephyr/sys/printk.h>
#define fmt snprintk
#else
#include <stdio.h>
#define fmt snprintf
#endif

#define RGB(r,g,b) (((r)>>3)<<11 | ((g)>>2)<<5 | ((b)>>3))
enum {
	BG = RGB(10,19,32), CARD = RGB(24,39,57), ACTIVE = RGB(22,54,64),
	WHITE = RGB(235,245,255), MUTED = RGB(155,178,201), TEAL = RGB(67,224,190),
	BLUE = RGB(135,192,255), GOLD = RGB(255,189,92), DIM = RGB(74,96,118)
};

static uint16_t *fb;

/* Five columns, low bit on top. Remote text is uppercased for the panel.
 * The USB log and serial report retain the original spelling. */
static const uint8_t glyph[][5] = {
	{126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},
	{127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},
	{65,65,127,65,65},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},
	{127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},
	{62,65,81,33,94},{127,9,25,41,70},{38,73,73,73,50},{1,1,127,1,1},
	{63,64,64,64,63},{31,32,64,32,31},{127,32,24,32,127},{99,20,8,20,99},
	{3,4,120,4,3},{97,81,73,69,67},
	{62,81,73,69,62},{0,66,127,64,0},{98,81,73,73,70},{34,65,73,73,54},
	{24,20,18,127,16},{39,69,69,69,57},{62,73,73,73,50},{1,113,9,5,3},
	{54,73,73,73,54},{38,73,73,73,62},
	{0,0,0,0,0},{0,96,96,0,0},{8,8,8,8,8},{32,16,8,4,2},{0,54,54,0,0},
	{8,8,62,8,8},{2,1,89,9,6}
};

static void box(int x, int y, int w, int h, uint16_t color)
{
	for (int row = y; row < y + h; row++)
		for (int col = x; col < x + w; col++)
			fb[row * 480 + col] = color;
}

static void label(int x, int y, int zoom, int color, const char *s)
{
	for (; *s && x + 5 * zoom <= 476; s++, x += 6 * zoom) {
		char c = *s;
		if (c >= 'a' && c <= 'z') c -= 32;
		int idx = c >= 'A' && c <= 'Z' ? c - 'A' :
			  c >= '0' && c <= '9' ? c - '0' + 26 :
			  c == ' ' ? 36 : c == '.' ? 37 : c == '-' ? 38 : c == '/' ? 39 :
			  c == ':' ? 40 : c == '+' ? 41 : 42;
		for (int col = 0; col < 5; col++)
			for (int row = 0; row < 7; row++)
				if ((glyph[idx][col] >> row) & 1)
					box(x + col * zoom, y + row * zoom, zoom, zoom, color);
	}
}

static void right(int x, int y, int color, const char *s)
{
	label(x - (int)strlen(s) * 12 + 2, y, 2, color, s);
}

struct button { int x, y, w, h; char key; const char *text; };
static const struct button buttons[] = {
	{16, 74, 448, 86, '1', NULL}, {16, 170, 448, 86, '2', NULL},
	{16, 270, 142, 64, 'p', "Ping"}, {169, 270, 142, 64, '+', "LED on"},
	{322, 270, 142, 64, '-', "LED off"},
	{348, 410, 116, 54, 'u', "Probe"}, {348, 473, 116, 54, 'l', "Save log"},
#ifdef GIGA_MARS
	{348, 536, 116, 54, 'm', "Status"},
	{28, 516, 138, 56, 'a', "Pause"}, {182, 516, 138, 56, 'g', "Resume"}
#else
	{348, 536, 116, 54, 's', "Snap"}
#endif
};

char dashboard_key(int x, int y)
{
	for (unsigned i = 0; i < sizeof(buttons)/sizeof(buttons[0]); i++) {
		const struct button *b = &buttons[i];
		if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h)
			return b->key;
	}
	return 0;
}

static void card(const struct dashboard *d, unsigned i)
{
	const struct button *b = &buttons[i];
	const struct node *n = &d->nodes[i];
	bool selected = d->selected == i;
	int y = b->y;
	box(b->x, y, b->w, b->h, selected ? ACTIVE : CARD);
	box(b->x, y, 6, b->h, selected ? TEAL : DIM);
	label(36, y + 17, 3, selected ? TEAL : WHITE, names[i]);
	const char *state = n->pending ? actions[n->pending] : n->online ? "Online" : "Offline";
	if (n->pending) label(240, y + 21, 2, GOLD, "Wait");
	right(444, y + 21, n->pending ? GOLD : n->online ? TEAL : MUTED, state);
	if (!n->online) {
		label(36, y + 55, 2, MUTED, n->reports ? "Last report over 10s ago" : "Waiting for first report");
		return;
	}
	char text[48];
	bool days = n->uptime >= 1000000;
	fmt(text, sizeof(text), "Up %u%s Free %uK LED %s",
	    (unsigned)(days ? n->uptime / 86400 : n->uptime), days ? "d" : "s",
	    (unsigned)(n->free_bytes / 1024), n->led ? "on" : "off");
	label(36, y + 55, 2, WHITE, text);
}

void dashboard_render(uint16_t *screen, const struct dashboard *d)
{
	static struct dashboard old;
	if (fb == screen && !memcmp(&old, d, sizeof(old))) return;
	if (fb != screen) {
		fb = screen;
		box(0, 0, 480, PREVIEW_Y, BG);
		box(0, PREVIEW_Y, PREVIEW_X, 240, BG);
		box(336, PREVIEW_Y, 144, 240, BG);
		box(0, 590, 480, 210, BG);
	}
	old = *d;
	box(0, 0, 480, 66, BG);
	for (int i = 0; i < 3; i++) box(16 + i * 9, 34 - 7*i, 6, 12 + 7*i, TEAL);
	label(56, 24, 3, WHITE, "Terminal");
	right(464, 28, d->address[0] == 'N' ? GOLD : TEAL, d->address);
	card(d, 0);
	card(d, 1);
	const struct node *n = &d->nodes[d->selected];
	box(348, 350, 120, 58, BG);
	label(349, 356, 2, MUTED, "USB-A");
	label(349, 381, 2, d->mounted ? TEAL : GOLD, d->busy ? "Busy" : d->storage);
	for (unsigned i = 2; i < sizeof(buttons)/sizeof(buttons[0]); i++) {
		const struct button *b = &buttons[i];
		bool node = i < 5;
		bool ready = node ? n->online && !n->pending :
			     !d->busy && (i == 5 || (d->mounted && (i == 6 || d->live)));
#ifdef GIGA_MARS
		if (i >= 7) ready = true;
#endif
		int z = node ? 3 : 2;
		box(b->x, b->y, b->w, b->h, ready ? (node ? TEAL : BLUE) : CARD);
		label(b->x + (b->w - (int)strlen(b->text) * 6*z + z)/2,
		      b->y + (b->h - 7*z)/2, z, ready ? BG : MUTED, b->text);
	}
#ifdef GIGA_MARS
	box(16, 350, 320, 158, CARD);
	label(28, 366, 3, TEAL, "MARS");
	const char *field = d->mars;
	for (int row = 0; row < 4 && *field; row++) {
		char part[25] = {0};
		size_t n = strlen(field);
		if (n > 24) {
			n = 24;
			while (n && field[n] != ' ') n--;
			if (!n) n = 24;
		}
		memcpy(part, field, n);
		label(28, 405 + row * 24, 2, WHITE, part);
		field += n;
		while (*field == ' ') field++;
	}
#else
	if (!d->live) {
		box(PREVIEW_X, PREVIEW_Y, 320, 240, CARD);
		label(100, 463, 2, GOLD, "Camera idle");
	}
#endif
	box(0, 600, 480, 200, BG);
	label(16, 612, 2, TEAL, "Event log");
	char text[32];
	fmt(text, sizeof(text), "Saved %u", (unsigned)d->saved);
	right(464, 612, MUTED, text);
	box(16, 636, 448, 2, CARD);
	for (unsigned i = 0; i < d->count; i++) {
		const struct record *r = &d->recent[i];
		int y = 648 + 25*i;
		fmt(text, sizeof(text), "%05u", (unsigned)(r->seconds % 100000));
		label(16, y, 2, MUTED, text);
		label(92, y, 2, r->source == CENTRAL ? GOLD : BLUE, names[r->source]);
		if (strlen(r->text) > 22) {
			memcpy(text, r->text, 20);
			strcpy(text + 20, "..");
			label(204, y, 2, i ? MUTED : WHITE, text);
		} else label(204, y, 2, i ? MUTED : WHITE, r->text);
	}
}
