// Text rendering for the subtitle box. See text.h.
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "text.h"
#include "font.h"
#include "logo.h"                // the logo for the start message (tools/logo.py)

// Coverage 0-15 in bits 0-3. EDGE (bit 7) = text or outline: fast blanking on.
#define EDGE 0x80
static uint8_t canvas[CANVAS_H][CANVAS_W];
static uint8_t corner[CORNER_H][CORNER_W];

// Three families (Modern, Teletext, VCR) in two sizes; the index is family + FONT_FAMILIES * size
int font_count(void) { return FONT_FAMILIES; }
const char *font_name(int family) { return fonts[family].name; }
int font_index(int family, bool small) {
    if (family < 0 || family >= FONT_FAMILIES) family = 0;
    return family + (small ? FONT_FAMILIES : 0);
}

// Reads the next character from a UTF-8 string
static uint32_t next_char(const char **s) {
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = *p++;
    if (c >= 0xE0 && p[0] && p[1]) { c = ((c & 0x0F) << 12) | ((p[0] & 0x3F) << 6) | (p[1] & 0x3F); p += 2; }
    else if (c >= 0xC0 && p[0])    { c = ((c & 0x1F) << 6) | (p[0] & 0x3F); p += 1; }
    *s = (const char *)p;
    return c;
}

// Characters missing from the fonts but with a close substitute (for SRT files)
static uint32_t substitute(uint32_t code) {
    switch (code) {
        case 0x201E: return 0x201D;   // „ -> ”
        case 0x201A: return 0x2019;   // ‚ -> ’
        case 0x2039: return '<';
        case 0x203A: return '>';
        case 0x2022: return 0xB7;     // • -> ·
        case 0x2010: case 0x2011: return '-';
        case 0x00A0: return ' ';
        default: return 0;
    }
}

static const glyph_t *find_glyph(const font_t *t, uint32_t code) {
    for (int i = 0; i < t->count; i++)
        if (t->glyphs[i].code == code) return &t->glyphs[i];
    uint32_t e = substitute(code);
    if (e) for (int i = 0; i < t->count; i++)
        if (t->glyphs[i].code == e) return &t->glyphs[i];
    for (int i = 0; i < t->count; i++)       // unknown character: question mark
        if (t->glyphs[i].code == '?') return &t->glyphs[i];
    return 0;
}

static bool canvas_color;       // some pixel has a color class (bits 4-6); only the logo sets it

// The subtitle rows that draw_rows has stored and text_step draws (core 1 slices of at most ~3 ms)
// Also the menu panel's rows (draw_menu and the like): the background, then each row in a slice of its own
static struct {
    bool active;                 // text_step has work left
    bool panel;                  // the menu panel (menu_panel) instead of the subtitle rows (draw_rows)
    const font_t *t;
    char row[2][128 + 4];        // up to 127 bytes, + room for text_cut's "…" (it writes 4 bytes at the last character)
    int count, next;             // rows: 0..count-1 a row, count the boxes, count+1 the outline; panel: 0 background, 1-2 rows
    int lower, spacing, width[2];
    bool black;
    int outline_y;               // the next canvas row to outline
    int ts, page, pages, cap, left, room;   // the panel
    bool logo, two;              // the panel: with the logo; two rows (row[1] is used)
} job;

static void clear(void) {
    memset(canvas, 0, sizeof canvas);
    canvas_color = false;
    job.active = false;          // another drawing replaces stored rows that were not finished
}

// The outline: all pixels within OUTLINE pixels of the text get fast blanking. One canvas row at a time,
// so that it can be split into slices; the rows can be done in any order, since EDGE does not change the coverage.
static void outline_row(int y) {
    for (int x = 0; x < CANVAS_W; x++) {
        if ((canvas[y][x] & 0x0F) < 2) continue;
        for (int dy = -OUTLINE; dy <= OUTLINE; dy++)
            for (int dx = -OUTLINE; dx <= OUTLINE; dx++) {
                if (dx * dx + dy * dy > OUTLINE * OUTLINE + 1) continue;
                int yy = y + dy, xx = x + dx;
                if (yy >= 0 && yy < CANVAS_H && xx >= 0 && xx < CANVAS_W) canvas[yy][xx] |= EDGE;
            }
    }
}

// Draws a row with the baseline on canvas row baseline. light = highest coverage (15 = full,
// lower = gray text). left < 0: centered, otherwise the row starts at canvas x left. Returns the width in pixels.
static int draw_row_at(const font_t *t, const char *utf8, int baseline, int light, int left) {
    int width4 = 0;                      // width in quarter pixels, for centring
    for (const char *s = utf8; *s; ) {
        const glyph_t *g = find_glyph(t, next_char(&s));
        if (g) width4 += g->adv4;
    }
    int pen4 = left < 0 ? (CANVAS_W * 4 - width4) / 2 : left * 4;
    for (const char *s = utf8; *s; ) {
        const glyph_t *g = find_glyph(t, next_char(&s));
        if (!g) continue;
        int x0 = (pen4 + 2) / 4 + g->x0;
        int y0 = baseline + g->y0;
        for (int y = 0; y < g->h; y++)
            for (int x = 0; x < g->b; x++) {
                int i = y * g->b + x;
                uint8_t b = t->data[g->pos + i / 2];
                uint8_t a = (i & 1) ? (b >> 4) : (b & 0x0F);
                a = (uint8_t)((a * light + 7) / 15);
                int yy = y0 + y, xx = x0 + x;
                if (a && yy >= 0 && yy < CANVAS_H && xx >= 0 && xx < CANVAS_W && a > (canvas[yy][xx] & 0x0F))
                    canvas[yy][xx] = (uint8_t)((canvas[yy][xx] & EDGE) | a);   // keep fast blanking (the menu's background)
            }
        pen4 += g->adv4;
    }
    return width4 / 4;
}
static int draw_row(const font_t *t, const char *utf8, int baseline, int light) {
    return draw_row_at(t, utf8, baseline, light, -1);
}

// The corner: the clock on a small canvas of its own, with outline or black box, and the status dot
#define DOT_X      (CORNER_W - 12)   // the dot's center in the corner (canvas x 552)
#define CLOCK_GAP  22             // px from the clock's right edge to the dot's ring (14 px from a black box)
#define CLOCK_RIGHT (DOT_X - DOT_R - DOT_RING - CLOCK_GAP)   // the clock is right-aligned here, dot or not
#define DOT_Y      25             // the center between picture rows 24 and 25 in the corner (field line 52)
#define DOT_R      6
#define DOT_RING   2
#define CORNER_DOT 0x10           // bits 4-6: the dot's color (1 yellow, 2 red, 3 green); 0 = the text's color

// The pause sign in the dot's place: two bars 4 px wide and 16 rows high (8 lines per field) with 4 px between,
// in the text's color (class 0), on a black field that reaches 2 px beyond the bars, like the dot's ring
#define PAUSE_HALF_H 8
static void draw_pause(void) {
    for (int y = DOT_Y - PAUSE_HALF_H - DOT_RING; y < DOT_Y + PAUSE_HALF_H + DOT_RING; y++)
        for (int x = DOT_X - 6 - DOT_RING; x <= DOT_X + 5 + DOT_RING; x++) {
            if (y < 0 || y >= CORNER_H || x < 0 || x >= CORNER_W) continue;
            bool bar = y >= DOT_Y - PAUSE_HALF_H && y < DOT_Y + PAUSE_HALF_H &&
                       ((x >= DOT_X - 6 && x <= DOT_X - 3) || (x >= DOT_X + 2 && x <= DOT_X + 5));
            corner[y][x] = (uint8_t)(EDGE | (bar ? 15 : 0));
        }
}

static void draw_dot(int dot) {
    if (dot == DOT_NONE) return;
    if (dot == DOT_PAUSE) { draw_pause(); return; }
    uint8_t cls = (uint8_t)(CORNER_DOT * dot);
    for (int y = DOT_Y - DOT_R - DOT_RING - 1; y <= DOT_Y + DOT_R + DOT_RING + 1; y++)
        for (int x = DOT_X - DOT_R - DOT_RING - 1; x <= DOT_X + DOT_R + DOT_RING + 1; x++) {
            if (y < 0 || y >= CORNER_H || x < 0 || x >= CORNER_W) continue;
            int dx2 = 2 * x + 1 - 2 * DOT_X - 1, dy2 = 2 * y + 1 - 2 * DOT_Y;   // twice the distance from the center
            int d4 = dx2 * dx2 + dy2 * dy2;                                       // 4 × distance²
            int ring = 2 * (DOT_R + DOT_RING) + 1;
            if (d4 > ring * ring) continue;
            int a = 0;                                                            // coverage 0-15 at the edge
            int in = 2 * DOT_R + 1, out = 2 * DOT_R - 1;
            if (d4 <= out * out) a = 15;
            else if (d4 <= in * in) a = 8;
            corner[y][x] = (uint8_t)(EDGE | (a ? cls : 0) | a);
        }
}

void draw_corner(const char *utf8, int light, bool black, int dot) {
    const font_t *t = &fonts[0];                  // Modern, like Info and the menu (the widest clock fits)
    memset(corner, 0, sizeof corner);
    int width4 = 0;
    for (const char *s = utf8; *s; ) {
        const glyph_t *g = find_glyph(t, next_char(&s));
        if (g) width4 += g->adv4;
    }
    int pen4 = CLOCK_RIGHT * 4 - width4;            // right-aligned, the same gap to the dot in every case
    int base = CORNER_H - t->under - OUTLINE - 4;
    for (const char *s = utf8; *s; ) {
        const glyph_t *g = find_glyph(t, next_char(&s));
        if (!g) continue;
        int x0 = (pen4 + 2) / 4 + g->x0, y0 = base + g->y0;
        for (int y = 0; y < g->h; y++)
            for (int x = 0; x < g->b; x++) {
                int i = y * g->b + x;
                uint8_t b = t->data[g->pos + i / 2];
                uint8_t a = (i & 1) ? (b >> 4) : (b & 0x0F);
                a = (uint8_t)((a * light + 7) / 15);
                int yy = y0 + y, xx = x0 + x;
                if (a && yy >= 0 && yy < CORNER_H && xx >= 0 && xx < CORNER_W && a > corner[yy][xx]) corner[yy][xx] = a;
            }
        pen4 += g->adv4;
    }
    if (black) {
        int b = width4 / 4, x1 = CLOCK_RIGHT + 8, x0 = x1 - b - 16;
        if (x0 < 0) x0 = 0;
        if (x1 > CORNER_W) x1 = CORNER_W;
        if (width4)                                          // only the dot: no box
            for (int y = base - t->over - 3; y < base + t->under + 3; y++)
                if (y >= 0 && y < CORNER_H) for (int x = x0; x < x1; x++) corner[y][x] |= EDGE;
        draw_dot(dot);
        return;
    }
    for (int y = 0; y < CORNER_H; y++)                     // outline as in the text
        for (int x = 0; x < CORNER_W; x++) {
            if ((corner[y][x] & 0x0F) < 2) continue;
            for (int dy = -OUTLINE; dy <= OUTLINE; dy++)
                for (int dx = -OUTLINE; dx <= OUTLINE; dx++) {
                    if (dx * dx + dy * dy > OUTLINE * OUTLINE + 1) continue;
                    int yy = y + dy, xx = x + dx;
                    if (yy >= 0 && yy < CORNER_H && xx >= 0 && xx < CORNER_W) corner[yy][xx] |= EDGE;
                }
        }
    draw_dot(dot);
}

int text_width(int ts, const char *utf8) {
    const font_t *t = &fonts[ts];
    int width4 = 0;
    for (const char *s = utf8; *s; ) {
        const glyph_t *g = find_glyph(t, next_char(&s));
        if (g) width4 += g->adv4;
    }
    return width4 / 4;
}

int text_wrap(int ts, char row[2][128], int count) {
    const int max = CANVAS_W - 2 * OUTLINE - 8;
    if (count != 1 || text_width(ts, row[0]) <= max) return count;
    int n = (int)strlen(row[0]), middle = n / 2, best = -1;
    for (int i = 1; i < n - 1; i++)
        if (row[0][i] == ' ' && (best < 0 || abs(i - middle) < abs(best - middle))) best = i;
    if (best < 0) return count;
    memcpy(row[1], row[0] + best + 1, (size_t)(n - best));   // with the null
    row[0][best] = 0;
    return 2;
}

// Black box (fast blanking without color) over a rectangle
#define EVEN_BOXES 40             // px: rows closer in width than this get boxes of the same width

static void black_box(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > CANVAS_W) x1 = CANVAS_W;
    if (y1 > CANVAS_H) y1 = CANVAS_H;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) canvas[y][x] |= EDGE;
}

// draw_rows clears the canvas and stores the rows; text_step draws them (see text.h)
void draw_rows(int ts, const char *rows[], int count, bool black) {
    const font_t *t = &fonts[ts];
    clear();
    if (count > 2) { rows += count - 2; count = 2; }   // at most two rows: the bottom ones
    if (count < 0) count = 0;
    job.panel = false;
    job.t = t;
    job.count = count;
    for (int i = 0; i < count; i++) snprintf(job.row[i], 128, "%s", rows[i]);
    job.spacing = t->over + t->under + 2 * OUTLINE + 2;   // row spacing in picture lines
    job.lower = CANVAS_H - t->under - OUTLINE - 2;          // the lower row's baseline
    job.black = black;
    job.next = 0;
    job.outline_y = 0;
    job.active = true;
}

static bool panel_unit(void);
bool text_step(bool (*more)(void)) {
    while (job.active) {
        const font_t *t = job.t;
        bool row = false;                                   // a row ends the slice (one row is up to ~2 ms)
        if (job.panel) row = panel_unit();
        else if (job.next < job.count) {                    // one row
            int i = job.next++;
            job.width[i] = draw_row(t, job.row[i], job.lower - (job.count - 1 - i) * job.spacing, 15);
            row = true;
        } else if (job.next == job.count) {                 // the black boxes
            job.next++;
            int *width = job.width, count = job.count;
            // Two rows of almost the same width get the same box, so there is no small step between them
            if (count == 2 && width[0] > 0 && width[1] > 0 && abs(width[0] - width[1]) < EVEN_BOXES)
                width[0] = width[1] = width[0] > width[1] ? width[0] : width[1];
            for (int i = 0; i < count && job.black; i++) {
                int base = job.lower - (count - 1 - i) * job.spacing, b = width[i];
                if (b > 0) {                                 // box around the row, 10 px space at the sides
                    int x0 = (CANVAS_W - b) / 2 - 10;
                    black_box(x0, base - t->over - 3, x0 + b + 20, base + t->under + 3);
                }
            }
            if (job.black) job.outline_y = CANVAS_H;         // a black box needs no outline
        } else if (job.outline_y < CANVAS_H) {
            outline_row(job.outline_y++);
        } else job.active = false;
        if (job.active && more && (row || !more())) break;
    }
    return !job.active;
}

// draw_menu with the logo, or without it (logo = false)
// The menu's pages as a row of boxes at the bottom of the panel, the current one yellow
#define PAGE_W     20     // pixels per box
#define PAGE_GAP    8     // pixels between the boxes
#define PAGE_Y     84     // first canvas line of the boxes (4 lines: 2 per field)
#define PAGE_H      4
#define PAGE_LIFT   4     // the two rows move up this many lines to make room
#define ARROW_GRAY   9    // the drawn arrows, the same gray as the help row
#define UD_W        40    // pixels for the drawn ▲▼ in front of the help text (HELP_UPDOWN)
#define UD_GAP      12
static void menu_panel(int ts, const char *row1, const char *row2, bool logo, int page, int pages);
void draw_menu(int ts, const char *row1, const char *row2) { menu_panel(ts, row1, row2, false, -1, 0); }
void draw_menu_logo(int ts, const char *row1, const char *row2) { menu_panel(ts, row1, row2, true, -1, 0); }
void draw_menu_pages(int ts, const char *row1, const char *row2, int page, int pages) {
    menu_panel(ts, row1, row2, false, page, pages);
}

// Arrows drawn as triangles; the fonts have none.
// Only ▲▼ on the help row; Left/Right between the boxes is a known convention
static void arrow_px(int x, int y) {
    if (x >= 0 && x < CANVAS_W && y >= 0 && y < CANVAS_H) canvas[y][x] = (uint8_t)(EDGE | ARROW_GRAY);
}
static void arrow_ud(int cx, int tip, int dir, int half, int h) {         // dir -1 points up, +1 down
    for (int k = 0; k <= h; k++)
        for (int x = cx - half * k / h; x <= cx + half * k / h; x++) arrow_px(x, tip - dir * k);
}

// menu_panel clears the canvas and stores the panel; text_step draws it with panel_unit: the background
// (with the page boxes and the logo), then row 1, then row 2, each row in a slice of its own
static void menu_panel(int ts, const char *row1, const char *row2, bool logo, int page, int pages) {
    clear();
    job.panel = true;
    job.t = &fonts[ts];
    job.ts = ts;
    snprintf(job.row[0], 128, "%s", row1);
    job.two = row2 != NULL;
    if (row2) snprintf(job.row[1], 128, "%s", row2);
    job.logo = logo;
    job.page = page;
    job.pages = pages;
    job.next = 0;
    job.active = true;
}

static void panel_background(void) {
    const font_t *t = job.t;
    const bool logo = job.logo;
    const int page = job.page, pages = job.pages;
    // The panel is MENU_W wide and centered (the area that TVs normally show in full),
    // instead of the whole canvas, so that its frame is visible on TVs that hide more of the edges
    const int x0 = (CANVAS_W - MENU_W) / 2, x1 = x0 + MENU_W;
    black_box(x0, 0, x1, CANVAS_H);                           // the panel: black background
    for (int x = x0; x < x1; x++) {                         // gray frame at top and bottom
        canvas[0][x] |= 5; canvas[1][x] |= 5;
        canvas[CANVAS_H - 1][x] |= 5; canvas[CANVAS_H - 2][x] |= 5;
    }
    for (int y = 0; y < CANVAS_H; y++) {                    // and at the sides
        canvas[y][x0] |= 5; canvas[y][x0 + 1] |= 5; canvas[y][x0 + 2] |= 5;
        canvas[y][x1 - 1] |= 5; canvas[y][x1 - 2] |= 5; canvas[y][x1 - 3] |= 5;
    }
    // The two rows are centered in the panel's height (not at the bottom). What is centered is what shows: from the top of the capitals
    // in the upper row to the bottom of the descenders in the lower row. "over" also holds room for accents
    // above the capitals (Å), which would otherwise make the rows sit low.
    const glyph_t *cap_g = find_glyph(t, 'H');
    int cap = cap_g ? -cap_g->y0 : t->over;
    int spacing = t->over + t->under + 2;
    int lower = (CANVAS_H - (cap + spacing + t->under)) / 2 + cap + spacing;
    bool boxes = job.two && !logo && pages > 0 && pages <= 16 && page >= 0 && page < pages;
    if (boxes) {
        lower -= PAGE_LIFT;
        if (lower + t->under > PAGE_Y - 3) lower = PAGE_Y - 3 - t->under;   // keeps the help row clear of the boxes for any font
        const int span = pages * PAGE_W + (pages - 1) * PAGE_GAP;
        for (int i = 0; i < pages; i++) {
            const int bx = (CANVAS_W - span) / 2 + i * (PAGE_W + PAGE_GAP);
            for (int y = PAGE_Y; y < PAGE_Y + PAGE_H; y++)
                for (int x = bx; x < bx + PAGE_W; x++)
                    canvas[y][x] = (uint8_t)(EDGE | (i == page ? (DOT_YELLOW << 4) | 15 : 5));   // others: the frame's gray
        }
        canvas_color = true;
    }
    // With the logo it stands at the left, vertically centered, and the rows start to the right of it
    int left = -1, room = MENU_W - 24;
    if (logo) {
        // centered against the two rows (from the upper row's capitals to the lower row's descenders), or the panel with one row
        int mid = job.two ? (lower - spacing - cap + lower + t->under) / 2 : CANVAS_H / 2;
        int ly = mid - LOGO_H / 2;
        if (ly < 3) ly = 3;
        if (ly + LOGO_H > CANVAS_H - 3) ly = CANVAS_H - 3 - LOGO_H;
        const int lx = x0 + LOGO_PAD;
        for (int y = 0; y < LOGO_H; y++)
            for (int x = 0; x < LOGO_W; x++)
                if (logo_px[y][x]) canvas[ly + y][lx + x] = (uint8_t)(EDGE | logo_px[y][x]);
        canvas_color = true;
        left = lx + LOGO_W + LOGO_GAP;
        room = x1 - 12 - left;
    }
    job.cap = cap; job.spacing = spacing; job.lower = lower; job.left = left; job.room = room;
}

// Row 1, then row 2 (row[] is the stored copy; text_cut shortens it in place, which leaves room for the "…")
static void panel_row1(void) {
    const font_t *t = job.t;
    const int ts = job.ts, cap = job.cap, spacing = job.spacing, lower = job.lower, left = job.left, room = job.room;
    char *a = job.row[0];
    text_cut(ts, a, room);
    if (!job.two) {                                      // a message with one row stands in the middle
        draw_row_at(t, a, (CANVAS_H + cap - t->under) / 2, 15, left);   // capitals to descenders centered
        return;
    }
    draw_row_at(t, a, lower - spacing, 15, left);        // the choice: white
}
static void panel_row2(void) {
    const font_t *t = job.t;
    const int ts = job.ts, cap = job.cap, lower = job.lower, left = job.left, room = job.room;
    char *b = job.row[1];
    // HELP_UPDOWN at the start of row2 is drawn as ▲▼ in front of the rest of the help text
    const bool ud = b[0] == HELP_UPDOWN[0];
    const int aw = ud ? UD_W + UD_GAP : 0;
    char *bt = ud ? b + 1 : b;
    text_cut(ts, bt, room - aw);
    if (!ud) { draw_row_at(t, bt, lower, 9, left); return; }   // help text: gray
    const int w = text_width(ts, bt);
    const int x = left < 0 ? (CANVAS_W - (aw + w)) / 2 : left;
    const int h = cap * 2 / 3, top = lower - cap + (cap - h) / 2;
    arrow_ud(x + 9, top, -1, 9, h);
    arrow_ud(x + 31, top + h, 1, 9, h);
    draw_row_at(t, bt, lower, 9, x + aw);
}

// One step of the panel; true when a row was drawn (the slice ends)
static bool panel_unit(void) {
    int k = job.next++;
    if (k == 0) { panel_background(); return false; }
    if (k == 1) { panel_row1(); if (!job.two) job.active = false; return true; }
    panel_row2();
    job.active = false;
    return true;
}

void text_cut(int ts, char *utf8, int max_px) {
    if (text_width(ts, utf8) <= max_px) return;
    size_t n = strlen(utf8);
    while (n > 0) {
        n--;
        while (n > 0 && ((unsigned char)utf8[n] & 0xC0) == 0x80) n--;   // not in the middle of a character
        memcpy(utf8 + n, "\xE2\x80\xA6", 4);                          // "…" and the null
        if (text_width(ts, utf8) <= max_px) return;
    }
}

// Self test's image. Color classes 5 blue, 6 green and 7 white (below) besides the dot's 1-3.
// Inside the menu panel's width (24-552), the part every TV shows
#define TEST_LEFT   ((CANVAS_W - MENU_W) / 2)
#define TEST_STEP_W 52                      // 8 steps = 416 px: 24-439
#define TEST_BOX_X  456                     // the black box: 456-551
#define TEST_BOX_END (TEST_LEFT + MENU_W)
void draw_test_image(void) {
    clear();
    static const uint8_t cls[4] = { 2, 6, 5, 7 };   // red, green, blue, white
    for (int band = 0; band < 4; band++) {
        int y0 = band * 24, y1 = y0 + 22;           // 22 lines, then 2 lines where the picture shows
        for (int y = y0; y < y1; y++)
            for (int x = TEST_LEFT; x < TEST_LEFT + 8 * TEST_STEP_W; x++) {
                int level = (x - TEST_LEFT) / TEST_STEP_W;
                canvas[y][x] = (uint8_t)(EDGE | (cls[band] << 4) | ((level * 15 + 3) / 7));
            }
    }
    for (int y = 0; y < CANVAS_H; y++)
        for (int x = TEST_BOX_X; x < TEST_BOX_END; x++) canvas[y][x] = EDGE;   // black, fast blanking on
    const font_t *t = &fonts[0];
    const char *word[2] = { "OK", "next" };
    for (int i = 0; i < 2; i++) {
        int w = text_width(0, word[i]);
        draw_row_at(t, word[i], 40 + i * 40, 15, TEST_BOX_X + (TEST_BOX_END - TEST_BOX_X - w) / 2);
    }
    canvas_color = true;
}

// Coverage 0-15 and outline to pixel code: gray (or yellow) level 0-7 with fast blanking
static inline uint32_t pixel_code(int a, int k, bool yellow) {
    if (!k) return 0;
    uint32_t n = (uint32_t)(a * 7 + 7) / 15;
    uint32_t c = n | (n << 3);
    if (!yellow) c |= n << 6;
    return FB | c;
}

// The status dot's colors (red bits 0-2, green 3-5, blue 6-8)
static inline uint32_t dot_code(int a, int cls) {
    uint32_t n = (uint32_t)(a * 7 + 7) / 15;
    if (cls == DOT_YELLOW) return FB | n | (((n * 6 + 3) / 7) << 3);
    if (cls == DOT_RED) return FB | n;
    if (cls == 5) return FB | (n << 6);                   // Self test's blue, green and white
    if (cls == 6) return FB | (n << 3);
    if (cls == 7) return FB | n | (n << 3) | (n << 6);
    return FB | (((n * 6 + 3) / 7) << 3);                 // green, a little darker (bright on a CRT)
}

// field_build_begin writes the lines above the text (and the corner), field_build_step the canvas's rows
void field_build_begin(field_build_t *b, uint32_t *stream, int field, int first_line,
                       uint32_t lead_delay, bool interlace, bool yellow, bool with_corner) {
    uint32_t n = 0;
    b->stream = stream; b->field = field; b->lead_delay = lead_delay; b->interlace = interlace; b->yellow = yellow;
    b->j = 0;
    if (first_line < CORNER_LINE + CORNER_H / 2) with_corner = false;   // the text is too high: no corner
    // Lines above the text: wait out the line and write three black pixels without fast blanking.
    // The corner's lines: wait until the corner's left edge (PX_CYCLES per pixel) and output the corner.
    for (int i = 0; i < first_line; i++) {
        int j = i - CORNER_LINE;
        if (with_corner && j >= 0 && j < CORNER_H / 2) {
            int r1 = interlace ? 2 * j + field : 2 * j;
            int r2 = interlace ? r1 : 2 * j + 1;
            stream[n++] = lead_delay + PX_CYCLES * CORNER_X;
            stream[n++] = CORNER_W / 3 - 1;
            for (int x = 0; x < CORNER_W; x += 3) {
                uint32_t ord = 0;
                for (int k = 0; k < 3; k++) {
                    uint8_t p1 = corner[r1][x + k], p2 = corner[r2][x + k];
                    int a = ((p1 & 0x0F) + (p2 & 0x0F) + 1) / 2;
                    int kk = (p1 | p2) & EDGE;
                    int cls = ((p1 | p2) >> 4) & 7;
                    ord |= (cls ? dot_code(a, cls) : pixel_code(a, kk, yellow)) << (10 * k);
                }
                stream[n++] = ord;
            }
            continue;
        }
        stream[n++] = lead_delay;
        stream[n++] = 0;          // one triple
        stream[n++] = 0;
    }
    b->n = n;
}

bool field_build_step(field_build_t *b, bool (*more)(void)) {
    uint32_t *stream = b->stream, n = b->n, lead_delay = b->lead_delay;
    const int field = b->field;
    const bool interlace = b->interlace, yellow = b->yellow;
    while (b->j < CANVAS_H / 2) {
        const int j = b->j++;
        int r1 = interlace ? 2 * j + field : 2 * j;
        int r2 = interlace ? r1 : 2 * j + 1;
        stream[n++] = lead_delay;
        stream[n++] = TRIPLES - 1;
        for (int x = 0; x < CANVAS_W; x += 3) {
            uint32_t ord = 0;
            if (canvas_color)                                  // the logo's yellow stripe (bit 4), as in the corner
                for (int k = 0; k < 3; k++) {
                    uint8_t p1 = canvas[r1][x + k], p2 = canvas[r2][x + k];
                    int a = ((p1 & 0x0F) + (p2 & 0x0F) + 1) / 2;
                    int kk = (p1 | p2) & EDGE;
                    int cls = ((p1 | p2) >> 4) & 7;
                    ord |= (cls ? dot_code(a, cls) : pixel_code(a, kk, yellow)) << (10 * k);
                }
            else                                                // no color: the loop as before, no extra work per pixel
                for (int k = 0; k < 3; k++) {
                    int a = ((canvas[r1][x + k] & 0x0F) + (canvas[r2][x + k] & 0x0F) + 1) / 2;
                    int kk = (canvas[r1][x + k] | canvas[r2][x + k]) & EDGE;
                    ord |= pixel_code(a, kk, yellow) << (10 * k);
                }
            stream[n++] = ord;
        }
        if (more && b->j < CANVAS_H / 2 && !more()) break;
    }
    b->n = n;
    return b->j >= CANVAS_H / 2;
}

// ---- large panel with the keyboard ----
// The panel is taller than the canvas, so it is drawn in bands of CANVAS_H picture lines: each band is drawn on the canvas (shifted
// band_y lines up) and put directly in the field stream, only the field's lines. The panel is always interlace and
// equally wide on every line, so that the stream has the same structure when parts of it are redrawn while it is shown
// (test 1, redrawing without flicker). The canvas has free bits 4-6 for color: 0 gray/white, 1 yellow.
#define CLASS_YELLOW 0x10
static int band_y, band_h = CANVAS_H;          // the band: the panel's lines band_y .. band_y + band_h - 1

static void p_rect(int x0, int y0, int x1, int y1, int level, uint8_t cls) {
    y0 -= band_y; y1 -= band_y;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > CANVAS_W) x1 = CANVAS_W;
    if (y1 > band_h) y1 = band_h;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) canvas[y][x] = (uint8_t)(EDGE | cls | level);
}

static void p_frame(int x0, int y0, int x1, int y1, int t, int level) {
    p_rect(x0, y0, x1, y0 + t, level, 0); p_rect(x0, y1 - t, x1, y1, level, 0);
    p_rect(x0, y0, x0 + t, y1, level, 0); p_rect(x1 - t, y0, x1, y1, level, 0);
}

static int p_width(const font_t *t, const char *utf8) {
    int width4 = 0;
    for (const char *s = utf8; *s; ) {
        const glyph_t *g = find_glyph(t, next_char(&s));
        if (g) width4 += g->adv4;
    }
    return width4;
}

// Text with left edge x (in quarter pixels) and baseline base (the panel's coordinates). dark = dark text on
// light background (the highlighted key): the background's level is lowered where the character covers.
static void p_text4(const font_t *t, const char *utf8, int pen4, int base, int light, bool dark) {
    for (const char *s = utf8; *s; ) {
        const glyph_t *g = find_glyph(t, next_char(&s));
        if (!g) continue;
        int x0 = (pen4 + 2) / 4 + g->x0;
        int y0 = base + g->y0 - band_y;
        for (int y = 0; y < g->h; y++) {
            int yy = y0 + y;
            if (yy < 0 || yy >= band_h) continue;
            for (int x = 0; x < g->b; x++) {
                int i = y * g->b + x;
                uint8_t b = t->data[g->pos + i / 2];
                uint8_t a = (i & 1) ? (b >> 4) : (b & 0x0F);
                a = (uint8_t)((a * light + 7) / 15);
                int xx = x0 + x;
                if (!a || xx < 0 || xx >= CANVAS_W) continue;
                uint8_t old = canvas[yy][xx];
                if (dark) {
                    int fresh = 15 - a;
                    if (fresh < (old & 0x0F)) canvas[yy][xx] = (uint8_t)((old & 0xF0) | fresh);
                } else if (a > (old & 0x0F)) canvas[yy][xx] = (uint8_t)((old & 0xF0) | a);
            }
        }
        pen4 += g->adv4;
    }
}

static void p_text(const font_t *t, const char *utf8, int xc, int base, int light, bool dark) {
    p_text4(t, utf8, xc * 4 - p_width(t, utf8) / 2, base, light, dark);
}

// Is y0..y1 (the panel's coordinates) in the band? What is not is not drawn at all.
static bool in_band(int y0, int y1) { return y1 > band_y && y0 < band_y + band_h; }

// ---- The keyboard's layout (used both for drawing and by the menu to move the highlight) ----
static const char *const kb_chars[3][3] = {
    { "abcdefghijklm", "nopqrstuvwxyz", 0 },
    { "ABCDEFGHIJKLM", "NOPQRSTUVWXYZ", 0 },
    { "1234567890", "!\"#$%&'()*+,-./", ":;<=>?@[\\]^_`{|}~" },
};
static const char *const kb_lower[KB_LOWER] = { "abc", "ABC", "123", "space", "hide", "<-", "OK" };
static const int kb_part[KB_LOWER] = { 4, 4, 3, 5, 4, 3, 3 };     // width in twenty-sixths (after the width of the labels)

static int kb_char_rows(int s) { int n = 0; while (n < 3 && kb_chars[s][n]) n++; return n; }
int kb_rows(int s) { return kb_char_rows(s) + 1; }
int kb_keys(int s, int r) { return r < kb_char_rows(s) ? (int)strlen(kb_chars[s][r]) : KB_LOWER; }
bool kb_is_lower(int s, int r) { return r >= kb_char_rows(s); }
char kb_char(int s, int r, int k) { return r < kb_char_rows(s) ? kb_chars[s][r][k] : 0; }

void kb_key(int s, int r, int k, int *x0, int *x1, int *y0) {
    int inner = PANEL_W - 24;
    if (r < kb_char_rows(s)) {
        int n = (int)strlen(kb_chars[s][r]);
        *x0 = 12 + k * inner / n;
        *x1 = 12 + (k + 1) * inner / n - 2;
        *y0 = 84 + r * 36;
    } else {
        int before = 0;
        for (int i = 0; i < k; i++) before += kb_part[i];
        *x0 = 12 + before * inner / 26;
        *x1 = 12 + (before + kb_part[k]) * inner / 26 - 2;
        *y0 = PANEL_H - 46;
    }
}

static void kb_draw_key(const font_t *t, const panel_t *p, int r, int k) {
    int x0, x1, y0;
    kb_key(p->screen, r, k, &x0, &x1, &y0);
    if (!in_band(y0 - PANEL_OUT_ABOVE, y0 + KB_OUT)) return;
    bool selected = r == p->row && k == p->col;
    bool lower = kb_is_lower(p->screen, r);
    bool active = lower && k == p->screen;                   // the tab that is shown
    char s[2] = { kb_char(p->screen, r, k), 0 };
    const char *label = lower ? (k == KB_HIDE && p->hide ? "show" : kb_lower[k]) : s;
    if (selected) p_rect(x0, y0, x1, y0 + 32, 15, CLASS_YELLOW);
    else p_rect(x0, y0, x1, y0 + 32, active ? 8 : 4, 0);
    p_text(t, label, (x0 + x1) / 2, y0 + 25, 15, selected);
}

static void draw_keyboard(const font_t *t, const panel_t *p) {
    if (in_band(38, 76)) {
        p_rect(12, 38, PANEL_W - 12, 76, 2, 0);             // the input field
        p_frame(12, 38, PANEL_W - 12, 76, 2, 7);
        // Hidden text is shown as dots. If it does not fit, the end is shown (what is being typed now).
        char shown[3 * KB_TEXT_MAX + 4];
        size_t n = 0, l = strlen(p->text);
        if (p->hide) for (size_t i = 0; i < l; i++) { memcpy(shown + n, "\xE2\x80\xA2", 3); n += 3; }   // •
        else { memcpy(shown, p->text, l); n = l; }
        shown[n++] = '|'; shown[n] = 0;
        const char *v = shown;
        while (*v && p_width(t, v) / 4 > PANEL_W - 48) { v++; while (((unsigned char)*v & 0xC0) == 0x80) v++; }
        p_text4(t, v, 20 * 4, 66, 15, false);
    }
    for (int r = 0; r < kb_rows(p->screen); r++)
        for (int k = 0; k < kb_keys(p->screen, r); k++) kb_draw_key(t, p, r, k);
}

// The signal strength: four bars, filled by level (dark on the yellow row)
static void draw_bars(int x, int y_base, int step, bool selected) {
    for (int i = 0; i < 4; i++) {
        int h = 6 + 4 * i, x0 = x + i * 8;
        int level = i < step ? (selected ? 2 : 15) : (selected ? 11 : 4);
        p_rect(x0, y_base - h, x0 + 5, y_base, level, selected ? CLASS_YELLOW : 0);
    }
}

static void draw_list(const font_t *t, const panel_t *p) {
    for (int i = 0; i < PANEL_LIST_ROWS; i++) {
        int nr = p->first + i;                              // n = the row "Search again", n + 1 "Forget …"
        if (nr > p->n + p->forget) break;
        int y = PANEL_LIST_Y(i);
        if (!in_band(y - PANEL_OUT_ABOVE, y + PANEL_LIST_OUT)) continue;
        bool selected = nr == p->selected;
        if (selected) p_rect(12, y, PANEL_W - 12, y + PANEL_LIST_H, 15, CLASS_YELLOW);
        else p_rect(12, y, PANEL_W - 12, y + PANEL_LIST_H, 3, 0);
        if (nr == p->n) { p_text4(t, "Search again", 22 * 4, y + 23, 15, selected); continue; }
        if (nr == p->n + 1) { p_text4(t, "Forget saved network", 22 * 4, y + 23, 15, selected); continue; }
        char name[48];
        snprintf(name, sizeof name, "%s", p->nets[nr].name);
        text_cut((int)(t - fonts), name, PANEL_W - 140);   // long name: shortened with …
        p_text4(t, name, 22 * 4, y + 23, 15, selected);
        if (p->nets[nr].open_net) p_text(t, "Open", PANEL_W - 90, y + 23, selected ? 15 : 9, selected);
        draw_bars(PANEL_W - 52, y + 25, p->nets[nr].step, selected);
    }
    if (in_band(PANEL_H - 36, PANEL_H - 6)) p_text4(t, p->info, 16 * 4, PANEL_H - 14, 9, false);
}

static void panel_draw(int ts, const panel_t *p) {
    const font_t *t = &fonts[ts];
    p_rect(0, 0, PANEL_W, PANEL_H, 0, 0);                  // black background with fast blanking
    p_frame(0, 0, PANEL_W, PANEL_H, 2, 7);                    // gray frame
    if (in_band(0, 36)) p_text4(t, p->title, 14 * 4, 28, 11, false);
    if (p->kind == PANEL_LIST) draw_list(t, p);
    else draw_keyboard(t, p);
}

static inline uint32_t panel_code(uint8_t p) {
    if (!(p & EDGE)) return 0;
    uint32_t n = (uint32_t)((p & 0x0F) * 7 + 7) / 15;
    if (p & CLASS_YELLOW) return FB | n | (((n * 6 + 3) / 7) << 3);   // yellow: red and a little less green
    return FB | n | (n << 3) | (n << 6);
}

uint32_t panel_build(uint32_t *s0, uint32_t *s1, uint32_t max, int first_line, int ts, const panel_t *p,
                    uint32_t lead_delay, int y0, int y1, bool entire) {
    const int triples = PANEL_W / 3, x0 = (CANVAS_W - PANEL_W) / 2;
    const uint32_t per_line = 2u + (uint32_t)triples;
    uint32_t n_tot = panel_words_per_field(first_line);
    if (n_tot > max) return 0;
    uint32_t *s[2] = { s0, s1 };
    if (entire) {
        y0 = 0; y1 = PANEL_H;
        for (int f = 0; f < 2; f++)
            for (int i = 0; i < first_line; i++) {         // the lines above the panel
                s[f][3 * i] = lead_delay;
                s[f][3 * i + 1] = 0;
                s[f][3 * i + 2] = 0;
            }
    }
    if (y0 < 0) y0 = 0;
    if (y1 > PANEL_H) y1 = PANEL_H;
    for (int b0 = y0; b0 < y1; b0 += CANVAS_H) {
        int end = b0 + CANVAS_H < y1 ? b0 + CANVAS_H : y1;
        band_y = b0;
        band_h = end - b0;                               // only the band's lines are cleared and drawn
        memset(canvas, 0, (size_t)band_h * CANVAS_W);
        panel_draw(ts, p);
        for (int r = b0; r < end; r++) {                 // every picture line belongs to one of the fields
            const uint8_t *row = canvas[r - b0];
            uint32_t *u = s[r & 1] + (uint32_t)first_line * 3u + (uint32_t)(r / 2) * per_line;
            *u++ = lead_delay + PX_CYCLES * (uint32_t)x0;
            *u++ = (uint32_t)triples - 1;
            for (int x = 0; x < PANEL_W; x += 3)
                *u++ = panel_code(row[x]) | (panel_code(row[x + 1]) << 10) | (panel_code(row[x + 2]) << 20);
        }
    }
    band_y = 0;
    band_h = CANVAS_H;
    clear();
    return n_tot;
}

uint32_t panel_words_per_field(int first_line) {
    return (uint32_t)first_line * 3u + (uint32_t)PANEL_HEIGHT * (2u + (uint32_t)(PANEL_W / 3));
}
