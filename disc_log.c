// The Line21 log. See disc_log.h. Runs on core 1.
//
// The file starts with a report (# lines: version, settings without the PIN code or the Wi-Fi
// password, memory, CC, Magic Sync, the fingerprint and the files). Everything printed to the Serial Monitor while the
// log runs is written to it too, with the log's time first (the full status line only once a minute; the S line has the
// RV numbers every second). The log stops by itself when no file slot is left for the next part.
//
// The log's lines (time in seconds from start):
//   12.34 S F60 CC30 L23,45,12 A:F12345,F12345,- B:...   summary every second: fields/s, CC byte pairs OK/s,
//                                                         share of light on line 60/140/220, code or kind
//                                                         on line 16, 17 and 18 in field A and B
//   12.34 LINE 16A B       the line's kind has changed (stable for three fields): - empty, V white, B biphase, C CC, ? other
//   12.34 CODE 17A 88FFFF leadin  new code on the line (counters such as frame numbers are only logged when the kind changes)
//   12.34 CC found 21A / CC lost
//   12.34 SYNC off / SYNC on
//   12.34 MARK 3 Play      your mark
//   12.34 PIC on / PIC off         the disc picture appeared or disappeared
//   12.34 CLOCK reset             the box itself (most of its events are Serial Monitor rows, e.g. Clock: ...)
// The summary also has D1/D0 (disc picture) and K0:12:34.5g (the clock: g running, p paused, s stopped).
// It ends with the RV numbers from the status line (see header()).
#include <stdio.h>
#include <string.h>
#include "version.h"
#include "pico/stdlib.h"
#include "pico/stdio/driver.h"
#include "hardware/sync.h"
#include "disc_log.h"
#include "biphase.h"
#include "files.h"
#include "srt.h"
#include "player.h"
#include "settings.h"
#include "menu.h"
#include "text.h"
#include "web.h"

#define QUEUE_SIZE     48
#define STABLE_FIELDS    3          // this many fields in a row before a new kind is logged
#define SYNC_GONE_US  200000     // no fields for this long = no sync
#define MARGIN       400        // bytes left when a part is saved

queue_t disc_log_queue;
volatile bool disc_log_on = false;

// Defined in line21.c
void show_message(const char *r1, const char *r2, int seconds);

static uint32_t len;
static uint64_t t0;
static int part, mark_nr;
static uint32_t start_seq;                   // the log's own parts (written from here on) are never deleted for it
static char latest_file[64];

// State per field type and line
static char     cls_stable[2][VBI_LINES], cls_new[2][VBI_LINES];
static uint8_t  cls_count[2][VBI_LINES];
static uint32_t code_log[2][VBI_LINES], code_new[2][VBI_LINES];
static bool     code_valid[2][VBI_LINES];
static uint8_t  code_count[2][VBI_LINES];
static int8_t   cc_prev;
static uint64_t t_latest_field, t_summary, t_prev_summary;
static int8_t   pic_prev;
static bool     in_sync;
static uint32_t fields_s, cc_ok_s;
static field_t   newest[2];
static bool     has_latest[2];

// ---- The Serial Monitor in the log ----
// A stdio driver beside USB copies what is printed into a ring; core 1 moves whole lines from the ring into the log.
// Producers on both cores take a spin lock (without shutting off interrupts, so core 0's field start is never held up);
// nothing is taken from an interrupt handler. When the ring is full the text is dropped and counted.
#define MIRROR_SIZE   1024u
#define MIRROR_WAIT_US 500000u    // a line without its end is written as it is after this long
static char mirror[MIRROR_SIZE];
static volatile uint32_t m_head, m_tail;          // bytes put in and taken out (they only grow)
static volatile uint32_t m_lost;                  // bytes dropped because the ring was full
static volatile bool quiet_core1;
static spin_lock_t *m_lock;

static void mirror_out(const char *buf, int n) {
    if (!disc_log_on || n <= 0 || __get_current_exception()) return;
    if (quiet_core1 && get_core_num() == 1) return;
    spin_lock_unsafe_blocking(m_lock);
    uint32_t h = m_head;
    if ((uint32_t)n > MIRROR_SIZE - (h - m_tail)) m_lost += (uint32_t)n;
    else {
        for (int i = 0; i < n; i++) mirror[(h + (uint32_t)i) % MIRROR_SIZE] = buf[i];
        __dmb();
        m_head = h + (uint32_t)n;
    }
    spin_unlock_unsafe(m_lock);
}

static stdio_driver_t mirror_driver = { .out_chars = mirror_out };

void disc_log_quiet(bool quiet) { quiet_core1 = quiet; }

static void time_text(char *dst, size_t n, uint64_t t_us) {
    uint64_t ms = t_us > t0 ? (t_us - t0) / 1000 : 0;
    snprintf(dst, n, "%lu.%02lu", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000) / 10);
}

static void save_part(bool last);

// Room for a row of n bytes and its line end; a new part first if this one is full. False if the log has stopped.
static bool room_for(size_t n) {
    if (buffer_owner != BUFFER_DISC_LOG) return false;
    if (len + n + MARGIN > BUFFER_MAX) {
        save_part(false);
        if (buffer_owner != BUFFER_DISC_LOG) return false;
    }
    return len + n + 1 <= BUFFER_MAX;
}

static void write_chr(const char *row) {
    size_t n = strlen(row);
    if (!room_for(n)) return;
    memcpy(shared_buffer + len, row, n);
    len += (uint32_t)n;
    shared_buffer[len++] = '\n';
}

// Whole lines from the ring into the log (at most 8 per call). A control character becomes a space; '\r' is dropped.
static void mirror_drain(void) {
    static uint64_t t_partial;
    static uint32_t partial_at = 0xFFFFFFFFu;
    if (m_lost) {
        spin_lock_unsafe_blocking(m_lock);
        uint32_t lost = m_lost;
        m_lost = 0;
        spin_unlock_unsafe(m_lock);
        char row[112], t[16];
        time_text(t, sizeof t, time_us_64());
        snprintf(row, sizeof row, "%s (%lu bytes of Serial Monitor text not logged: too much at once)", t, (unsigned long)lost);
        write_chr(row);
    }
    for (int k = 0; k < 8 && disc_log_on; k++) {
        uint32_t tail = m_tail, avail = m_head - tail;
        __dmb();
        if (avail == 0) return;
        uint32_t n = 0;
        while (n < avail && mirror[(tail + n) % MIRROR_SIZE] != '\n') n++;
        bool whole = n < avail;
        if (!whole) {                                   // the end of the line has not come yet
            uint64_t now = time_us_64();
            if (partial_at != tail) { partial_at = tail; t_partial = now; }
            if (avail < MIRROR_SIZE / 2 && now - t_partial < MIRROR_WAIT_US) return;
        }
        char t[16];
        time_text(t, sizeof t, time_us_64());
        size_t tn = strlen(t);
        if (room_for(tn + 1 + n)) {
            memcpy(shared_buffer + len, t, tn);
            len += (uint32_t)tn;
            shared_buffer[len++] = ' ';
            for (uint32_t i = 0; i < n; i++) {
                char c = mirror[(tail + i) % MIRROR_SIZE];
                if (c == '\r') continue;
                shared_buffer[len++] = (uint8_t)((unsigned char)c < 0x20 ? ' ' : c);
            }
            shared_buffer[len++] = '\n';
        }
        __dmb();
        m_tail = tail + n + (whole ? 1u : 0u);
    }
}

static void event(uint64_t t_us, const char *fmt, const char *a, const char *b) {
    char row[160], t[16];
    time_text(t, sizeof t, t_us);
    int n = snprintf(row, sizeof row, "%s ", t);
    snprintf(row + n, sizeof row - n, fmt, a, b);
    write_chr(row);
}

static void header(void) {
    char row[160];
    snprintf(row, sizeof row, "# Line21 log, part %d, Line21 " LINE21_VERSION, part); write_chr(row);
    write_chr("# Time in seconds from the start of the log. The log's own rows start with S, LINE, CODE, CC found/lost, SYNC,");
    write_chr("# PIC, MARK, CLOCK, WEB, CONT or STOP; the other rows are what the Serial Monitor showed.");
    write_chr("# S = summary every second: F fields/s, CC byte pairs OK/s, L share of light (%) on line 60/140/220,");
    write_chr("#     A: and B: code or kind on line 16, 17, 18 in field A and B (left out when all are empty), D disc picture, K clock,");
    write_chr("#     then the status line's latest second: V fields/s,lines per field  B broad pulses  G glitches");
    write_chr("#     E line errors down,up  U unsynced lines  CC state,read OK,failed (or W weak rounds,rounds)  H run-in high %");
    write_chr("#     P fields with a measured field order,flywheel restarts,switches,pauses bridged  Q equalizing,vertical sync pulses in the latest field");
    write_chr("#     O GP11 (LM1881 odd/even, Rev B) agreed,disagreed with the measurement,fields it changed,trusted 0/1,mid-field reads matching");
    write_chr("# LINE = the line's kind: - empty, V white, B biphase, C CC, ? other. CODE = new Philips code (hex).");
    write_chr("# Lines 11-21 are sampled in both fields; the numbering in field B is assumed.");
    write_chr("# The full status line (Fields/s: ...) comes once a minute, its max figures the highest of that minute;");
    write_chr("# MEMORY lines when the lowest level or a highest use changes.");
}

static const char *yes_no(bool b) { return b ? "yes" : "no"; }

// The report at the start of the log. Never the PIN code,
// the Wi-Fi password or the network's name.
static void report(void) {
    char row[256], a[40], b[40];
    write_chr("# Report");
    if (file_local_time(a, sizeof a)) snprintf(row, sizeof row, "#   Started %s (the time from the web page)", a);
    else snprintf(row, sizeof row, "#   Started (date and time unknown: the web page sends them when it is open)");
    write_chr(row);
    uint32_t up = (uint32_t)(time_us_64() / 1000000u);
    snprintf(row, sizeof row, "#   Running %lu h %02lu min since power on. Memory %lu kB free, lowest %lu kB",
             (unsigned long)(up / 3600u), (unsigned long)(up / 60u % 60u),
             (unsigned long)(mem_free_now() / 1024u), (unsigned long)(mem_lowest() / 1024u));
    write_chr(row);
    player_info_t i;
    player_get_info(&i);
    static const char *const modes[] = { "stopped", "playing", "paused" };
    uint32_t ms = i.clock_ms;
    snprintf(row, sizeof row, "#   Subtitles: %s, %s, clock %lu:%02lu:%02lu, moved %+ld ms, auto start %s, hidden %s, clock on screen %s",
             player_source_name(), modes[i.mode], (unsigned long)(ms / 3600000u), (unsigned long)(ms / 60000u % 60u),
             (unsigned long)(ms / 1000u % 60u), (long)i.adjust_ms, yes_no(i.automatic), yes_no(menu_subtitles_hidden()),
             yes_no(settings.clock_visible));
    write_chr(row);
    uint32_t ok, err; int high;
    web_cc_numbers(&ok, &err, &high);
    if (high >= 0) snprintf(a, sizeof a, "%d %%", high); else snprintf(a, sizeof a, "not measured");
    snprintf(row, sizeof row, "#   Disc picture %s, CC %s (%lu read OK/s, %lu failed/s, run-in high %s), picture sync unstable %d of 10 s",
             yes_no(i.disc_picture), web_cc_state(), (unsigned long)ok, (unsigned long)err, a, web_sync_unstable());
    write_chr(row);
    player_magic_info_t m;
    player_magic_get(&m);
    if (m.score_valid) snprintf(a, sizeof a, "%.1f", (double)m.score); else snprintf(a, sizeof a, "-");
    snprintf(b, sizeof b, "%s%s", strstr(m.rate_text, "speed") ? "" : "speed ", m.rate_text);   // "normal speed", "speed +0.12 %"
    snprintf(row, sizeof row, "#   Magic Sync %s: %s, %d of %d captions, score %s, %s, locked by %s",
             player_magic_choice_name(settings.magic_choice), player_magic_mode(), m.n, m.needed, a, b,
             m.lock_how ? m.lock_how : "-");
    write_chr(row);
    player_fp_info_t f;
    player_fp_get(&f);
    if (f.step_ok) snprintf(a, sizeof a, "%+ld ms", (long)f.step_ms); else snprintf(a, sizeof a, "not learned");
    if (f.file) snprintf(row, sizeof row, "#   Fingerprint: %d captions (%d saved, room for %d), %d side starts, step after a pause %s",
                         f.in_memory, f.saved, f.max, f.n_starts, a);
    else snprintf(row, sizeof row, "#   Fingerprint: no file chosen");
    write_chr(row);
    const char *addr = web_address();
    snprintf(row, sizeof row, "#   Look: line %d, font %s %s, %s, %s, %s, %s, sideways %+d steps. Remote: %d of %d buttons. Wi-Fi: %s%s",
             settings.line, font_name(settings.ts), settings.text_size == 1 ? "Small" : "Normal", settings.yellow ? "yellow" : "white",
             settings.black ? "black box" : "outline", settings.interlace ? "interlace" : "line doubling",
             settings.caps ? "caps kept" : "caps to normal case", settings_h_steps(), settings_button_count(), BUTTON_COUNT,
             addr[0] ? "connected, " : "not connected", addr);
    write_chr(row);
    snprintf(row, sizeof row, "#   Files: %d, %lu of %lu kB used", file_count(), (unsigned long)(file_used() / 1024u),
             (unsigned long)(file_total() / 1024u));
    write_chr(row);
    for (int s = 0; s < FILE_SLOTS; s++) {
        const file_header_t *h = file_header(s);
        if (!h) continue;
        const uint32_t *ft; const uint16_t *fs;
        int32_t st[FILE_STARTS_MAX];
        snprintf(b, sizeof b, "%s", srt_encoding_name((srt_encoding_t)h->encoding));
        snprintf(row, sizeof row, "#     %d: %.64s, %lu captions, %s, %lu B, fingerprint %d, side starts %d", s + 1, h->name,
                 (unsigned long)h->captions, b, (unsigned long)h->length, file_fp(s, &ft, &fs), file_fp_starts(s, st, FILE_STARTS_MAX));
        write_chr(row);
    }
    uint32_t secs = 0, now_s = (uint32_t)(time_us_64() / 1000000u);
    int count = player_magic_event(-1, &secs, a, sizeof a);
    if (count) write_chr("#   Magic Sync events (newest last):");
    for (int e = 0; e < count; e++) {
        char text[100];
        player_magic_event(e, &secs, text, sizeof text);
        snprintf(row, sizeof row, "#     %lu s ago: %s", (unsigned long)(now_s - secs), text);
        write_chr(row);
    }
}

static void reset_state(void) {
    memset(cls_stable, 0, sizeof cls_stable);
    memset(cls_count, 0, sizeof cls_count);
    memset(code_valid, 0, sizeof code_valid);
    memset(code_count, 0, sizeof code_count);
    cc_prev = -2;
    pic_prev = -1;
    has_latest[0] = has_latest[1] = false;
    fields_s = cc_ok_s = 0;
}

static void save_part(bool last) {
    char name[48];
    file_new_name(name, sizeof name, "line21-log", ".txt");
    srt_info_t info;
    memset(&info, 0, sizeof info);
    info.encoding = SRT_UTF8;
    file_keep(0, false);                               // the space kept for this part is used now
    // The space was kept since the part began; only a fingerprint (which comes first) may have taken it: then the oldest
    // logs from before this log make room
    int r = -3;
    for (int k = 0; k < 2 && r == -3; k++) {
        int slot = file_free();
        r = slot < 0 ? -3 : file_save(slot, name, shared_buffer, len, &info);
        if (r == -3 && (k || !file_make_room(len, false, start_seq))) break;
    }
    if (r != 0) {
        printf("Line21 log: could not be saved (%s)\n", r == -3 ? "not enough space" : "write error");
        show_message("Log not saved", r == -3 ? "Not enough space" : "Flash write error", 6);
        disc_log_on = false;
        buffer_give(BUFFER_DISC_LOG);
        len = 0;
        return;
    }
    snprintf(latest_file, sizeof latest_file, "%s", name);
    printf("Line21 log: saved as %s, %lu bytes\n", name, (unsigned long)len);
    len = 0;
    // No space for the next part: the log ends. The oldest logs from before make room first
    if (!last && !file_make_room(BUFFER_MAX, false, start_seq)) {
        disc_log_on = false;
        buffer_give(BUFFER_DISC_LOG);
        printf("Line21 log: stopped, not enough space for the next part\n");
        show_message("Log stopped", "Not enough space", 6);
        return;
    }
    if (!last) {
        file_keep(BUFFER_MAX, false);                  // kept for the next part from now on
        part++;
        header();
        // The flash write paused core 0: empty the queue and start over with stable kinds
        field_t f;
        while (queue_try_remove(&disc_log_queue, &f)) {}
        reset_state();
        t_latest_field = time_us_64();
        event(t_latest_field, "CONT from %s%s", name, "");
    }
}

void disc_log_init(void) {
    queue_init(&disc_log_queue, sizeof(field_t), QUEUE_SIZE);
    m_lock = spin_lock_init(spin_lock_claim_unused(true));
    stdio_set_driver_enabled(&mirror_driver, true);
}

bool disc_log_start(void) {
    if (disc_log_on) return true;
    if (buffer_owner != BUFFER_FREE) {
        printf("Line21 log: the buffer is in use (CC recording or firmware update)\n");
        return false;
    }
    // Space for a whole part. The oldest logs make room for it, and it is kept for the log
    start_seq = file_seq_now();
    if (!file_make_room(BUFFER_MAX, false, start_seq)) {
        printf("Line21 log: not enough space\n");
        show_message("Log not started", "Not enough space", 5);
        return false;
    }
    if (!buffer_take(BUFFER_DISC_LOG)) return false;
    file_keep(BUFFER_MAX, false);
    len = 0; part = 1; mark_nr = 0;
    t0 = time_us_64();
    reset_state();
    in_sync = true;
    t_latest_field = t_summary = t_prev_summary = t0;
    header();
    report();
    field_t f;
    while (queue_try_remove(&disc_log_queue, &f)) {}
    m_tail = m_head;                                    // nothing older than the start
    m_lost = 0;
    disc_log_on = true;
    printf("Line21 log: started\n");
    return true;
}

void disc_log_stop(void) {
    if (!disc_log_on) return;
    mirror_drain();                                     // what was printed before the stop
    if (!disc_log_on) return;                           // it stopped by itself just now (no slot): the parts are saved
    disc_log_on = false;
    event(time_us_64(), "STOP%s%s", "", "");
    save_part(true);
    file_keep(0, false);
    buffer_give(BUFFER_DISC_LOG);
}

void disc_log_note(const char *text) {
    if (!disc_log_on) return;
    event(time_us_64(), "%s%s", text, "");
}

void disc_log_mark(const char *text) {
    if (!disc_log_on) return;
    char clean[64], nr[12];
    size_t j = 0;
    for (size_t i = 0; text && text[i] && j + 1 < sizeof clean; i++)
        clean[j++] = (text[i] == '\n' || text[i] == '\r') ? ' ' : text[i];
    clean[j] = 0;
    snprintf(nr, sizeof nr, "%d", ++mark_nr);
    event(time_us_64(), "MARK %s %s", nr, clean);
    disc_log_quiet(true);                               // already in the log as MARK
    printf("Line21 log: mark %s %s\n", nr, clean);
    disc_log_quiet(false);
}

static void line_name(char *dst, size_t n, int l, int kind) {
    snprintf(dst, n, "%d%c", VBI_FIRST + l, 'A' + kind);
}

static void code_text(char *dst, size_t n, const field_t *f, int l) {
    if (f->cls[l] == CLASS_BIPHASE) snprintf(dst, n, "%06lX", (unsigned long)f->code[l]);
    else snprintf(dst, n, "%c", f->cls[l]);
}

static void summary(uint64_t t_us) {
    char row[320], t[16], k[3][2][10];
    time_text(t, sizeof t, t_us);
    const field_t *a = has_latest[0] ? &newest[0] : NULL, *b = has_latest[1] ? &newest[1] : NULL;
    const field_t *f = b ? b : a;
    for (int i = 0; i < 3; i++) {
        if (a) code_text(k[i][0], sizeof k[i][0], a, 5 + i); else strcpy(k[i][0], "x");
        if (b) code_text(k[i][1], sizeof k[i][1], b, 5 + i); else strcpy(k[i][1], "x");
    }
    // Fields and CC per second are scaled to a whole second, even if the summary came late
    uint64_t window = t_us > t_prev_summary ? t_us - t_prev_summary : 1000000;
    if (window < 500000) window = 1000000;
    t_prev_summary = t_us;
    uint32_t fs = (uint32_t)((fields_s * 1000000ull + window / 2) / window);
    uint32_t cs = (uint32_t)((cc_ok_s * 1000000ull + window / 2) / window);
    player_info_t s;
    player_get_info(&s);
    uint32_t ms = s.clock_ms;
    char kc[24];
    snprintf(kc, sizeof kc, "%lu:%02lu:%02lu.%lu%c", (unsigned long)(ms / 3600000u), (unsigned long)(ms / 60000u % 60u),
             (unsigned long)(ms / 1000u % 60u), (unsigned long)(ms / 100u % 10u),
             s.mode == CLOCK_RUNS ? 'g' : s.mode == CLOCK_PAUSE ? 'p' : 's');
    // The codes only when a line holds something (they stay for players and
    // discs that send frame numbers), and no free memory (the MEMORY lines and the status line have it)
    bool any = false;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 2; j++) if (strcmp(k[i][j], "-") != 0 && strcmp(k[i][j], "x") != 0) any = true;
    char codes[72] = "";
    if (any) snprintf(codes, sizeof codes, " A:%s,%s,%s B:%s,%s,%s", k[0][0], k[1][0], k[2][0], k[0][1], k[1][1], k[2][1]);
    snprintf(row, sizeof row, "%s S F%lu CC%lu L%d,%d,%d%s D%d K%s %s", t,
             (unsigned long)fs, (unsigned long)cs,
             f ? f->light[0] : 0, f ? f->light[1] : 0, f ? f->light[2] : 0,
             codes, s.disc_picture ? 1 : 0, kc, log_rv_text());
    write_chr(row);
    fields_s = cc_ok_s = 0;
    has_latest[0] = has_latest[1] = false;
}

static void receive(const field_t *f) {
    int kind = f->kind & 1;
    char ln[8], code_str[12];
    if (!in_sync) { in_sync = true; event(f->t_us, "SYNC on%s%s", "", ""); }
    t_latest_field = f->t_us;
    fields_s++;
    if (f->cc == 2) cc_ok_s++;

    for (int l = 0; l < VBI_LINES; l++) {
        // The line's kind
        char kc = f->cls[l];
        if (kc == cls_new[kind][l]) { if (cls_count[kind][l] < 255) cls_count[kind][l]++; }
        else { cls_new[kind][l] = kc; cls_count[kind][l] = 1; }
        if (cls_count[kind][l] == STABLE_FIELDS && cls_stable[kind][l] != kc) {
            cls_stable[kind][l] = kc;
            line_name(ln, sizeof ln, l, kind);
            char cls_str[2] = { kc, 0 };
            event(f->t_us, "LINE %s %s", ln, cls_str);
        }
        // The code: counters are logged when the kind changes, other codes when the code changes (equal in two fields)
        if (kc != CLASS_BIPHASE) continue;
        uint32_t k = f->code[l];
        uint32_t id = biphase_counter(k) ? 0x1000000u + (uint8_t)biphase_kind(k)[0] : k;   // counters: only the kind
        if (id == code_new[kind][l]) { if (code_count[kind][l] < 255) code_count[kind][l]++; }
        else { code_new[kind][l] = id; code_count[kind][l] = 1; }
        if (code_count[kind][l] == 2 && (!code_valid[kind][l] || code_log[kind][l] != id)) {
            code_log[kind][l] = id; code_valid[kind][l] = true;
            line_name(ln, sizeof ln, l, kind);
            snprintf(code_str, sizeof code_str, "%06lX", (unsigned long)k);
            char row[48];
            snprintf(row, sizeof row, "%s %s", code_str, biphase_kind(k));
            event(f->t_us, "CODE %s %s", ln, row);
        }
    }

    // The disc picture appeared or disappeared
    if (f->disc_picture != pic_prev) {
        if (pic_prev >= 0) event(f->t_us, f->disc_picture ? "PIC on%s%s" : "PIC off%s%s", "", "");
        pic_prev = (int8_t)f->disc_picture;
    }

    // CC locked or lost
    if (f->cc_line != cc_prev) {
        if (f->cc_line >= 0) {
            line_name(ln, sizeof ln, f->cc_line, f->cc_type);
            event(f->t_us, "CC found %s%s", ln, "");
        } else if (cc_prev >= 0) event(f->t_us, "CC lost%s%s", "", "");
        cc_prev = f->cc_line;
    }
    newest[kind] = *f;
    has_latest[kind] = true;
}

void disc_log_tick(void) {
    if (!disc_log_on) return;
    field_t f;
    int n = 0;
    while (n++ < 8 && disc_log_on && queue_try_remove(&disc_log_queue, &f)) receive(&f);
    if (!disc_log_on) return;
    // The Serial Monitor rows and the summary get the time now, so they wait until the fields before now
    // are written (otherwise a row could come before an earlier event)
    if (!queue_is_empty(&disc_log_queue)) return;
    mirror_drain();
    if (!disc_log_on) return;
    uint64_t now = time_us_64();
    if (in_sync && now - t_latest_field > SYNC_GONE_US) {
        in_sync = false;
        event(t_latest_field, "SYNC off%s%s", "", "");
    }
    if (now - t_summary >= 1000000) {
        // Whole seconds from start, even after a pause (then the missed seconds are skipped)
        t_summary += (now - t_summary) / 1000000 * 1000000;
        summary(t_summary);
    }
}

void disc_log_get_info(disc_log_info_t *i) {
    i->pa = disc_log_on;
    i->seconds = disc_log_on ? (uint32_t)((time_us_64() - t0) / 1000000) : 0;
    i->byte = len;
    i->max = BUFFER_MAX;
    i->part = part;
    i->marks = mark_nr;
    snprintf(i->latest_file, sizeof i->latest_file, "%s", latest_file);
}
