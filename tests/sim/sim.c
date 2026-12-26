// Line21 on a computer: the firmware's own modules, driven by a made-up LaserDisc player on a clock of their own.
// See README.md for what is real, what is made up and the commands.
//
// This file does what line21.c does around the other modules. What line21.c decides (the disc picture, the CC status, the
// status dot) is not copied here: build.py cuts those parts out of line21.c into line21_parts.h, line21_picture.h and
// line21_nosync.h, so the simulator always runs what the firmware runs.
#include <ctype.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "pico/stdlib.h"
#include "pico/stdio/driver.h"
#include "hardware/sync.h"
#include "ap.h"
#include "biphase.h"
#include "cc.h"
#include "disc_log.h"
#include "files.h"
#include "led.h"
#include "menu.h"
#include "ota.h"
#include "player.h"
#include "selftest.h"
#include "settings.h"
#include "text.h"
#include "web.h"
#include "sim.h"

// ---- the clock: moves only when the simulation moves ----
static uint64_t now_us = 2500000;    // Line21 has waited 2 s for USB before it looks at the picture
uint64_t time_us_64(void) { return now_us; }

// ---- what printf gives, also to the Line21 log's copy of the Serial Monitor ----
static stdio_driver_t *log_driver;
void stdio_set_driver_enabled(stdio_driver_t *d, bool on) { log_driver = on ? d : NULL; }
int sim_printf(const char *fmt, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n >= (int)sizeof b) n = sizeof b - 1;
    fwrite(b, 1, (size_t)n, stdout);
    if (log_driver) log_driver->out_chars(b, n);
    return n;
}

// ---- cut out of line21.c ----
#define critical_section_enter_blocking(l) ((void)0)
#define critical_section_exit(l) ((void)0)
static bool pic_state = false;
static uint64_t pic_t_changed = 0;
static uint32_t pic_sync_nr = 0;
#include "sim_printf.h"
#include "line21_parts.h"
#undef printf

bool disc_picture_state(uint64_t *t_changed, uint32_t *sync_nr) { *t_changed = pic_t_changed; *sync_nr = pic_sync_nr; return pic_state; }

// ---- the TV's messages (as show_message in line21.c) ----
static char msg[2][128];
static int msg_count;
static uint32_t msg_serial;
static uint64_t msg_end;
void show_message(const char *r1, const char *r2, int seconds) {
    snprintf(msg[0], sizeof msg[0], "%s", r1);
    snprintf(msg[1], sizeof msg[1], "%s", r2 ? r2 : "");
    msg_count = r2 ? 2 : 1; msg_serial++;
    msg_end = now_us + (uint64_t)seconds * 1000000u;
    printf("TV: %s%s%s\n", r1, r2 ? " / " : "", r2 ? r2 : "");
}
void hide_message(void) { msg_count = 0; }
uint32_t message_shown(void) { return msg_count ? msg_serial : 0; }
void update_message(uint32_t serial, const char *r1, const char *r2) {
    if (!msg_count || serial != msg_serial) return;
    snprintf(msg[0], sizeof msg[0], "%s", r1);
    snprintf(msg[1], sizeof msg[1], "%s", r2 ? r2 : "");
    msg_count = r2 ? 2 : 1;
}

// ---- the hardware and Wi-Fi: made up, always well ----
void request_redraw(void) {}
bool usb_computer(void) { return false; }
void request_update_mode(void) { printf("SIM: Firmware update mode is not simulated\n"); }
uint32_t mem_free_now(void) { return 30000; }
uint32_t mem_lowest(void) { return 25000; }
void mem_report(mem_report_t *r) {
    memset(r, 0, sizeof *r);
    r->c0_size = 8192; r->c1_size = 12288; r->net_started = true; r->net_size = 24000; r->conn_size = 12;
}
const char *web_address(void) { return "http://127.0.0.1"; }
bool web_cc_found(void);
const char *wifi_network(void) { return "Simulated"; }
bool wifi_signal(int32_t *rssi, bool *rssi_ok, const char **state) { *rssi = -50; *rssi_ok = true; *state = "connected"; return true; }
void wifi_web_scan(void) {}
void wifi_web_join(const char *name, const char *password) { (void)name; (void)password; }
int wifi_web_nets(const wifi_web_net_t **nets, bool *scanning) { *nets = NULL; *scanning = false; return 0; }
int wifi_web_try(const char **name, const char **why) { *name = *why = ""; return WIFI_TRY_NONE; }
void wifi_forget_request(void) {}
bool wifi_forget_possible(void) { return false; }
void led_set_test(bool on) { (void)on; }
void ap_request(bool on) { (void)on; }
void ap_name(char *dst, size_t max) { snprintf(dst, max, "Line21-0000"); }
bool ap_active(void) { return false; }
const char *ap_ssid(void) { return ""; }
int ap_clients(void) { return 0; }
uint32_t ap_seconds_left(void) { return 0; }
int ap_channel(void) { return 0; }
bool ap_is_local(const ip_addr_t *l, const ip_addr_t *r) { (void)l; (void)r; return false; }
int ota_begin(uint32_t size, uint32_t crc, char *m, size_t max) { (void)size; (void)crc; snprintf(m, max, "Not simulated."); return 409; }
bool ota_part_wanted(uint32_t n) { (void)n; return false; }
int ota_part(uint32_t o, const uint8_t *d, uint32_t n, uint32_t crc, char *m, size_t max) { (void)o; (void)d; (void)n; return ota_begin(0, crc, m, max); }
int ota_finish(char *m, size_t max) { return ota_begin(0, 0, m, max); }
void ota_cancel(const char *why) { (void)why; }
int ota_half(void) { return 0; }
uint32_t ota_crc32(uint32_t crc, const uint8_t *p, uint32_t n) { return file_crc32(crc, p, n); }

// ---- one field: core 0 ----
static uint32_t pic_bits;
static int pic_count, field_kind;
static bool sync_gone, cc_locked, new_text;
static uint64_t t_field, t_cc_ok, t_painted, t_second;
static int cc_good;                  // fields A in a row with accepted bytes while CC is searched for
static status_t second;              // the counters of the status line for the second in progress
static char cc_row[2][128];          // the CC text on the TV
static int cc_count;
static uint8_t prev_caps;

bool web_cc_found(void) { return cc_locked; }

static void core0_field(void) {
    deck_field_t d;
    int kind = field_kind;
    field_kind = !field_kind;
    deck_field(now_us, kind, &d);
    if (d.sync) {
        field_t field;
        uint64_t vbi_t = now_us, now = now_us;
        memset(&field, 0, sizeof field);
        t_field = now_us; sync_gone = false;
        field.t_us = vbi_t; field.kind = (uint8_t)kind;
        memset(field.cls, CLASS_EMPTY, sizeof field.cls);
        if (d.disc_picture) {
            field.cls[8] = CLASS_OTHER; field.cls[9] = kind ? CLASS_WHITE : CLASS_OTHER;
            if (kind == 0) field.cls[10] = CLASS_CC;
            memset(field.light, 40, sizeof field.light);
        } else if (strcmp(deck_state_name(), "scan") && strcmp(deck_state_name(), "end")) {   // the player's own picture is noisy there
            for (int l = 4; l < VBI_LINES; l++) field.cls[l] = l % 2 ? CLASS_CC : CLASS_OTHER;
            memset(field.light, 20, sizeof field.light);
        }
        // Line 21, field A. The samples and the search for the line are not simulated, only its bytes: CC is found after
        // three good fields and lost after CC_GONE_US without, as in line21.c.
        if (kind == 0) {
            uint8_t b1 = d.b1, b2 = d.b2;
            bool good = d.cc_line && __builtin_parity(b1) && __builtin_parity(b2);
            if (!cc_locked) {
                cc_good = good ? cc_good + 1 : 0;
                if (cc_good >= SEARCH_LOOPS) { cc_locked = true; cc_good = 0; t_cc_ok = now; sim_printf("CC found: line 21 in field A\n"); }
            } else {
                second.visits++;
                if (d.cc_line) { second.runin++; field.cc = 1; } else cc_dropped();
                if (good) { second.ok++; field.cc = 2; t_cc_ok = now; } else if (d.cc_line) second.par++;
                if (d.cc_line && cc_feed(b1, b2)) new_text = true;
            }
        }
        if (cc_locked && now - t_cc_ok > CC_GONE_US) { cc_locked = false; cc_reset(); new_text = true; sim_printf("CC lost: searching again\n"); }
        #include "line21_picture.h"
        field.disc_picture = pic_state;
        field.cc_line = cc_locked ? 10 : -1;
        if (disc_log_on) queue_try_add(&disc_log_queue, &field);
        if (kind) second.count_b++; else second.count_a++;
    }
    #include "line21_nosync.h"
    if (settings.caps != prev_caps) { prev_caps = settings.caps; new_text = true; }
    if (new_text && now_us - t_painted > 100000) {
        new_text = false; t_painted = now_us;
        cc_count = cc_text(cc_row, settings.caps);
        player_cc((const char (*)[128])cc_row, cc_count, cc_damaged());
    }
}

// ---- core 1's loop, three times a field ----
static void core1_loop(void) {
    static uint64_t t_changed;
    player_tick(); menu_tick(); selftest_tick(); disc_log_tick();
    if (now_us - t_second >= 1000000u) {
        t_second = now_us;
        second.hz = 59.94f; second.lines = 262.5f; second.pic = pic_state; second.cc_locked = cc_locked;
        second.cc_line = 21; second.cc_field = 'A';
        if (t_field && now_us - t_field < SYNC_GONE_US) { sync_check(&second); cc_status_update(&second); }
        memset(&second, 0, sizeof second);
    }
    if (settings_changed && (!menu_is_open() || menu_idle_ms() > 10000) && !menu_learn_running() && !menu_position_running()) {
        if (!t_changed) t_changed = now_us;
        else if (now_us - t_changed > 3000000u) { settings_save(); t_changed = 0; }
    }
    if (msg_count && now_us >= msg_end) msg_count = 0;
    (void)dot_shown();
}

static void step(void) {             // one field
    static int n;
    core0_field();
    for (int i = 0; i < 3; i++) { now_us += SIM_FIELD_US / 3; core1_loop(); }
    if (++n % 2 == 0) sim_net();
}

// ---- the TV: the streams that GP0-GP9 would send, made into a picture ----
#define TV_W 720
#define TV_H 480
static bool tv_picture(const char *file) {
    static uint32_t stream[MAX_WORDS];
    static uint8_t im[TV_H][TV_W][3];
    for (int y = 0; y < TV_H; y++) for (int x = 0; x < TV_W; x++) {   // a test pattern for the film, blue for the player's own
        int v = 40 + y / 8 + ((x / 60 + y / 60) & 1) * 18;
        im[y][x][0] = (uint8_t)(pic_state ? v * 6 / 10 : 0);
        im[y][x][1] = (uint8_t)(pic_state ? v * 8 / 10 : 0);
        im[y][x][2] = (uint8_t)(!t_field || sync_gone ? 0 : pic_state ? v * 12 / 10 : 170);
    }
    if (t_field && !sync_gone) {
        // the same order as in core1_main
        char r1[128], r2[128], row[2][128], clock[24] = "";
        const char *rows[2] = { row[0], row[1] };
        int ts = font_index(settings.ts, settings.text_size == 1), line = settings.line, pages, st = selftest_view(r1, r2);
        if (st == 2) { draw_test_image(); line = SETTINGS_LINE_DEFAULT; }
        else if (st == 1) {
            int sp = selftest_step();
            if (sp >= 0) draw_menu_pages(0, r1, r2, sp, selftest_steps()); else draw_menu(0, r1, r2);
            line = SETTINGS_LINE_DEFAULT;
        } else if (menu_rows(r1, r2)) {
            int page = menu_page(&pages);
            draw_menu_pages(menu_shows_font() ? ts : 0, r1, r2, page, pages);
            if (!menu_shows_position()) line = SETTINGS_LINE_DEFAULT;
        } else if (msg_count) { draw_menu(0, msg[0], msg_count > 1 ? msg[1] : NULL); line = SETTINGS_LINE_DEFAULT; }
        else {
            int n = player_text(row);
            if (n == TEXT_CC) { memcpy(row, cc_row, sizeof row); n = cc_count; }
            else if (n > 0) n = text_wrap(ts, row, n);
            if (n < 0 || menu_subtitles_hidden() || player_subtitles_hidden()) n = 0;
            draw_rows(ts, rows, n, settings.black);
        }
        int dot = dot_shown(), light = 15;
        bool clock_on = clock_wanted(), corner = clock_on || dot != DOT_NONE;
        if (corner) {
            light = menu_is_open() ? player_clock_text(clock, sizeof clock) : player_corner_text(clock, sizeof clock);
            if (!clock_on) clock[0] = 0;
            draw_corner(clock, light, settings.black, dot);
        }
        while (!text_step(NULL)) {}
        for (int f = 0; f < 2; f++) {
            field_build_t b;
            const uint32_t delay = 1816;                             // TEXT_DELAY: the picture's left edge on the TV
            field_build_begin(&b, stream, f, line, delay, settings.interlace, settings.yellow, corner);
            field_build_step(&b, NULL);
            int y = 2 * -10 + f;                                     // the TV shows from about line 10 of what Line21 counts
            for (uint32_t p = 0; p + 2 < b.n; y += 2) {
                uint32_t x0 = 72 + (stream[p] - delay) / PX_CYCLES, n = (stream[p + 1] + 1) * 3;
                p += 2;
                for (uint32_t i = 0; i < n; i++) {
                    uint32_t v = stream[p + i / 3] >> (10 * (i % 3)), x = x0 + i;
                    if (!(v & FB) || x >= TV_W || y < 0 || y >= TV_H) continue;
                    for (int k = 0; k < 3; k++) im[y][x][k] = (uint8_t)(((v >> (3 * k)) & 7) * 255 / 7);
                }
                p += n / 3;
            }
        }
    }
    FILE *o = fopen(file, "wb");
    if (!o) return false;
    fprintf(o, "P6 %d %d 255\n", TV_W, TV_H);
    bool ok = fwrite(im, 1, sizeof im, o) == sizeof im;
    return fclose(o) == 0 && ok;
}

// ---- commands ----
static bool flash_file(const char *name, bool save) {
    FILE *f = fopen(name, save ? "wb" : "rb");
    if (!f) return false;
    size_t n = save ? fwrite(sim_flash, 1, SIM_FLASH_SIZE, f) : fread(sim_flash, 1, SIM_FLASH_SIZE, f);
    return fclose(f) == 0 && n == SIM_FLASH_SIZE;
}

static void state_json(void) {
    static const char *const modes[] = { "stopped", "running", "paused" };
    player_info_t i;
    static player_sides_t sd;
    player_get_info(&i);
    int n = i.source >= 0 ? player_sides(i.source, &sd) : 0;
    printf("@{\"t\":%.3f,\"deck\":\"%s\",\"side\":%d,\"film\":%.0f,\"picture\":%s,\"source\":%d,\"clock\":%lu,\"mode\":\"%s\",\"sync\":\"%s\","
           "\"cc\":\"%s\",\"ask\":%s,\"fingerprint\":%d,\"starts\":[", (double)now_us / 1e6, deck_state_name(), deck_side(), deck_film_ms(),
           pic_state ? "true" : "false", i.source, (unsigned long)i.clock_ms, modes[i.mode], player_magic_mode(), web_cc_state(),
           player_side_ask() ? "true" : "false", player_fp_count());
    for (int k = 0; k < n; k++) printf("%s%ld", k ? "," : "", (long)sd.s[k].start);
    printf("]}\n");
}

static void json_text(const char *s) {
    putchar('"');
    for (; *s; s++) { if (*s == '"' || *s == '\\') putchar('\\'); if ((unsigned char)*s >= 32) putchar(*s); }
    putchar('"');
}

// What a person sees: the TV in words and the player's display. Nothing about what Line21 thinks.
static void look_json(void) {
    static const char *const dots[] = { "none", "yellow", "red", "green", "pause" };
    char r1[128], r2[128], row[2][128];
    int n = 0;
    bool on = t_field && !sync_gone, box = on && (selftest_view(r1, r2) || menu_rows(r1, r2) || msg_count);   // a menu or message covers the subtitles
    if (on && !box) {
        n = player_text(row);
        if (n == TEXT_CC) { memcpy(row, cc_row, sizeof row); n = cc_count; }
        if (n < 0 || menu_subtitles_hidden() || player_subtitles_hidden()) n = 0;
    }
    printf("@{\"t\":%.3f,\"tv\":", (double)now_us / 1e6);
    json_text(on ? deck_shows() : "nothing");
    printf(",\"box\":%s,\"dot\":\"%s\",\"subtitle\":[", box ? "true" : "false", dots[on ? dot_shown() : 0]);
    for (int i = 0; i < n; i++) { if (i) putchar(','); json_text(row[i]); }
    printf("]}\n");
}

static bool set_value(const char *name, double lo, double hi) {
    static const struct { const char *name; range_t *v; } s[] = {
        { "start", &deck_start_s }, { "search", &deck_search_s }, { "tail", &deck_tail_s }, { "overlap", &deck_overlap_s }, { "offsync", &deck_off_sync_s },
        { "press", &deck_press_s }, { "stop", &deck_stop_s }, { "resume", &deck_resume_s }, { "skip", &deck_skip_s },
        { "step", &deck_step_ms }, { "begin", &deck_begin_ms }, { "scanspeed", &deck_scan_speed }, { "cav", &deck_cav },
        { "ccbad", &deck_cc_bad }, { "cclost", &deck_cc_lost } };
    for (size_t i = 0; i < sizeof s / sizeof *s; i++) if (!strcmp(name, s[i].name)) { *s[i].v = (range_t){ lo, hi }; return true; }
    if (!strcmp(name, "seed")) { deck_seed((uint32_t)lo); return true; }
    return false;
}

static double speed;                 // how fast time goes by itself between commands: 0 = it stands still, 1 = as in life

static bool command(char *l) {
    char name[32] = "", arg[256] = "", word[32] = "";
    double v = 0;
    if (sscanf(l, "%31s %255[^\n]", name, arg) < 1) return true;
    v = atof(arg);
    if (!strcmp(name, "quit")) exit(0);
    if (!strcmp(name, "state")) { state_json(); return true; }
    if (!strcmp(name, "look")) { look_json(); return true; }
    bool ok = true;
    if (!strcmp(name, "run")) { for (uint64_t end = now_us + (uint64_t)(v * 1e6); now_us < end; ) step(); }
    else if (!strcmp(name, "speed")) speed = v;
    else if (!strcmp(name, "disc")) ok = deck_load(arg);
    else if (!strcmp(name, "sides")) ok = deck_sides(arg);
    else if (!strcmp(name, "set")) {
        double hi = 0;
        int k = sscanf(arg, "%31s %lf %lf", word, &v, &hi);
        ok = k >= 2 && set_value(word, v, k == 3 ? hi : v);
    }
    else if (!strcmp(name, "flash")) ok = flash_file(arg, true);
    else if (!strcmp(name, "tv")) ok = tv_picture(arg);
    else if (!strcmp(name, "source")) player_choose((int)v);
    else if (!strcmp(name, "key")) menu_button((int)v);
    else ok = deck_command(name, v);
    printf("@%s\n", ok ? "ok" : "no");
    return ok;
}

static double wall(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }

int main(int argc, char **argv) {
    static char in[4096];
    size_t n = 0;
    memset(sim_flash, 0xFF, SIM_FLASH_SIZE);
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--flash") && !flash_file(argv[i + 1], false)) { fprintf(stderr, "cannot read %s\n", argv[i + 1]); return 2; }
        if (!strcmp(argv[i], "--port")) sim_port = atoi(argv[i + 1]);
        if (!strcmp(argv[i], "--seed")) sim_seed((uint32_t)atoi(argv[i + 1]));
    }
    // the same order as in main and core1_main
    settings_load();
    files_init();
    settings_allow_writes();
    settings_first_copy();
    files_allow_writes();
    prev_caps = settings.caps;
    disc_log_init();
    player_start_with_choice();
    web_start();
    printf("@{\"port\":%d,\"pin\":\"%s\"}\n", sim_port, settings.web_code);
    fflush(stdout);
    fcntl(0, F_SETFL, O_NONBLOCK);
    double last = wall(), owed = 0;
    while (true) {
        ssize_t r = read(0, in + n, sizeof in - 1 - n);
        if (r == 0) return 0;
        if (r > 0) n += (size_t)r;
        in[n] = 0;
        char *e;
        while ((e = strchr(in, '\n'))) {
            *e = 0;
            command(in);
            n -= (size_t)(e + 1 - in);
            memmove(in, e + 1, n + 1);
            last = wall();
        }
        double t = wall();
        owed += (t - last) * speed * 1e6; last = t;
        for (; owed >= SIM_FIELD_US; owed -= SIM_FIELD_US) step();
        sim_net();
        fflush(stdout);
        sim_net_wait(speed > 0 ? 5 : 200);
    }
}
