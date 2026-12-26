// Text rendering for Line21 (two rows, black box and menu).
// The text is drawn on a "canvas" at full resolution (picture lines in both fields),
// gets a black outline and is then split into two field streams that DMA
// feeds to the PIO program text_line.
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define CANVAS_W     576            // pixels per line, 80 ns per pixel = 46.08 us
#define CANVAS_H     96             // picture lines, 48 per field (two text rows)
#define PX_CYCLES    12             // text_line.pio's cycles per pixel (6.7 ns each)
#define TRIPLES  (CANVAS_W / 3)    // three pixels per 32-bit word
#define OUTLINE    2              // width of the outline in pixels
#define MAX_LINE 200            // highest first line for the canvas in the field
// The corner: a small canvas of its own for the box's clock in the top right corner
#define CORNER_W    150            // pixels (50 triples; 132 → 150, room between the clock and the dot)
#define CORNER_H    48             // picture lines, 24 per field
#define CORNER_LINE 40            // first line in the field after vertical sync (below the top edge of the TV)
#define CORNER_X    (CANVAS_W - CORNER_W - 12)   // left edge in pixels from the canvas's left edge
#define MAX_WORDS   ((MAX_LINE * 3) + (CANVAS_H / 2) * (2 + TRIPLES) + (CORNER_H / 2) * (CORNER_W / 3))

// Color bits: 0-2 red, 3-5 green, 6-8 blue, bit 9 fast blanking
#define FB (1u << 9)

// Draws one or two text rows (UTF-8), centered, with font no. ts
// (0..FONT_COUNT-1). A single row lands on the canvas's lower row.
// black = true: black box behind each row instead of an outline.
// draw_rows only clears the canvas and stores the rows (copied). text_step draws them: one row at a time
// (a row always ends the step),
// then the black boxes or the outline one canvas row at a time, as long as more() returns true (more = NULL: to the
// end). It returns true when the canvas is finished; call it until then before the fields are built. The
// menu panel (draw_menu, draw_menu_logo, draw_menu_pages) is stored the same way: its background, then one row per
// step. The other draw_ functions finish at once, and drawing anything else drops stored work that was not finished.
void draw_rows(int ts, const char *rows[], int count, bool black);
bool text_step(bool (*more)(void));

// Shortens a row with "…" until it is at most max_px wide (the buffer must hold 3 extra bytes).
void text_cut(int ts, char *utf8, int max_px);

// Draws the menu panel: black background with a gray frame, row1 white, row2 gray.
// The panel is MENU_W pixels wide and centered; row2 = NULL gives one row in the middle (a message).
#define MENU_W      528            // pixels: about 80 % of the active line, the part every TV shows
void draw_menu(int ts, const char *row1, const char *row2);
// The same panel with the Line21 logo at the left (logo.h, made by tools/logo.py); the rows are left-aligned beside it
#define LOGO_PAD    16             // pixels from the panel's left edge to the logo
#define LOGO_GAP    20             // pixels from the logo to the rows. Room left for the rows: 309 px; the longest address
                                   // "http://255.255.255.255" is 304 px in Modern, so a wider logo or gap cuts it with "…"
void draw_menu_logo(int ts, const char *row1, const char *row2);
// The menu with its pages as boxes at the bottom; page (0..pages-1) is yellow
void draw_menu_pages(int ts, const char *row1, const char *row2, int page, int pages);
// At the start of row2, drawn as ▲▼ ("Up/Down"); the fonts have no arrows
#define HELP_UPDOWN "\x01"

// The width in pixels of a text row (UTF-8) with font no. ts, without drawing.
int text_width(int ts, const char *utf8);

// A single row that is too wide for the canvas is split at the space that is
// closest to the middle. Returns the new number of rows.
int text_wrap(int ts, char row[2][128], int count);

// Eight levels of red, green, blue and white in four bands, and at the right a black box with
// fast blanking and "OK next" in it; the picture shows between the bands.
void draw_test_image(void);

// Draws a short text in the corner (the clock). light 15 = white, lower = gray. black = black box instead of an outline.
// The status dot right of the clock (canvas x 552, field line 52, radius 6 + a 2 px black ring).
// The clock is right-aligned with a fixed gap to the dot, so it never moves when the dot comes or goes.
// DOT_PAUSE = the pause sign ⏸ in the dot's place, in the text's color, while you have paused.
enum { DOT_NONE, DOT_YELLOW, DOT_RED, DOT_GREEN, DOT_PAUSE };
void draw_corner(const char *utf8, int light, bool black, int dot);   // always in Modern

// The field stream for field 0 or 1. first_line is counted from the first
// line after vertical sync, lead_delay in PIO cycles (6.7 ns) after the start of the
// line sync. interlace = false gives the same picture in both fields (line doubling).
// corner = true: the corner is output on lines CORNER_LINE onwards (if the text is lower).
// Built in slices for core 1. field_build_begin writes the lines above the text (and the corner);
// field_build_step writes the canvas's rows (48 per field) as long as more() returns true (NULL: to the end) and
// returns true when the field is finished; b->n is then the number of words.
typedef struct {
    uint32_t *stream;
    uint32_t n, lead_delay;
    int field, j;                // j: the next canvas row of the field (0-47)
    bool interlace, yellow;
} field_build_t;
void field_build_begin(field_build_t *b, uint32_t *stream, int field, int first_line,
                       uint32_t lead_delay, bool interlace, bool yellow, bool corner);
bool field_build_step(field_build_t *b, bool (*more)(void));

// Number of fonts and their names (for printing).
int font_count(void);                        // the number of font families (Modern, Teletext, VCR)
const char *font_name(int family);
int font_index(int family, bool small);      // the ts for the subtitles: a family in Normal or Small

// ---- large panel (drawn in bands, always interlace): the keyboard and the network list ----
#define PANEL_W     480          // pixels (160 triples)
#define PANEL_HEIGHT  124          // lines per field
#define PANEL_H     (2 * PANEL_HEIGHT)   // picture lines
#define KB_TEXT_MAX 63           // longest text (like a WPA password)
#define KB_LOWER    7            // bottom row: abc, ABC, 123, space, hide/show, <-, OK
#define PANEL_NET_MAX 10         // networks in the list
#define PANEL_LIST_ROWS 5      // networks visible at the same time
enum { PANEL_KEYBOARD, PANEL_LIST };

typedef struct {
    char    name[33];
    int8_t  step;                // signal 1-4
    uint8_t open_net;               // 1 = without password
} panel_network_t;

typedef struct {
    uint8_t kind;                 // PANEL_KEYBOARD or PANEL_LIST
    char    title[64];
    // the keyboard
    char    text[KB_TEXT_MAX + 1];
    int8_t  screen;               // 0 abc, 1 ABC, 2 123 (digits and symbols)
    int8_t  row, col;            // highlighted key
    uint8_t hide;                // 1 = the text is shown as dots
    // the list: the networks and last the row "Search again"
    uint8_t n, selected, first;     // number, highlighted row (n = Search again), first visible row
    uint8_t forget;              // 1 = row n + 1 is "Forget saved network"
    char    info[64];            // the row below the list
    panel_network_t nets[PANEL_NET_MAX];
} panel_t;

// The keyboard's layout (the same for drawing and for the highlight in the menu)
int  kb_rows(int screen);                         // rows of keys, the bottom row included
int  kb_keys(int screen, int row);
bool kb_is_lower(int screen, int row);
char kb_char(int screen, int row, int col);     // 0 on the bottom row
void kb_key(int screen, int row, int col, int *x0, int *x1, int *y0);   // the panel's coordinates, height 32
enum { KB_ABC, KB_ABC_UPPER, KB_123, KB_SPACE, KB_HIDE, KB_DELETE, KB_OK };   // the bottom row's keys
// Row i of the list (0 = first visible): the panel's y and height
#define PANEL_LIST_Y(i) (38 + (i) * 32)
#define PANEL_LIST_H    30
// What is redrawn for a row or key: from PANEL_OUT_ABOVE lines above the box (dots on Å, Ä, Ö) to
// PANEL_LIST_OUT or KB_OUT lines below the box's top edge (characters that reach below the box: g, j, p, q, y)
#define PANEL_OUT_ABOVE    4
#define PANEL_LIST_OUT   34
#define KB_OUT            36

// Builds the panel's stream for both fields (s0, s1, at most max words each). entire = the whole stream; otherwise only
// picture lines y0..y1-1 (the panel's coordinates) in streams that already have the same structure.
// Each band is drawn once and gives lines to both fields. Returns words per field, 0 if it does not fit.
uint32_t panel_build(uint32_t *s0, uint32_t *s1, uint32_t max, int first_line, int ts, const panel_t *p,
                    uint32_t lead_delay, int y0, int y1, bool entire);
uint32_t panel_words_per_field(int first_line);
