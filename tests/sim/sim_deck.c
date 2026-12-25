// The LaserDisc player and the disc.
//
// The disc is an SRT file with made-up captions, sent as closed captions: two bytes per frame on line 21, field A, as a
// pop-on disc does (loaded while the previous caption shows, then flipped into view). The player gives the disc's picture
// or its own (stop, pause, search), or no signal at all, which is what Line21 sees of it.
//
// How long the player takes is a setting: a range, and each time a new value in it. The defaults are what the logs of a real
// player show, not a claim about every player: Line21 must work with every NTSC player.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sim.h"

#define FRAME_MS (1001.0 / 30.0)
#define SIDES_MAX 8

// The logs show when Line21 saw it: Line21 needs 0.4 s to be sure that the picture came or went, which is taken off here.
range_t deck_start_s = { 11, 14.2 }, deck_search_s = { 1.8, 3 }, deck_tail_s = { 0, 0 }, deck_off_sync_s = { 9, 9 }, deck_overlap_s = { 5.9, 6 };
range_t deck_press_s = { 0, 0.2 }, deck_stop_s = { 0, 0.1 }, deck_resume_s = { 0.2, 0.4 }, deck_skip_s = { 0.2, 0.4 };
range_t deck_step_ms = { 440, 700 }, deck_begin_ms = { 0, 600 };
range_t deck_scan_speed = { 30, 30 }, deck_cav = { 0, 0 }, deck_cc_bad = { 0, 0 }, deck_cc_lost = { 0, 0 };
#define SHORT_PAUSE_US 5000000u        // after a pause this short the disc goes on where it was (seen once, after 4 s)

static uint16_t *line21;             // per frame of the film: the two bytes without parity, 0 = empty
static long frames;
static double side_start[SIDES_MAX + 1];   // film time in ms; one more than the sides: the end of the film
static int sides = 1, side = 0;

static deck_state_t state = DECK_STOP;
static double film;                  // ms
static double target;                // DECK_SEARCH: where to
static int scan_dir;
static uint64_t now_us, t_until;     // t_until: when DECK_START, DECK_SEARCH, DECK_END or the signal after power off ends
static deck_state_t next;            // a button was pressed: the player goes to this state at t_next, until then nothing shows
static uint64_t t_next, t_paused;    // t_next 0: nothing waits
static double side_end;              // where this side's picture ends
static uint32_t rng = 21;

void deck_seed(uint32_t seed) { rng = seed ? seed : 1; }
static double random_share(void) {
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return (double)rng / 4294967296.0;
}

static double pick(range_t r) { return r.lo + (r.hi - r.lo) * random_share(); }

// ---- the disc ----
typedef struct { double a, b; char row[2][33]; int n; } caption_t;

static double srt_ms(const char *s) {
    int h, m, sec, ms;
    return sscanf(s, "%d:%d:%d,%d", &h, &m, &sec, &ms) == 4 ? ((h * 60.0 + m) * 60 + sec) * 1000 + ms : -1;
}

static bool put(long frame, uint8_t b1, uint8_t b2) {
    if (frame < 0 || frame >= frames || line21[frame]) return false;
    line21[frame] = (uint16_t)(b1 << 8 | b2);
    return true;
}

// The caption's bytes in the free frames before it shows, from the last one backward; not before the previous one showed.
static void put_caption(const caption_t *c, long shows, long previous) {
    uint8_t p[96][2]; int n = 0;
    p[n][0] = 0x14; p[n++][1] = 0x20;                             // RCL: pop-on
    p[n][0] = 0x14; p[n++][1] = 0x2E;                             // ENM: empty the hidden memory
    for (int r = 0; r < c->n; r++) {
        p[n][0] = 0x14; p[n++][1] = c->n - r == 2 ? 0x40 : 0x60;   // PAC: row 14 or 15
        for (const char *t = c->row[r]; *t; t += t[1] ? 2 : 1) { p[n][0] = (uint8_t)t[0]; p[n++][1] = (uint8_t)t[1]; }
    }
    int room = 0;
    for (long f = shows - 1; f > previous && f >= 0; f--) if (!line21[f]) room++;
    if (room < n) return;                                         // a real disc would not have this caption either
    for (long f = shows - 1; n > 0; f--) if (put(f, p[n - 1][0], p[n - 1][1])) n--;
}

bool deck_load(const char *srt_file) {
    FILE *f = fopen(srt_file, "r");
    if (!f) return false;
    caption_t *c = NULL; int n = 0;
    bool text = false;
    char l[256];
    while (fgets(l, sizeof l, f)) {
        l[strcspn(l, "\r\n")] = 0;
        char *arrow = strstr(l, " --> ");
        if (arrow) {
            c = realloc(c, (size_t)(n + 1) * sizeof *c);
            memset(&c[n], 0, sizeof *c);
            c[n].a = srt_ms(l); c[n].b = srt_ms(arrow + 5);
            n++; text = true;
        } else if (!l[0]) text = false;
        else if (text && c[n - 1].n < 2) snprintf(c[n - 1].row[c[n - 1].n++], sizeof c->row[0], "%.32s", l);
    }
    fclose(f);
    if (!n) { free(c); return false; }
    free(line21);
    double end = c[n - 1].b + 60000;
    frames = (long)(end / FRAME_MS) + 1;
    line21 = calloc((size_t)frames, sizeof *line21);
    long *shows = malloc((size_t)n * sizeof *shows);
    for (int i = 0; i < n; i++) {                                  // first when each shows and goes: that is what must be right
        shows[i] = (long)(c[i].a / FRAME_MS + 0.5);
        long gone = (long)(c[i].b / FRAME_MS + 0.5);
        put(shows[i], 0x14, 0x2F);                               // EOC: shown
        if (i + 1 == n || gone < (long)(c[i + 1].a / FRAME_MS + 0.5)) put(gone, 0x14, 0x2C);   // EDM: gone
    }
    for (int i = 0; i < n; i++) put_caption(&c[i], shows[i], i ? shows[i - 1] : -1);
    free(shows); free(c);
    side_start[0] = 0; side_start[1] = end; sides = 1; side = 0; film = 0;
    return true;
}

bool deck_sides(const char *starts) {
    double end = side_start[sides], s[SIDES_MAX];
    int n = 0, used;
    double v;
    while (n < SIDES_MAX && sscanf(starts, "%lf%n", &v, &used) == 1) {
        if (v * 1000 >= end || (n && v * 1000 <= s[n - 1])) return false;
        s[n++] = v * 1000; starts += used;
    }
    if (!n) return false;
    memcpy(side_start, s, (size_t)n * sizeof *s);
    side_start[n] = end; sides = n; side = 0; film = side_start[0]; state = DECK_STOP;
    return true;
}

// ---- the buttons ----
static bool on_disc(void) { return state == DECK_PLAY || state == DECK_PAUSE || state == DECK_SCAN; }

static double within_side(double ms) {
    if (ms < side_start[side]) ms = side_start[side];
    if (ms > side_start[side + 1] - 1000) ms = side_start[side + 1] - 1000;
    return ms;
}

static void wait_s(double s) { t_until = now_us + (uint64_t)(s * 1e6); }

static void soon(deck_state_t to, double s) { next = to; t_next = now_us + (uint64_t)(s * 1e6) + 1; }

// The state itself: at once, or when the player has reacted to the button
static void enter(deck_state_t to) {
    t_next = 0;
    if (to == DECK_PAUSE) t_paused = now_us;
    if (to == DECK_PLAY && state == DECK_PAUSE && now_us - t_paused > SHORT_PAUSE_US) film = within_side(film + pick(deck_step_ms));
    if (to == DECK_STOP) film = side_start[side];
    if (to == DECK_START) wait_s(pick(deck_start_s));
    if (to == DECK_SEARCH) wait_s(pick(deck_search_s));
    if (to == DECK_END) wait_s(pick(deck_tail_s));
    state = to;
}

static bool side_over(void) { return film >= side_start[side + 1]; }

static void find_side_end(void) {      // the picture can run on past the place where the next side starts
    side_end = side_start[side + 1] + (side + 1 < sides ? pick(deck_overlap_s) * 1000 : 0);
}

bool deck_command(const char *name, double v) {
    if (!strcmp(name, "power")) {                                 // 1 on, 0 off
        if (v) { if (state != DECK_OFF) return false; enter(DECK_STOP); }
        else { if (state == DECK_OFF) return false; enter(DECK_OFF); wait_s(pick(deck_off_sync_s)); }
        return true;
    }
    if (state == DECK_OFF) return false;
    if (!strcmp(name, "play") || !strcmp(name, "pause")) {        // one button: play, and pause while it plays
        if (t_next) return false;                                 // it has not reacted to the last press yet
        bool pause = !strcmp(name, "pause");                      // "pause" only does that, so that a test cannot mix them up
        if (pause && state != DECK_PLAY) return false;
        if (state == DECK_STOP) enter(DECK_START);
        else if (state == DECK_PLAY) soon(DECK_PAUSE, pick(deck_press_s));
        else if (state == DECK_PAUSE) soon(DECK_PLAY, pick(deck_resume_s));
        else if (state == DECK_SCAN) enter(DECK_PLAY);
        else return false;
    } else if (!strcmp(name, "stop")) {
        if (on_disc()) soon(DECK_STOP, pick(deck_stop_s));
        else enter(DECK_STOP);
    } else if (!strcmp(name, "skip")) {                            // seconds forward or back, as a chapter or time search
        if (!on_disc()) return false;
        target = within_side(film + v * 1000); soon(DECK_SEARCH, pick(deck_skip_s));
    } else if (!strcmp(name, "scan")) {                           // 1 forward, -1 back; play ends it
        if (!on_disc()) return false;
        scan_dir = v < 0 ? -1 : 1; enter(DECK_SCAN);
    } else if (!strcmp(name, "side")) {                           // turn the disc: side n, stopped
        if (v < 1 || v > sides) return false;
        side = (int)v - 1; enter(DECK_STOP);
    } else if (!strcmp(name, "playing") || !strcmp(name, "paused")) {   // not buttons: the disc already plays or stands, at v seconds in the film
        for (side = sides - 1; side > 0 && v * 1000 < side_start[side]; side--) {}
        film = within_side(v * 1000); find_side_end();
        state = DECK_PLAY; t_next = 0;
        if (!strcmp(name, "paused")) enter(DECK_PAUSE);
    } else return false;
    return true;
}

// ---- the signal ----
static uint8_t parity(uint8_t c) { return __builtin_parity(c) ? c : c | 0x80; }

void deck_field(uint64_t now, int kind, deck_field_t *f) {
    now_us = now;
    memset(f, 0, sizeof *f);
    f->sync = state != DECK_OFF || now < t_until;
    if (t_next && now >= t_next) enter(next);
    if (state == DECK_START && now >= t_until) {                  // the first picture is not at the same place every time
        film = side_start[side] + pick(deck_begin_ms); find_side_end(); enter(DECK_PLAY);
    }
    if (state == DECK_SEARCH && now >= t_until) { film = target; enter(DECK_PLAY); }
    if (state == DECK_END && now >= t_until) enter(DECK_STOP);
    if (state == DECK_PLAY || state == DECK_SCAN) {
        // a scan of a CLV disc: the disc and nothing by turns, 0.6 s period. A CAV disc keeps its picture
        f->disc_picture = state == DECK_PLAY || deck_cav.lo > 0 || now / 300000 % 2 == 0;
        if (kind == 0 && f->disc_picture) {
            long fr = (long)(film / FRAME_MS + 0.25);           // +0.25: never on the edge between two frames
            f->cc_line = random_share() >= deck_cc_lost.lo;
            // past the place where the next side starts the disc shows a still sign that the side is over, without captions. How far
            // the picture runs on (overlap) is the length of that sign. Other discs have been seen to go black instead (tail)
            if (fr >= 0 && fr < frames && !side_over()) { f->b1 = line21[fr] >> 8; f->b2 = line21[fr] & 0xFF; }
            f->b1 = parity(f->b1); f->b2 = parity(f->b2);
            if (random_share() < deck_cc_bad.lo) f->b1 ^= 1 << (int)(random_share() * 7);
        }
        film += FRAME_MS / 2 * (state == DECK_SCAN ? scan_dir * deck_scan_speed.lo : 1);
        if (film < side_start[side]) { film = side_start[side]; state = DECK_PLAY; }
        if (film >= side_end) { film = side_end; enter(DECK_END); }
    }
}

const char *deck_state_name(void) {
    static const char *const n[] = { "off", "stop", "start", "play", "pause", "search", "scan", "end" };
    return n[state];
}
// What the TV shows besides Line21's own text
const char *deck_shows(void) {
    static char over[24];
    static const char *const n[] = { "nothing", "STOP", "START", "the film", "PAUSE", "SEARCH", "the film, fast", "black" };
    if (state != DECK_PLAY || !side_over()) return n[state];
    snprintf(over, sizeof over, "END OF SIDE %d", side + 1);
    return over;
}
int deck_side(void) { return side + 1; }
double deck_film_ms(void) { return film; }
