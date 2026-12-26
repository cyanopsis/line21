#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include "version.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/bootrom.h"    // reset_usb_boot for Firmware update mode
#include "pico/critical_section.h"
#include "pico/cyw43_arch.h"
#include "tusb.h"            // tud_mounted: a computer is connected
#include "lwip/netif.h"
#include "lwip/stats.h"
#include "lwip/memp.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/clocks.h"
#include "sync.pio.h"      // generated automatically from sync.pio
#include "text_line.pio.h"   // generated automatically from text_line.pio
#include "vbi.pio.h"       // generated automatically from vbi.pio
#include "text.h"
#include "ap.h"
#include "cc.h"
#include "web.h"
#include "files.h"
#include "player.h"
#include "ir.h"
#include "menu.h"
#include "settings.h"
#include "biphase.h"
#include "disc_log.h"
#include "selftest.h"
#include "ota.h"
#include "parity.h"   // Flywheel for the field parity
#include "fieldpin.h"   // the field order from the LM1881 (Rev B)
#include "led.h"     // The LED and the reset button
// Wi-Fi is set up on the TV or from a phone and saved in flash.

#define SYNC_PIN   10            // GP10: sync pulses from U1
#define CC_PIN     13            // GP13: data from U2 (the CC reader)
#define ODD_PIN    11            // GP11: the LM1881's odd/even output via transistor Q3 (Q2 on the test adapter), low in the odd field (Rev B; not connected on Rev A)
#define RGB_BASE   0             // GP0-GP8: RGB, GP9: fast blanking
#define RGB_COUNT  10
#define SYNC_HZ    10000000.0f   // the sync measurement's PIO clock 10 MHz
#define TEXT_HZ    150000000.0f  // the text row's PIO clock 150 MHz, the system clock undivided (pixel 80 ns = PX_CYCLES)
#define VBI_HZ     (16.0f * 503496.5f)   // VBI sampling: 2 cycles per sample = 0.248 us (8 samples per CC bit)

#define TEXT_DELAY  1816        // the text's left edge: 13.12 us after the line sync (6.7 ns per cycle, 151 of them in text_line.pio's disturbance guard).
                                // 1768 centers the canvas on the nominal active line; the 48 cycles more (0.32 us,
                                // 4 px) center the menu on a CRT.
// Position moves the whole canvas (subtitles, menu, messages, corner, Wi-Fi panel) sideways in
// steps of 4 px = 48 cycles, at most ± 24 px: the left edge stays after the back porch, 11.1 us after the line sync, and the last pixel of a full
// row ends at 61.0 us, 2.5 us before the next line sync that text_line.pio waits for.
static uint32_t text_delay(void) { return (uint32_t)(TEXT_DELAY + PX_CYCLES * H_STEP_PX * settings_h_steps()); }
#define VBI_DELAY  51          // line 21 (CC): sampling starts about 8.6 us after the line sync
#define VBI_EARLY    27          // lines 11-20: about 5.6 us, so that sampling is done before the next line sync
#define LIGHT_DELAY 74          // lines 60, 140, 220: about 11.5 us (the picture)
//  vbi.pio waits 9 extra cycles after each line sync (disturbance guard), hence 9 less above.
// The sync pulses (sync.pio): DMA to a ring buffer. One word per pulse: low loops << 16 | high loops.
#define SYNC_RING    256          // words (1 kB, 2^n); about 15 ms of pulses
#define SYNC_FAST    20           // cycles per pulse not counted in the loops (0.1 us per cycle; simulated)
#define SYNC_DISTURB   14           // cycles not counted when a disturbance is filtered out (median, simulated)
#define SYNC_LAG_US  1.3f         // the low time: the loops are counted only 1.3 us after the falling edge (simulated)
#define VBI_WORDS      (CC_SAMPLES / 32)            // 7 words per line
#define VBI_ROWS    (VBI_LINES + LIGHT_LINES)  // 14 lines per field

// CC is searched for on lines 11-21 in three fields of each type. A line is locked only if it gives accepted
// bytes in all three fields of its type (with a badly set CC threshold, noise can pass in two of three).
#define SEARCH_LOOPS     3
#define CC_GONE_US  2000000     // no accepted byte pairs for 2 s: CC is searched for again

// The disc picture: lines 19-20 have something (test signals from the disc, assumption) and lines 15-18
// have nothing resembling a CC run-in (the player's own picture is noisy there). The state changes when at least 24 of the
// latest 30 fields (0.5 s) say the same thing.
#define PIC_FIELDS    30
#define PIC_ON      24
#define PIC_OFF      6
#define SYNC_GONE_US 200000     // no fields for 0.2 s: no sync (player switched off)
#define PANEL_STOP_US 40000     // no field for 40 ms while the panel waits: core 0 stops the text in its loop


static PIO pio = pio0;
static uint sm_sync, sm_txt, off_txt, sm_vbi, off_vbi;
static PIO pio_sync;                          // The sync measurement in a PIO block of its own
static int dma_sync;
static uint32_t sync_ring[SYNC_RING] __attribute__((aligned(SYNC_RING * 4)));
static int vbi_first = 0;                    // The first line sampled in the field (later if the start was late)
static int dma_txt, dma_vbi, dma_cmd;
// When the text's DMA is done, a DMA channel of its own copies the sync ring's
// write address, without delay from the cores. The number of line syncs from the start of the stream until then shows whether
// the text's PIO has been one line off in the field (a missed or extra line sync gives a jump).
#define SNAP_EMPTY 0xFFFFFFFFu
static int dma_snap;
static volatile uint32_t snap_wa = SNAP_EMPTY;
static bool stream_active = false;              // a stream with text runs in this field
static const uint32_t *stream_p0;              // the stream from the beginning (before lines were skipped)
static uint32_t stream_n0, stream_wp;           // number of words, the ring's write position at the start
static int stream_ring, stream_low, stream_race, stream_type;   // late start: pulses in the ring, in the middle of a pulse; race
static uint32_t vbi_buf[VBI_ROWS][VBI_WORDS];   // samples for lines 11-21 and the three brightness lines
static uint32_t vbi_cmd[VBI_ROWS * 3];        // three words per line to vbi.pio: lines to skip, delay, samples - 1

// ---- Shared between the cores ----
// Core 0 handles sync, CC and keys. Core 1 draws the text and builds
// the field streams in the buffer that is not shown, so that the sync never waits.
// The appearance (font, color, position, interlace, black box) is in settings (settings.h)
// and is read by core 1 when it draws.
typedef struct {
    char row[2][128];
    int  count;
    uint8_t damaged;      // Something was lost in the CC text (the causes, CC_DAMAGE_*)
} request_t;

static request_t request;
static critical_section_t lock;
static volatile bool requested = false;     // new request from core 0
static volatile bool done = false;       // core 1 has built new streams in the back buffer
static volatile int front = 0;            // the buffer DMA reads
static uint32_t stream[2][2][MAX_WORDS];    // [buffer][field][word]
static uint32_t words_in_stream[2][2];

// Large panel (the keyboard). The panel borrows the whole stream (both buffers in sequence, 175 kB) with one
// buffer per field; while it is shown no subtitle is drawn (test 1: up to 132 lines per field fit).
// Core 1 builds, core 0 starts the fields. panel_state: 0 off (normal text), 1 the text stopped (stream is being
// overwritten), 2 the panel is shown.
#define PANEL_FIRST 70                     // the panel's first line in the field (the TV shows about 28-235, test 1)
static volatile int panel_state = 0;
static volatile bool panel_stopped = false;
static uint32_t *panel_ptr[2];
static uint32_t panel_words[2];

// ---- Messages on the TV and Wi-Fi (core 1) ----
static char msg[2][128];
static int msg_count = 0;
static bool msg_logo;                         // the message is drawn with the logo (the start message)
static uint32_t msg_serial = 0;              // counted up by every message (Info knows if it is still shown)
static uint64_t msg_end = 0;
static volatile bool redraw = false;        // redraw (a message came or expired)
static volatile bool show_ip_requested = false; // key w on core 0
// Key 5 = the RV1 test: a short line per second with only the CC threshold's numbers instead of the long status line,
// so that they can be followed while turning RV1.
static volatile bool rv_test = false;
// Key ! starts a note, so that the user can write what was measured (e.g. the trimpot voltage)
// into the log while turning it. The text is collected until Enter and printed as "NOTE: <text>"; Esc cancels. Keys typed
// in between are not commands. A pause of 1 s after its text also ends the note, because the VS Code Serial
// Monitor sends a message without a line ending (the note would then swallow the next keys). An arrow
// key's escape sequence (Esc [ ... letter) is swallowed whole so that its letter does not run as a command. Core 0 only
// copies a character per pass; the printf at the end is one line, like the keys'.
static bool note_on = false;
static int note_esc = 0;                    // 1 = Esc came, 2 = inside "Esc [" until the final letter
static char note[48];
static int note_len = 0;
static uint64_t note_t = 0;                 // time of the last character of the note

static void note_end(void) {
    if (note_len > 0) { note[note_len] = 0; printf("NOTE: %s\n", note); }
    else printf("Note canceled\n");
    note_on = false;
}

static void note_idle(void) {
    if (note_on && note_len > 0 && time_us_64() - note_t >= 1000000) note_end();   // a lone ! waits for its text
}

static bool note_key(int ch) {
    if (note_esc == 1) {
        note_esc = ch == '[' ? 2 : 0;
        if (note_esc) return true;
    } else if (note_esc == 2) {
        if (ch >= 0x40 && ch <= 0x7E) note_esc = 0;   // the final byte of the sequence
        return true;
    }
    if (!note_on) {
        if (ch != '!') return false;
        note_on = true;
        note_len = 0;
        note_t = time_us_64();
        printf("Note: type text, Enter or a 1 s pause after it saves it, Esc cancels\n");
        return true;
    }
    note_t = time_us_64();
    if (ch == '\r' || ch == '\n') {
        if (note_len == 0) return true;   // a lone Enter (or the \n after \r) does not end an empty note
        note_end();
    } else if (ch == 27) {
        printf("Note canceled\n");
        note_on = false;
        note_esc = 1;
    } else if (ch == 8 || ch == 127) {
        while (note_len > 0 && (note[note_len - 1] & 0xC0) == 0x80) note_len--;   // a whole UTF-8 letter (å, ä, ö)
        if (note_len > 0) note_len--;
    } else if (ch >= 0xC0) {                                                          // UTF-8 lead byte: only if the letter fits
        if (note_len + 4 < (int)sizeof note) note[note_len++] = (char)ch;
    } else if (ch >= 0x80) {                                                          // UTF-8 continuation: only after its lead
        if (note_len > 0 && (note[note_len - 1] & 0x80) && note_len < (int)sizeof note - 1) note[note_len++] = (char)ch;
    } else if (ch >= ' ' && ch < 127) {
        if (note_len < (int)sizeof note - 1) note[note_len++] = (char)ch;
    }
    return true;
}
static volatile bool wifi_connected = false;  // for the log on core 0
static volatile bool cc_found = false;      // for the web page
static volatile int command = 0;            // key d or z, from core 0 to the log on core 1
static char ip_text[48] = "";
// The disc picture: written by core 0, read by the player on core 1 (within lock)
static bool     pic_state = false;
static uint64_t pic_t_changed = 0;
static uint32_t pic_sync_nr = 0;
// Debugging: core 1 counts its loops and says where it is, core 0 prints it
static volatile uint32_t c1_loops = 0;
static volatile char c1_at = '-';
// The menu panel's rows are drawn in text_step too (one row per slice), and the start slice shows the time
// for the subtitle lookup (player_text) and the corner in brackets.
// A redraw on core 1 is split into slices of at most ~3 ms (CONTRIBUTING.md), with the rest of core 1's loop
// (the remote, the player, Wi-Fi) in between: the start (what to show, the menu or a message, the corner), the
// subtitle rows and their outline (text_step), and the two fields' streams in bands of canvas rows. The status line
// shows the longest slice of each kind, the longest whole redraw (start to done, with the other work in between) and the
// longest gap between two Wi-Fi polls since the last status line.
// Written and read only by core 1 (the status line is printed there).
#define SLICE_US 2000u                    // a slice stops after the first row that ends past this (a text row always ends it)
static uint32_t slice_start_max = 0, slice_text_max = 0, slice_build_max = 0, wifi_gap_max = 0, redraw_total_max = 0;
static uint32_t start_file_max = 0, start_corner_max = 0;   // the start slice's subtitle lookup and corner
static uint64_t slice_end;
static bool slice_more(void) { return time_us_64() < slice_end; }

bool web_cc_found(void) { return cc_found; }

bool disc_picture_state(uint64_t *t_changed, uint32_t *sync_nr) {
    critical_section_enter_blocking(&lock);
    bool b = pic_state;
    *t_changed = pic_t_changed;
    *sync_nr = pic_sync_nr;
    critical_section_exit(&lock);
    return b;
}
#define MENU_LINE SETTINGS_LINE_DEFAULT   // The menu's fixed place (the same as the subtitle's default position)
const char *web_address(void) { return wifi_connected ? ip_text : ""; }
// The address and the web code on the TV, when the box connects and on request (the code is not written to the log)
static void show_address(void) {
    char r1[64], r2[32];
    snprintf(r1, sizeof r1, "%s", ip_text);              // the logo stands beside it instead of "Line21 ·"
    snprintf(r2, sizeof r2, "PIN %s", settings.web_code);
    show_message(r1, r2, 15);
    msg_logo = true;
}

void request_redraw(void) { redraw = true; }

// Firmware update mode. The web page asks for it; core 1 restarts the chip in BOOTSEL mode 1 s
// later, so that the answer reaches the browser first. The chip then shows up as the USB drive RP2350 and takes a .uf2
// file; settings, files and fingerprints lie in their own flash sectors, which a .uf2 does not write.
// Without a computer (a phone charger) the text would only be gone until the power is unplugged, so the page asks first:
// true once a computer has set up Line21 as a USB device. A charger, or a cable that only carries power, never does.
bool usb_computer(void) { return tud_mounted(); }
static volatile uint64_t update_at = 0;
void request_update_mode(void) {
    update_at = time_us_64() + 1000000;
    show_message("Update from USB", "Restarting as USB drive RP2350", 10);   // the dashboard's name
}
static void update_mode_check(void) {
    if (!update_at || time_us_64() < update_at) return;
    if (settings_changed && !menu_position_running() && !menu_learn_running()) settings_save();   // a change from the last 3 s
    player_save_before_restart();                        // the fingerprint learned since the last save
    printf("Firmware update mode: restarting as the USB drive RP2350\n");
    sleep_ms(100);                                       // the line has time to get out
    reset_usb_boot(0, 0);
}

// Free memory: what is left of the heap, measured on core 1 once per second
extern char __end__, __HeapLimit;
static volatile uint32_t free_mem = 0, mem_min = 0xFFFFFFFFu;
static void mem_measure(void) {
    struct mallinfo m = mallinfo();
    uint32_t total = (uint32_t)(&__HeapLimit - &__end__);
    uint32_t free_b = total > (uint32_t)m.uordblks ? total - (uint32_t)m.uordblks : 0;
    free_mem = free_b;
    if (free_b < mem_min) mem_min = free_b;
    // When the lowest level drops (at least 1 kB since the last time) it shows in the log
    static uint32_t logged = 0xFFFFFFFFu;
    if (mem_min + 1024u <= logged || (logged == 0xFFFFFFFFu && mem_min != 0xFFFFFFFFu)) {
        logged = mem_min;
        char r[48];
        snprintf(r, sizeof r, "MEMORY new lowest level %lu kB", (unsigned long)(mem_min / 1024u));
        printf("%s\n", r);
    }
}
// Stack and lwIP measurement: how deep the stacks of core 0 and core 1 have gone
// and the highest use of lwIP's heap and pools, so that the memory can be resized on measured figures.
// The free part of each stack is filled with a pattern at start; the measurement counts the words from
// the bottom that still hold it. Checked every 10 s on core 1; a MEMORY line is printed only
// when one of the figures has risen (and the first time), so the log stays quiet.
#define STACK_PAINT 0xA5A5A5A5u
extern uint32_t __StackLimit[], __StackTop[];   // linker symbols, arrays so the compiler knows the size is unknown
extern char __scratch_x_start__, __scratch_x_end__, __scratch_y_start__, __scratch_y_end__;
static bool core0_painted;
static uint32_t *core1_stack_base;
static uint32_t core1_stack_words;

// Core 0's stack grows down from __StackTop through both scratch banks (8 kB, nothing else lives there).
// Fills from the bottom to just below the current stack pointer. Called first in main.
// If code or data is ever placed in a scratch bank, it is left alone and core 0 is not measured.
static void __attribute__((noinline)) paint_core0_stack(void) {
    if (&__scratch_x_start__ != &__scratch_x_end__ || &__scratch_y_start__ != &__scratch_y_end__) return;
    core0_painted = true;
    uint32_t sp;
    __asm volatile ("mov %0, sp" : "=r" (sp));
    volatile uint32_t *p = __StackLimit;
    volatile uint32_t *end = (volatile uint32_t *)((sp - 256u) & ~3u);
    while (p < end) *p++ = STACK_PAINT;
}

// Bytes of the region from the bottom up that have never been written (still the pattern)
static uint32_t stack_untouched(const uint32_t *bottom, uint32_t words) {
    uint32_t n = 0;
    while (n < words && bottom[n] == STACK_PAINT) n++;
    return n * 4u;
}

static void stack_lwip_report(void) {
    uint32_t c0_size = (uint32_t)(__StackTop - __StackLimit) * 4u;
    uint32_t c0_used = c0_size - stack_untouched(__StackLimit, c0_size / 4u);
    uint32_t c1_size = core1_stack_words * 4u;
    uint32_t c1_used = c1_size - stack_untouched(core1_stack_base, core1_stack_words);
    char c0[32], lw[120];
    if (core0_painted) snprintf(c0, sizeof c0, "%lu of %lu B", (unsigned long)c0_used, (unsigned long)c0_size);
    else snprintf(c0, sizeof c0, "not measured");
    // lwIP's pool statistics exist only after lwip_init (Wi-Fi started, after the first picture)
    const struct stats_mem *pool = lwip_stats.memp[MEMP_PBUF_POOL];
    const struct stats_mem *seg = lwip_stats.memp[MEMP_TCP_SEG];
    const struct stats_mem *pcb = lwip_stats.memp[MEMP_TCP_PCB];
    if (pool && seg && pcb)
        snprintf(lw, sizeof lw, "lwIP heap %u of %u B, pbuf pool %u of %u, tcp seg %u of %u, tcp pcb %u of %u",
                 (unsigned)lwip_stats.mem.max, (unsigned)lwip_stats.mem.avail, (unsigned)pool->max, (unsigned)pool->avail,
                 (unsigned)seg->max, (unsigned)seg->avail, (unsigned)pcb->max, (unsigned)pcb->avail);
    else snprintf(lw, sizeof lw, "lwIP not started");
    // Print only when something has risen since the last line (heap lowest: dropped by at least 256 B)
    static uint32_t last_c0, last_c1, last_heap_low = 0xFFFFFFFFu;
    static char last_lw[120];
    if (c0_used <= last_c0 && c1_used <= last_c1 && strcmp(lw, last_lw) == 0 && mem_min + 256u > last_heap_low) return;
    last_c0 = c0_used; last_c1 = c1_used; last_heap_low = mem_min;
    strcpy(last_lw, lw);
    printf("MEMORY stack core 0: %s, core 1: %lu of %lu B; %s (highest use); heap lowest %lu B\n",
           c0, (unsigned long)c1_used, (unsigned long)c1_size, lw, (unsigned long)mem_min);
}

uint32_t mem_free_now(void) { return free_mem; }
uint32_t mem_lowest(void) { return mem_min == 0xFFFFFFFFu ? free_mem : mem_min; }

// The same figures as the MEMORY line, for the web page (a few thousand reads of the stacks, on core 1)
void mem_report(mem_report_t *r) {
    memset(r, 0, sizeof *r);
    r->c0_size = (uint32_t)(__StackTop - __StackLimit) * 4u;
    r->c0_measured = core0_painted;
    if (core0_painted) r->c0_used = r->c0_size - stack_untouched(__StackLimit, r->c0_size / 4u);
    r->c1_size = core1_stack_words * 4u;
    if (core1_stack_base) r->c1_used = r->c1_size - stack_untouched(core1_stack_base, core1_stack_words);
    const struct stats_mem *pcb = lwip_stats.memp[MEMP_TCP_PCB];
    if (pcb) {
        r->net_started = true;
        r->net_used = lwip_stats.mem.max; r->net_size = lwip_stats.mem.avail;
        r->conn_used = pcb->max; r->conn_size = pcb->avail;
    }
}

// The status line once per second. Core 0 fills the snapshot and sets status_ready; core 1 prints it and clears
// the flag. Core 0 writes only while the flag is clear, so the two never use the snapshot at the same time.
typedef struct {
    float hz, lines;
    uint32_t broad, count_a, count_b;
    bool cc_locked, pic, wifi;
    int cc_line; char cc_field, c1_at;
    uint32_t runin, ok, par, rounds, weak_rounds, bal_high, bal_total, visits, fifo_full, short_fields, par_dev, par_swap, disturb, late, max_late;
    uint32_t le_down, le_up, le_race, le_ok, unsynced, max_start, longest_loop, c1_loops;
    uint32_t par_measured, par_restart, par_bridged, last_eq, last_br;   // the field parity's measurements and restarts
                                                                          // (and pauses bridged); the latest field's pulses
    uint32_t pin_agreed, pin_disagreed, pin_corrected, pin_mid;   // GP11 against the measurement, fields it changed,
    bool pin_trusted;                                             // mid-field reads that match the field drawn; trusted now
} status_t;
static status_t status_snap;
static volatile bool status_ready = false;

// ---- the CC signal for the user (core 1, once per second from the status snapshot) ----
// found: CC is locked and reads well. weak: many reads fail (locked), or the search sees a decoding line that never passes
// (not locked, lines 20-21). none: 60 s of disc picture without CC (a disc without captions, or RV1 so far off that no run-in is seen).
// searching: anything else. Only seconds with the disc picture count, so pauses and side changes do not decide anything.
#define CC_WINDOW_S     10      // the decision looks at the latest 10 seconds with the disc picture
#define CC_NONE_S       60      // seconds of disc picture without CC before "none"
#define CC_WEAK_MIN     100     // reads (locked) needed in the window before weak can be said
#define CC_WEAK_FIRST   20      // the search says weak only for lines 20-21
typedef enum { CCS_SEARCHING, CCS_FOUND, CCS_WEAK, CCS_NONE } cc_state_t;
static const char *const cc_state_names[] = { "searching", "found", "weak", "none" };
static volatile cc_state_t cc_state = CCS_SEARCHING;
static volatile uint32_t cc_ok_s = 0, cc_err_s = 0;   // the latest second (locked)
static volatile int cc_high_pct = -1;                 // the run-in above the threshold (%), -1 = not measured

const char *web_cc_state(void) { return cc_state_names[cc_state]; }

// The status dot in the corner. Yellow = Magic Sync is working, red = it needs
// you (no CC, weak CC, no match), green = in sync: shown for 7 s, then off. Always shown while Info or the menu is open.
// Every color is shown for 7 s after it changes, then off, not only green: Info and the
// dashboard always show the status. The pause sign stays until you resume.
#define DOT_SHOW_US 7000000u
// One place decides both the dot's color and Info's word for Magic Sync, so that they always agree
int sync_view(const char **word) {
    player_info_t i;
    player_get_info(&i);
    *word = "";
    if (i.source == TEXT_OFF) return DOT_NONE;
    // A pause you made yourself is easy to miss, so the pause sign stands in the dot's place
    // until you resume. Not with CC from the disc (the clock does not steer that text) or at the automation's pause.
    if (i.source != TEXT_CC && i.mode == CLOCK_PAUSE && player_paused_by_you()) return DOT_PAUSE;
    bool cc_bad = cc_state == CCS_NONE || cc_state == CCS_WEAK;
    int c;
    // No CC on the disc gives no dot; Info says "No captions", the subtitle choice "No captions found"
    if (i.source == TEXT_CC) c = cc_state == CCS_WEAK ? DOT_RED : DOT_NONE;
    else if (cc_state == CCS_NONE) c = DOT_NONE;                        // no sync to report: "No captions" in Info says it
    else if (settings.magic_choice == 2) { *word = "Magic Sync off"; c = DOT_NONE; }   // you sync by hand
    else {
        const char *m = player_magic_mode();
        if (!strcmp(m, "paused")) { *word = "Magic Sync paused"; c = DOT_NONE; }  // you adjusted the time yourself
        else if (!strcmp(m, "off")) { *word = "Not synced"; c = DOT_RED; }        // no match, or too few subtitles
        else if (!strcmp(m, "in sync")) { *word = "In sync"; c = DOT_GREEN; }
        else if (!strcmp(m, "searching")) { *word = "Syncing"; c = DOT_YELLOW; }
        else if (!strcmp(m, "confirming")) { *word = "Confirming sync"; c = DOT_YELLOW; }   // the lock is
                                                                                  // found and the text shown, not yet confirmed
        else { *word = "Checking sync"; c = DOT_YELLOW; }                         // checking, re-checking, after a gap
        if (cc_bad) c = DOT_RED;                                                  // weak CC: Magic Sync needs it
    }
    return i.mode == CLOCK_RUNS ? c : DOT_NONE;
}

static int dot_state(void) { const char *w; return sync_view(&w); }

// With CC from the disc the clock only counts from Play and is not corrected after a chapter skip,
// so Info shows no clock then; "Clock on screen" and the open menu still show it
static bool clock_wanted(void) {
    return settings.clock_visible || menu_is_open() || (player_corner_temporary() && !player_cc_chosen());
}

static int dot_shown(void) {
    static int prev = DOT_NONE;
    static uint64_t t_changed;
    int s = dot_state();
    if (s != prev) { prev = s; t_changed = time_us_64(); }
    if (menu_info_on() || menu_is_open()) return s;
    if (s != DOT_PAUSE && time_us_64() - t_changed >= DOT_SHOW_US) return DOT_NONE;
    return s;
}
void web_cc_numbers(uint32_t *ok, uint32_t *err, int *high_pct) { *ok = cc_ok_s; *err = cc_err_s; *high_pct = cc_high_pct; }

// One bit per second, newest lowest, set when the picture sync looked
// wrong that second: not 59.94 fields/s, fields A and B uneven, lines per field not 262-263, or unsynced line starts. -1 = no
// disc picture. An unsteady sync shows first as broad pulses outside the vertical sync (30-120/s; normally 0-3/s), many
// glitches (150-400/s, where the text crackles; normally under 100/s) and line errors of the text stream (bursts of 60/s;
// measured only while text is shown). So a second is also bad with more than 10 broad pulses, more than 250 glitches or
// more than 2 line errors. Shown as "Picture sync" in Advanced, the self test and the log's report.
static uint16_t sync_bad_bits;
static bool sync_pic;
int web_sync_unstable(void) {
    if (!sync_pic) return -1;
    int n = 0;
    for (int i = 0; i < 10; i++) n += (sync_bad_bits >> i) & 1;
    return n;
}
static void sync_check(const status_t *s) {
    int32_t ab = (int32_t)s->count_a - (int32_t)s->count_b;
    bool bad = s->hz < 59.5f || s->hz > 60.4f || ab > 1 || ab < -1 || s->lines < 261.5f || s->lines > 263.5f || s->unsynced
               || s->broad > 10 || s->disturb > 250 || s->le_down + s->le_up > 2;
    sync_pic = s->pic;
    sync_bad_bits = (uint16_t)((sync_bad_bits << 1) | (s->pic && bad));
}

static void cc_status_update(const status_t *s) {
    static uint32_t w_reads[CC_WINDOW_S], w_errs[CC_WINDOW_S], w_rounds[CC_WINDOW_S], w_weak[CC_WINDOW_S];
    static int w_at = 0, none_s = 0, nopic_s = 0;
    // Locked seconds enter the window 2 s late: when the lock is lost (CC_GONE_US, e.g. a scan or a chapter search),
    // the last 2 s of failed reads before it are dropped, so that losing CC is not taken for a weak signal
    static uint32_t p_reads[2], p_errs[2];
    static int p_n = 0;
    // Locked: every field of the locked line is a read; one without accepted bytes (no run-in, no start bit, parity
    // error) has failed, so that a threshold set too high (run-in lost) counts as well as one set too low
    uint32_t errs = s->visits > s->ok ? s->visits - s->ok : 0;
    cc_ok_s = s->cc_locked ? s->ok : 0; cc_err_s = s->cc_locked ? errs : 0;
    cc_high_pct = s->bal_total >= 64 ? (int)(s->bal_high * 100u / s->bal_total) : -1;
    // 30 s without the disc picture and without CC (a stop, a disc change): the next disc is judged from the start
    if (!s->pic && !s->cc_locked) {
        if (++nopic_s == 30) {
            memset(w_reads, 0, sizeof w_reads); memset(w_errs, 0, sizeof w_errs);
            memset(w_rounds, 0, sizeof w_rounds); memset(w_weak, 0, sizeof w_weak);
            none_s = 0; p_n = 0;
        }
    } else nopic_s = 0;
    if (s->cc_locked) {
        if (p_n == 2) {
            w_reads[w_at] = p_reads[0]; w_errs[w_at] = p_errs[0]; w_rounds[w_at] = w_weak[w_at] = 0;
            w_at = (w_at + 1) % CC_WINDOW_S;
            p_reads[0] = p_reads[1]; p_errs[0] = p_errs[1]; p_n = 1;
        }
        p_reads[p_n] = s->visits; p_errs[p_n] = errs; p_n++;
    } else {
        p_n = 0;
        if (s->pic) {
            w_reads[w_at] = w_errs[w_at] = 0; w_rounds[w_at] = s->rounds; w_weak[w_at] = s->weak_rounds;
            w_at = (w_at + 1) % CC_WINDOW_S;
        }
    }
    uint32_t reads = 0, e = 0, rounds = 0, weak = 0;
    for (int i = 0; i < CC_WINDOW_S; i++) { reads += w_reads[i]; e += w_errs[i]; rounds += w_rounds[i]; weak += w_weak[i]; }
    cc_state_t was = cc_state, now;
    if (s->cc_locked) {
        // Locked counts with or without the disc picture (the picture test is an assumption about lines 19-20).
        // Weak at 25 % failed reads or more, good again below 10 % (so that the state does not flicker).
        none_s = 0;
        if (reads >= CC_WEAK_MIN && e * 4 >= reads) now = CCS_WEAK;
        else if (was == CCS_WEAK && reads >= CC_WEAK_MIN && e * 10 >= reads) now = CCS_WEAK;
        else now = CCS_FOUND;
    } else if (s->pic) {
        // Searching: weak when half the rounds decode without passing, until fewer than 30 % do
        if (none_s < CC_NONE_S) none_s++;
        if (rounds >= 30 && weak * 2 >= rounds) now = CCS_WEAK;
        else if (was == CCS_WEAK && rounds >= 30 && weak * 10 >= rounds * 3) now = CCS_WEAK;
        else if (none_s >= CC_NONE_S) now = CCS_NONE;
        else now = CCS_SEARCHING;
    } else now = was == CCS_NONE ? CCS_NONE : CCS_SEARCHING;   // no picture and no CC: nothing to judge
    if (now == was) return;
    cc_state = now;
    char high[24] = "";
    if (cc_high_pct >= 0) snprintf(high, sizeof high, ", run-in high %d %%", cc_high_pct);
    if (now == CCS_FOUND) { printf("CC status: found (line %d field %c)\n", s->cc_line, s->cc_field); }
    else if (now == CCS_WEAK) {
        if (s->cc_locked) printf("CC status: weak (%lu of %lu reads failed in %d s%s)\n",
                                 (unsigned long)e, (unsigned long)reads, CC_WINDOW_S, high);
        else printf("CC status: weak (searching: %lu of %lu rounds decoded but failed in %d s%s)\n",
                    (unsigned long)weak, (unsigned long)rounds, CC_WINDOW_S, high);
    } else if (now == CCS_NONE) printf("CC status: none found (%d s of disc picture without captions)\n", CC_NONE_S);
    else printf("CC status: searching\n");
}

// The latest second's RV numbers for the Line21 log's S line (core 1)
static char rv_text[160] = "-";
const char *log_rv_text(void) { return rv_text; }

static void status_print(void) {
    static uint32_t print_us = 0;            // the previous line's print time, shown in the next line
    static uint32_t lines_printed = 0;
    if (!status_ready) return;
    __dmb();
    const status_t *s = &status_snap;
    cc_status_update(s);
    sync_check(s);
    {
        char ccn[40], hi[8] = "-";
        if (s->cc_locked) snprintf(ccn, sizeof ccn, "%s,%lu,%lu", cc_state_names[cc_state], (unsigned long)cc_ok_s, (unsigned long)cc_err_s);
        else snprintf(ccn, sizeof ccn, "%s W%lu,%lu", cc_state_names[cc_state], (unsigned long)s->weak_rounds, (unsigned long)s->rounds);
        if (cc_high_pct >= 0) snprintf(hi, sizeof hi, "%d", cc_high_pct);
        snprintf(rv_text, sizeof rv_text, "V%.2f,%.1f B%lu G%lu E%lu,%lu U%lu CC%s H%s P%lu,%lu,%lu,%lu Q%lu,%lu O%lu,%lu,%lu,%d,%lu", (double)s->hz, (double)s->lines,
                 (unsigned long)s->broad, (unsigned long)s->disturb, (unsigned long)s->le_down, (unsigned long)s->le_up,
                 (unsigned long)s->unsynced, ccn, hi, (unsigned long)s->par_measured, (unsigned long)s->par_restart, (unsigned long)s->par_swap, (unsigned long)s->par_bridged,
                 (unsigned long)s->last_eq, (unsigned long)s->last_br, (unsigned long)s->pin_agreed, (unsigned long)s->pin_disagreed,
                 (unsigned long)s->pin_corrected, s->pin_trusted ? 1 : 0, (unsigned long)s->pin_mid);
    }
    // The Line21 log keeps the status line (or the RV1 test line) only once a minute; most of it is in the S line every second
    bool logged = ++lines_printed % 60u == 0;
    disc_log_quiet(!logged);
    // The maxima cover every printed second since the previous logged line, so that the
    // line kept in the Line21 log once a minute shows that minute's peaks, not one second's (the Serial Monitor shows
    // the same figures, growing within the minute; a second that core 0 skips because core 1 was late is not in them)
    static uint32_t peak_loop, peak_start, peak_late;
    if (s->longest_loop > peak_loop) peak_loop = s->longest_loop;
    if (s->max_start > peak_start) peak_start = s->max_start;
    if (s->max_late > peak_late) peak_late = s->max_late;
    if (rv_test) {
        char high[16] = "";
        if (cc_high_pct >= 0) snprintf(high, sizeof high, "%d %%", cc_high_pct);
        char rv1[80];                                       // RV1: the CC threshold's numbers
        if (s->cc_locked) snprintf(rv1, sizeof rv1, "  Run-in/s %lu  OK/s %lu  Parity err/s %lu", s->runin, s->ok, s->par);
        else snprintf(rv1, sizeof rv1, "  Weak rounds %lu of %lu", s->weak_rounds, s->rounds);
        printf("RV1 test: Disc pic %s  CC %s  Run-in high %s%s\n", s->pic ? "yes" : "no",
               s->cc_locked ? "locked" : "searching", high[0] ? high : "-", rv1);
        if (logged) {
            slice_start_max = slice_text_max = slice_build_max = wifi_gap_max = redraw_total_max = 0;
            start_file_max = start_corner_max = 0;
            peak_loop = peak_start = peak_late = 0;
        }
        disc_log_quiet(false);
        __dmb();
        status_ready = false;
        return;
    }
    char cc[40];
    if (s->cc_locked) snprintf(cc, sizeof cc, "line %d field %c", s->cc_line, s->cc_field);
    else snprintf(cc, sizeof cc, "searching (lines %d-%d)", VBI_FIRST, VBI_FIRST + VBI_LINES - 1);
    char rates[112] = "";
    char high[24] = "";
    if (cc_high_pct >= 0) snprintf(high, sizeof high, "  Run-in high: %d %%", cc_high_pct);
    if (s->cc_locked) snprintf(rates, sizeof rates, "  Run-in/s: %lu  OK/s: %lu  Parity err/s: %lu%s", s->runin, s->ok, s->par, high);
    else snprintf(rates, sizeof rates, "  Weak rounds: %lu of %lu%s", s->weak_rounds, s->rounds, high);
    uint64_t t0 = time_us_64();
    // One printf, so that a line printed by core 0 meanwhile cannot land in the middle of the status line
    printf("Fields/s: %.2f  Lines: %.1f  Broad: %lu  Fields A/B: %lu/%lu  CC: %s%s  Disc pic: %s  Wi-Fi: %s  Fifo full: %lu  Short fields: %lu  Parity dev/swap: %lu/%lu  Glitches: %lu  Late start: %lu (max %lu)"
           "  Line err dn/up: %lu/%lu (race %lu, ok %lu, unsynced %lu, start max %lu us)  Longest loop: %lu us  Print: %lu us"
           "  Core 1: %lu loops, at %c  Slice max: start %lu (file %lu, corner %lu), text %lu, build %lu us  Redraw max: %lu us  Wi-Fi gap max: %lu us  Memory: %lu kB (lowest %lu)\n",
           (double)s->hz, (double)s->lines, s->broad, s->count_a, s->count_b, cc, rates,
           s->pic ? "yes" : "no", s->wifi ? "yes" : "no", s->fifo_full, s->short_fields, s->par_dev, s->par_swap, s->disturb,
           s->late, peak_late, s->le_down, s->le_up, s->le_race, s->le_ok, s->unsynced, peak_start, peak_loop, print_us,
           s->c1_loops, s->c1_at, (unsigned long)slice_start_max, (unsigned long)start_file_max,
           (unsigned long)start_corner_max, (unsigned long)slice_text_max,
           (unsigned long)slice_build_max, (unsigned long)redraw_total_max, (unsigned long)wifi_gap_max,
           (unsigned long)(free_mem / 1024u), (unsigned long)(mem_lowest() / 1024u));
    print_us = (uint32_t)(time_us_64() - t0);
    if (logged) {
        slice_start_max = slice_text_max = slice_build_max = wifi_gap_max = redraw_total_max = 0;
        start_file_max = start_corner_max = 0;
        peak_loop = peak_start = peak_late = 0;
    }
    disc_log_quiet(false);
    __dmb();
    status_ready = false;
}

void show_message(const char *r1, const char *r2, int seconds) {
    msg_logo = false;
    snprintf(msg[0], sizeof msg[0], "%s", r1);
    msg_count = 1;
    if (r2) { snprintf(msg[1], sizeof msg[1], "%s", r2); msg_count = 2; }
    msg_end = time_us_64() + (uint64_t)seconds * 1000000u;
    msg_serial++;
    redraw = true;
}

uint32_t message_shown(void) { return msg_count ? msg_serial : 0; }

// New texts for a message that is shown (Info while it is open), without a new number or a new time
void update_message(uint32_t serial, const char *r1, const char *r2) {
    if (!msg_count || msg_serial != serial) return;
    if (!strcmp(msg[0], r1) && (r2 ? msg_count == 2 && !strcmp(msg[1], r2) : msg_count == 1)) return;
    snprintf(msg[0], sizeof msg[0], "%s", r1);
    msg_count = 1;
    if (r2) { snprintf(msg[1], sizeof msg[1], "%s", r2); msg_count = 2; }
    redraw = true;
}

void hide_message(void) {
    if (msg_count) { msg_count = 0; redraw = true; }
}

static const char *wifi_status_text(int s) {
    switch (s) {
        case CYW43_LINK_DOWN:    return "down";
        case CYW43_LINK_JOIN:    return "joining";
        case CYW43_LINK_NOIP:    return "joined, waiting for address";
        case CYW43_LINK_UP:      return "up";
        case CYW43_LINK_FAIL:    return "failed";
        case CYW43_LINK_NONET:   return "network not found";
        case CYW43_LINK_BADAUTH: return "wrong password";
        default:                 return "unknown";
    }
}

// The network in use: the record in flash, otherwise none (no fallback in wifi_hemligt.h)
static const char *w_name = "", *w_password = "";
static void wifi_choose_details(void) {
    const wifi_record_t *w = wifi_record();
    // The network's name stays out of the Line21 log (the report and Copy report never had it either)
    if (w) { w_name = w->name; w_password = w->password; disc_log_quiet(true); printf("Wi-Fi: network from flash (%s)\n", w_name);
             disc_log_quiet(false); return; }
    w_name = ""; w_password = "";
    printf("Wi-Fi: no network set. Choose one in the TV menu (Wi-Fi), or press the button to use a phone.\n");
}
const char *wifi_network(void) { return w_name; }
// How to set up Wi-Fi, as a message's second row: the TV menu needs a learned remote
static const char *wifi_setup_hint(void) {
    return settings_button_count() < BUTTONS_REQUIRED ? "Press Line21's button to use a phone" : "Wi-Fi in the menu, or the button";
}

// Wi-Fi for Self test (core 1)
bool wifi_signal(int32_t *rssi, bool *rssi_ok, const char **state) {
    *rssi = 0; *rssi_ok = false;
    if (!w_name[0]) { *state = "no network set up"; return false; }
    int s = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    *state = wifi_status_text(s);
    if (s != CYW43_LINK_UP) return false;
    *rssi_ok = cyw43_wifi_get_rssi(&cyw43_state, rssi) == 0;
    return true;
}

static void wifi_connect(void) {
    if (!w_name[0]) return;
    disc_log_quiet(true);                                                // the name stays out of the Line21 log
    printf("Wi-Fi: connecting to %s ...\n", w_name);                    // the password is never printed
    disc_log_quiet(false);
    cyw43_arch_wifi_connect_async(w_name, w_password[0] ? w_password : NULL,
                                  w_password[0] ? CYW43_AUTH_WPA2_AES_PSK : CYW43_AUTH_OPEN);
}

// The network tried after a choice in the menu. Saved in flash only when the connection succeeds.
static char try_name[33], try_password[KB_TEXT_MAX + 1];
static bool try_down;                     // the link has been seen down after the change (so that the old network does not count)

// Wi-Fi chosen on the phone setup network's page (web.c; the network callbacks run on core 1,
// inside cyw43_arch_poll). The page asks for a scan and a network; the scan's hits and the outcome of the attempt are
// kept here for GET /wifi. The attempt is the same as the TV menu's: saved only when the connection succeeds.
static bool web_scan_wanted, scan_for_web, web_scanning, web_join_wanted, try_web;
static wifi_web_net_t web_nets[WIFI_WEB_NETS];
static int web_net_n;
static char web_join_name[33], web_join_password[KB_TEXT_MAX + 1];
static int web_try_state;                 // WIFI_TRY_*
static char web_try_name[33];
static const char *web_try_why = "";
// The list is kept between scans and only emptied by the scan before the setup network starts: with the setup
// network on, the chip seems to search only its own channel (0.3 s, 1 network), so later scans add to it
void wifi_web_scan(void) { web_scan_wanted = true; web_scanning = true; }
void wifi_web_join(const char *name, const char *password) {
    snprintf(web_join_name, sizeof web_join_name, "%s", name);
    snprintf(web_join_password, sizeof web_join_password, "%s", password);
    web_join_wanted = true;
    web_try_state = WIFI_TRY_JOINING;                    // at once, so that the page's next question sees it
    snprintf(web_try_name, sizeof web_try_name, "%s", name);
    web_try_why = "";
}
// Forget the saved network, a second after the request (web.c or menu.c)
static volatile bool forget_wanted;
static volatile uint32_t t_forget_ms;
void wifi_forget_request(void) { t_forget_ms = to_ms_since_boot(get_absolute_time()); forget_wanted = true; }
// The saved network is the one in use (not while another network is being tried, and not without a record in flash)
bool wifi_forget_possible(void) { const wifi_record_t *r = wifi_record(); return r && w_name == r->name; }
int wifi_web_nets(const wifi_web_net_t **nets, bool *scanning) { *nets = web_nets; *scanning = web_scanning; return web_net_n; }
int wifi_web_try(const char **name, const char **why) { *name = web_try_name; *why = web_try_why; return web_try_state; }
// A hit for the page: the same name once (strongest signal), strongest first, at most WIFI_WEB_NETS (as the menu's list)
static void web_net_found(const char *name, int rssi, bool open_net, int channel) {
    int step = rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
    int i;
    for (i = 0; i < web_net_n; i++) if (strcmp(web_nets[i].name, name) == 0) break;
    if (i < web_net_n) { if (step <= web_nets[i].step) return; }
    else if (web_net_n < WIFI_WEB_NETS) i = web_net_n++;
    else { i = web_net_n - 1; if (step <= web_nets[i].step) return; }
    snprintf(web_nets[i].name, sizeof web_nets[i].name, "%s", name);
    web_nets[i].step = (int8_t)step;
    web_nets[i].open_net = open_net;
    web_nets[i].channel = (uint8_t)channel;           // of the strongest sender with that name
    for (; i > 0 && web_nets[i].step > web_nets[i - 1].step; i--) {
        wifi_web_net_t t = web_nets[i]; web_nets[i] = web_nets[i - 1]; web_nets[i - 1] = t;
    }
}

// The network scan: the hits go to the menu's list (or the page's)
static int wifi_scan_answer(void *env, const cyw43_ev_scan_result_t *r) {
    (void)env;
    char name[33];
    int n = r->ssid_len < 32 ? r->ssid_len : 32;
    memcpy(name, r->ssid, (size_t)n);
    name[n] = 0;
    if (!name[0]) return 0;                                             // hidden networks (without a name) are not shown
    if (scan_for_web) web_net_found(name, r->rssi, r->auth_mode == 0, r->channel & 0xFF);
    else menu_wifi_found(name, r->rssi, r->auth_mode == 0);
    return 0;
}

static void show_files(void) {
    int n = 0;
    for (int i = 0; i < FILE_SLOTS; i++) {
        const file_header_t *h = file_header(i);
        if (!h) continue;
        printf("File %d: %s, %lu captions, %s, %lu bytes\n", i + 1, h->name,
               (unsigned long)h->captions, srt_encoding_name((srt_encoding_t)h->encoding), (unsigned long)h->length);
        n++;
    }
    if (n == 0) printf("No files saved yet.\n");
    printf("Storage: %d files, %lu of %lu kB used\n", file_count(), (unsigned long)(file_used() / 1024),
           (unsigned long)(file_total() / 1024));
}

static void run_command(int k) {
    switch (k) {
        case 'd': if (disc_log_on) disc_log_stop(); else disc_log_start(); break;
        case 'z': disc_log_mark("(key z)"); break;
    }
}

// Prints a key press from the remote
static void write_ir(const ir_event_t *h) {
    if (h->repeat) return;
    int k = -1;
    for (int i = 0; i < BUTTON_COUNT; i++) if (settings.button[i] == h->code) k = i;
    printf("IR: %s, %d bits, data %llX, code %08lX%s%s\n", ir_prot_name(h->ram.prot), h->ram.bits,
           (unsigned long long)h->ram.data, (unsigned long)h->code, k >= 0 ? " = " : "",
           k >= 0 ? settings_button_name(k) : "");
}

// Opens, redraws or closes the large panel (core 1). shown = what is shown now.
static void panel_redraw(const panel_t *p, int y0, int y1) {
    panel_build(panel_ptr[0], panel_ptr[1], panel_words[0], PANEL_FIRST, 0, p, text_delay(), y0, y1, false);
}

static int panel_changes(const panel_t *p, const panel_t *v) {
    int lines_n = 0, x0, x1, y;
    if (p->kind != v->kind || strcmp(p->title, v->title)) { panel_redraw(p, 0, PANEL_H); return PANEL_H; }
    if (p->kind == PANEL_LIST) {
        if (p->n != v->n || p->first != v->first || p->forget != v->forget || memcmp(p->nets, v->nets, sizeof p->nets)) {
            // From above the first row: an accent on its top line (Ö) reaches over it
            panel_redraw(p, PANEL_LIST_Y(0) - PANEL_OUT_ABOVE, PANEL_H); return PANEL_H - PANEL_LIST_Y(0) + PANEL_OUT_ABOVE;
        }
        if (p->selected != v->selected) {
            y = PANEL_LIST_Y(v->selected - v->first); panel_redraw(p, y - PANEL_OUT_ABOVE, y + PANEL_LIST_OUT);
            y = PANEL_LIST_Y(p->selected - p->first); panel_redraw(p, y - PANEL_OUT_ABOVE, y + PANEL_LIST_OUT);
            lines_n += 2 * PANEL_LIST_OUT;
        }
        if (strcmp(p->info, v->info)) { panel_redraw(p, PANEL_H - 36, PANEL_H); lines_n += 36; }
        return lines_n;
    }
    if (p->screen != v->screen) { panel_redraw(p, 0, PANEL_H); return PANEL_H; }
    if (strcmp(p->text, v->text) || p->hide != v->hide) { panel_redraw(p, 36, 80); lines_n += 44; }
    if (p->hide != v->hide) {                         // the hide/show key changes name
        kb_key(p->screen, kb_rows(p->screen) - 1, KB_HIDE, &x0, &x1, &y);
        panel_redraw(p, y - PANEL_OUT_ABOVE, y + KB_OUT); lines_n += KB_OUT;
    }
    if (p->row != v->row || p->col != v->col) {
        kb_key(v->screen, v->row, v->col, &x0, &x1, &y); panel_redraw(p, y - PANEL_OUT_ABOVE, y + KB_OUT);
        kb_key(p->screen, p->row, p->col, &x0, &x1, &y); panel_redraw(p, y - PANEL_OUT_ABOVE, y + KB_OUT);
        lines_n += 2 * KB_OUT;
    }
    return lines_n;
}

static void panel_step(bool want, const panel_t *p, bool *showing, panel_t *shown) {
    if (want && *showing) {
        // Redraw in place while the panel is shown (same structure, so DMA does not get out of step), only what has changed
        uint64_t t0 = time_us_64();
        int lines_n = panel_changes(p, shown);
        *shown = *p;
        if (lines_n) printf("Panel: redrawn, %d picture lines, %lu us\n", lines_n, (unsigned long)(time_us_64() - t0));
        return;
    }
    // Stop the text first: DMA must not read stream while it is overwritten (core 0 stops at the next field)
    panel_stopped = false;
    __dmb();
    panel_state = 1;
    // Core 1 writes nothing until core 0 has acknowledged the stop (it does so within PANEL_STOP_US, fields
    // or not). Before, it went ahead after 100 ms. If core 0 never answers (it would be hung) the panel is not drawn.
    uint64_t t_wait = time_us_64();
    while (!panel_stopped && time_us_64() - t_wait < 1000000u) tight_loop_contents();
    __dmb();                                          // nothing below is read or written before the flag
    if (!panel_stopped) {
        // Nothing was written: what DMA reads is as before. A shown panel stays (its stream is still the panel's),
        // otherwise the text goes on. Tried again at the next change of the menu.
        printf("Panel: core 0 did not stop the text in 1 s: panel not %s\n", *showing ? "closed" : "drawn");
        __dmb();
        panel_state = *showing ? 2 : 0;
        return;
    }
    if (!want) {                                      // close: the normal text is built, then panel_state = 0
        done = false;                                 // the back buffer is overwritten: rebuild (core 0 does not touch done now)
        *showing = false;
        memset(shown, 0, sizeof *shown);
        printf("Panel: off\n");
        return;
    }
    uint32_t *flat = &stream[0][0][0];
    uint32_t max = 2u * 2u * MAX_WORDS, n = panel_words_per_field(PANEL_FIRST);
    uint64_t t0 = time_us_64();
    if (2 * n > max || !panel_build(flat, flat + n, n, PANEL_FIRST, 0, p, text_delay(), 0, 0, true)) {
        printf("Panel: does not fit\n");                 // cannot happen with fixed sizes, but then the text is shown again
        done = false; *showing = false;
        return;
    }
    panel_ptr[0] = flat; panel_ptr[1] = flat + n;
    panel_words[0] = n; panel_words[1] = n;
    __dmb();
    panel_state = 2;
    *showing = true;
    *shown = *p;
    printf("Panel: shown, field line %d-%d, %lu + %lu words of %lu (%lu %%), build time %lu us\n",
           PANEL_FIRST, PANEL_FIRST + PANEL_HEIGHT - 1, (unsigned long)n, (unsigned long)n, (unsigned long)max,
           (unsigned long)(2 * n * 100u / max), (unsigned long)(time_us_64() - t0));
}

static void firmware_buy_tick(bool wifi_ok);   // further down

static void core1_main(void) {
    request_t b;
    memset(&b, 0, sizeof b);
    bool has_b = false, wifi = false, wifi_started = false, web_running = false;
    bool panel_c1 = false;                 // The panel is shown
    uint32_t pan_version_shown = 0;
    panel_t pan_now, pan_shown;            // on core 1's stack (core1_main never returns)
    memset(&pan_now, 0, sizeof pan_now); memset(&pan_shown, 0, sizeof pan_shown);
    bool subs_hidden = false;              // the subtitles are hidden (the disc picture is gone)
    bool search_running = false;               // Network scan
    bool prescan = false;                      // the scan before the phone setup network starts
    uint64_t t_prescan = 0, t_scan = 0;
    uint64_t t_switch = 0;                  // when a new network was chosen (0 = no choice in progress)
    int prev_status = 999;
    uint64_t t_attempt = 0;
    uint64_t t_wifi_hint = 0;               // when the saved network was first tried (0 = no hint to give)
    const char *rows[2];
    char srt[2][128], m1[128], m2[128], clock_str[24];
    uint64_t t_changed = 0;
    int corner_light = -1;
    char corner_prev[24] = "";
    bool clock_on = false, corner_want = false;          // the clock and/or the status dot in the corner
    int corner_dot = DOT_NONE, want_dot = DOT_NONE;
    uint64_t t_mem = 0;
    uint64_t t_corner = 0;
    // The redraw in slices. job: 0 none, 1 the subtitle rows (text_step), 2 field 0, 3 field 1
    int job = 0, job_line = 0, job_back = 0;
    bool job_corner = false, job_interlace = false, job_yellow = false, fb_begun = false;
    uint32_t job_delay = 0;
    field_build_t fb;
    memset(&fb, 0, sizeof fb);
    uint64_t t_polled = 0;                // when the last Wi-Fi poll ended
    uint64_t t_job = 0;                   // when the redraw in progress started
    ir_start();
    player_start_with_choice();
    if (settings_button_count() < BUTTONS_REQUIRED)
        printf("No remote is learned (optional: the dashboard has the same buttons). Learn one under Settings > Remote setup.\n");
    while (true) {
        c1_loops++;
        // 0. The player: keys from core 0 and the clock
        c1_at = 'k';
        int k = command;
        if (k) { command = 0; run_command(k); redraw = true; }
        c1_at = 's';
        if (player_tick()) redraw = true;
        {   // the subtitles are hidden while the disc picture is gone; a change redraws
            bool h = player_subtitles_hidden();
            if (h != subs_hidden) { subs_hidden = h; redraw = true; }
        }
        // The clock in the corner: redraw when the second or the state changes (also shown when the menu is open)
        // The corner is checked at most every 10 ms: done every loop (snprintf and strcmp)
        // it halves core 1's loops when the menu is open or the clock is shown.
        if (time_us_64() - t_corner >= 10000u) {
            t_corner = time_us_64();
            clock_on = clock_wanted();
            int dot = dot_shown();
            if (clock_on || dot != DOT_NONE) {
                int corner_lit = menu_is_open() ? player_clock_text(clock_str, sizeof clock_str) : player_corner_text(clock_str, sizeof clock_str);
                if (!clock_on) clock_str[0] = 0;
                if (corner_lit != corner_light || dot != corner_dot || strcmp(clock_str, corner_prev) != 0) redraw = true;
                corner_want = true;
            } else { if (corner_light >= 0) redraw = true; corner_want = false; }
            want_dot = dot;
        }

        // The remote and the menu
        ir_event_t h;
        c1_at = 'i';
        while (ir_read(&h)) {
            c1_at = 'p';
            // The keys pressed while the network list or the keyboard is open would spell out the Wi-Fi
            // password in the Line21 log, so they are kept out of it (the Serial Monitor still shows them)
            disc_log_quiet(menu_panel_open());
            write_ir(&h);
            disc_log_quiet(false);
            c1_at = 'm';
            if (menu_ir(&h)) redraw = true;
            c1_at = 'i';
        }
        c1_at = 't';
        if (menu_tick()) redraw = true;
        if (selftest_tick()) redraw = true;
        c1_at = 'l';
        disc_log_tick();
        c1_at = 'u';
        status_print();
        if (time_us_64() - t_mem > 1000000u) {
            t_mem = time_us_64(); mem_measure();
            static int mem_count = 0;
            if (++mem_count >= 10) { mem_count = 0; stack_lwip_report(); }   // every 10 s (printed only on a rise)
        }
        update_mode_check();
        ota_tick();                           // a firmware update's timeout and restart
        c1_at = 'f';

        // Changed settings are saved 3 s after the change, when the menu is closed. The menu does not close
        // by itself, so they are also saved when it has been open without a key for 10 s.
        if (settings_changed && (!menu_is_open() || menu_idle_ms() > 10000) && !menu_learn_running() && !menu_position_running()) {
            if (!t_changed) t_changed = time_us_64();
            else if (time_us_64() - t_changed > 3000000) { c1_at = 'F'; settings_save(); t_changed = 0; }
        }
        c1_at = 'r';

        // 1. Draw: a new request from core 0, or a message that came or expired
        // The large panel (opened, changed or closed). The version is compared every loop, the panel is copied
        // only when it has changed.
        // Not while a redraw is in progress: the panel uses the canvas and overwrites the streams
        if (!job) {
            uint32_t v = menu_panel_version();
            if (v != pan_version_shown) {
                pan_version_shown = v;
                bool want = menu_panel(&pan_now);
                if (want || panel_c1) {
                    c1_at = 'P';
                    panel_step(want, &pan_now, &panel_c1, &pan_shown);
                    if (!panel_c1) redraw = true;
                }
            }
        }
        if (panel_c1) {                              // the panel is shown: no text is drawn, but CC goes to the player
            if (requested) {
                critical_section_enter_blocking(&lock);
                b = request;
                requested = false;
                critical_section_exit(&lock);
                has_b = true;
                player_cc((const char (*)[128])b.row, b.count, b.damaged);
            }
        } else if (job) {
            // The next slice of the redraw that is in progress. A new request is taken at once (for
            // the recording and Magic Sync; core 0 overwrites a request that is not taken) and drawn after this one.
            uint64_t t0 = time_us_64();
            if (requested) {
                critical_section_enter_blocking(&lock);
                b = request;
                requested = false;
                critical_section_exit(&lock);
                player_cc((const char (*)[128])b.row, b.count, b.damaged);
                redraw = true;
            }
            slice_end = t0 + SLICE_US;
            if (job == 1) {
                c1_at = 'd';
                if (text_step(slice_more)) job = 2;
                uint32_t d = (uint32_t)(time_us_64() - t0);
                if (d > slice_text_max) slice_text_max = d;
            } else {
                c1_at = 'b';
                int f = job - 2;
                if (!fb_begun) {
                    field_build_begin(&fb, stream[job_back][f], f, job_line, job_delay, job_interlace, job_yellow, job_corner);
                    fb_begun = true;
                }
                if (field_build_step(&fb, slice_more)) {
                    words_in_stream[job_back][f] = fb.n;
                    fb_begun = false;
                    job = f == 0 ? 3 : 0;
                }
                uint32_t d = (uint32_t)(time_us_64() - t0);
                if (d > slice_build_max) slice_build_max = d;
                if (!job) {
                    uint32_t total = (uint32_t)(time_us_64() - t_job);   // the whole redraw, with core 1's other work
                    if (total > redraw_total_max) redraw_total_max = total;
                    __dmb();
                    done = true;
                    if (panel_state == 1) { __dmb(); panel_state = 0; }   // the panel closed: core 0 switches to the new text
                }
            }
        } else if (!done && (requested || redraw)) {
            __dmb();                          // front (read below) after done
            if (requested) {
                critical_section_enter_blocking(&lock);
                b = request;
                requested = false;
                critical_section_exit(&lock);
                has_b = true;
                player_cc((const char (*)[128])b.row, b.count, b.damaged);   // for the recording and Magic Sync
            }
            redraw = false;
            c1_at = 'd';
            uint64_t t_start = time_us_64();          // the start slice (measured)
            t_job = t_start;
            int srt_count = player_text(srt);       // -1 = CC, -2 = off, otherwise rows from the file
            uint32_t t_file = (uint32_t)(time_us_64() - t_start);   // the start slice's parts (measured)
            int ts = font_index(settings.ts, settings.text_size == 1);   // the subtitles' family and size
            bool black = settings.black;
            // The menu, messages, Info and the keyboard are always in Modern (font 0), except
            // the menu on Font, Text size, Color and Background, which previews the chosen font.
            // The menu and the box's messages are in a fixed place (MENU_LINE), independent of the subtitle's
            // position, so that the menu is always visible. When Position is chosen the menu follows the subtitle as a preview.
            int line = settings.line;
            int st = selftest_view(m1, m2);                // Self test is shown before anything else
            if (st == 2) { draw_test_image(); line = MENU_LINE; }
            else if (st == 1) {
                int sp = selftest_step();                 // the steps as boxes
                if (sp >= 0) draw_menu_pages(0, m1, m2, sp, selftest_steps()); else draw_menu(0, m1, m2);
                line = MENU_LINE;
            }
            else if (menu_rows(m1, m2)) { { int pages, pg = menu_page(&pages); draw_menu_pages(menu_shows_font() ? ts : 0, m1, m2, pg, pages); } if (!menu_shows_position()) line = MENU_LINE; }
            // Messages are drawn in the menu's panel, so that they cannot be taken for a subtitle
            else if (msg_count) { (msg_logo ? draw_menu_logo : draw_menu)(0, msg[0], msg_count > 1 ? msg[1] : NULL); line = MENU_LINE; }
            else if (menu_subtitles_hidden()) draw_rows(ts, rows, 0, black);   // hidden with OK
            else if (subs_hidden) draw_rows(ts, rows, 0, black);   // the disc picture is gone
            else if (srt_count == TEXT_OFF) draw_rows(ts, rows, 0, black);
            else if (srt_count >= 0) {
                srt_count = text_wrap(ts, srt, srt_count);
                rows[0] = srt[0]; rows[1] = srt[1]; draw_rows(ts, rows, srt_count, black);
            }
            else { rows[0] = b.row[0]; rows[1] = b.row[1]; draw_rows(ts, rows, b.count, black); }
            clock_on = clock_wanted();                    // now, not from the last check
            want_dot = dot_shown();
            corner_want = clock_on || want_dot != DOT_NONE;
            bool with_corner = corner_want;
            uint64_t t_corner0 = time_us_64();
            if (with_corner) {
                corner_light = menu_is_open() ? player_clock_text(clock_str, sizeof clock_str) : player_corner_text(clock_str, sizeof clock_str);
                if (!clock_on) clock_str[0] = 0;                // only the status dot
                snprintf(corner_prev, sizeof corner_prev, "%s", clock_str);
                corner_dot = want_dot;
                draw_corner(clock_str, corner_light, black, corner_dot);
            } else corner_light = -1;
            {
                uint32_t c = (uint32_t)(time_us_64() - t_corner0);
                if (t_file > start_file_max) start_file_max = t_file;
                if (c > start_corner_max) start_corner_max = c;
            }
            // The rest in slices (above): the subtitle rows, then field 0 and field 1 into the back buffer.
            // Core 0 does not touch the back buffer until done is set, and the panel waits until the job is over.
            job_back = 1 - front;
            job_line = line;
            job_corner = with_corner;
            job_delay = text_delay();             // the same values for both fields, as when they were built at once
            job_interlace = settings.interlace;
            job_yellow = settings.yellow;
            fb_begun = false;
            job = 1;
            uint32_t d = (uint32_t)(time_us_64() - t_start);
            if (d > slice_start_max) slice_start_max = d;
        }
        if (msg_count && time_us_64() >= msg_end) { msg_count = 0; redraw = true; }

        // 2. Wi-Fi is started when the first picture is drawn
        if (!wifi_started && has_b && !job) {   // after the first picture is finished (core 0 waits for it)
            wifi_started = true;
            // Nothing set up (first start, or after Factory reset): learning starts directly, and the TV also offers
            // setup with a phone. The remote is optional: with a Wi-Fi network saved the dashboard is enough
            if (settings_button_count() < BUTTONS_REQUIRED && !wifi_record()) { menu_learn_first(); redraw = true; }
            if (cyw43_arch_init_with_country(CYW43_COUNTRY_SWEDEN)) {
                printf("Wi-Fi: the chip did not start. Subtitles work without Wi-Fi.\n");
            } else {
                wifi = true;
                cyw43_arch_enable_sta_mode();
                netif_set_hostname(&cyw43_state.netif[CYW43_ITF_STA], "line21");
                show_files();
                wifi_choose_details();
                wifi_connect();
                // Both ways to set up Wi-Fi: the TV menu, or the button and a phone
                if (!w_name[0]) show_message("No Wi-Fi network", wifi_setup_hint(), 20);
                t_attempt = time_us_64();
                t_wifi_hint = w_name[0] ? t_attempt : 0;
            }
        }
        firmware_buy_tick(wifi);             // a new firmware is confirmed once the picture and Wi-Fi work
        c1_at = 'w';
        if (!wifi) { if (menu_wifi_scan_requested()) menu_wifi_done(false); continue; }
        {   // the longest gap between two polls (how long Wi-Fi waits for core 1)
            uint64_t now = time_us_64();
            if (t_polled) { uint32_t gap = (uint32_t)(now - t_polled); if (gap > wifi_gap_max) wifi_gap_max = gap; }
            cyw43_arch_poll();
            t_polled = time_us_64();
        }
        // Before the phone setup network starts, a scan of all channels for the page's list
        // (the setup network's start waits for it, at most 8 s)
        if (ap_start_waiting() && !prescan) {
            prescan = true; t_prescan = time_us_64();
            web_net_n = 0;
            wifi_web_scan();
            show_message("Phone setup network", "Starting…", 10);   // until the network's name and password replace it
        }
        bool may_start = !prescan || (!web_scanning && !web_scan_wanted) || time_us_64() - t_prescan > 8000000u;
        if (prescan && may_start) {
            prescan = false;
            // Without a home network the setup network starts on the channel of the saved network if the scan
            // saw it, otherwise of the strongest network: the chip's one radio must move to the home network's channel
            // when the box joins it, and the phone then drops off the setup network
            int hint = 0;
            for (int i = 0; i < web_net_n && !hint; i++) if (w_name[0] && strcmp(web_nets[i].name, w_name) == 0) hint = web_nets[i].channel;
            if (!hint && web_net_n) hint = web_nets[0].channel;
            ap_channel_hint(hint);
        }
        ap_tick(may_start);                   // the phone setup network
        if (ap_active() && !web_running) { web_start(); web_running = true; }   // the page also without a home network
        // Network scan and a new network from the menu
        if (menu_wifi_scan_requested()) {
            cyw43_wifi_scan_options_t opt;
            memset(&opt, 0, sizeof opt);
            // One scan at a time; during the page's scan the menu says "Search failed · Search again"
            int r = search_running ? -1 : cyw43_wifi_scan(&cyw43_state, &opt, NULL, wifi_scan_answer);
            if (r == 0) { search_running = true; scan_for_web = false; }
            if (r) { printf("Wi-Fi: the scan did not start (%d)\n", r); menu_wifi_done(false); }
        }
        // A scan for the page, when no scan runs (the menu's goes first)
        if (web_scan_wanted && !search_running) {
            web_scan_wanted = false;
            cyw43_wifi_scan_options_t opt;
            memset(&opt, 0, sizeof opt);
            int r = cyw43_wifi_scan(&cyw43_state, &opt, NULL, wifi_scan_answer);
            if (r == 0) { search_running = true; scan_for_web = true; web_scanning = true; t_scan = time_us_64();
                          printf("Wi-Fi: scanning for the phone setup page%s\n", ap_active() ? "" : " (before its network starts)"); }
            else { printf("Wi-Fi: the scan did not start (%d)\n", r); web_scanning = false; }
        }
        if (search_running && !cyw43_wifi_scan_active(&cyw43_state)) {
            search_running = false;
            if (scan_for_web) { scan_for_web = false; web_scanning = web_scan_wanted;
                                printf("Wi-Fi: scan done in %lu ms, %d networks in the list (phone setup page)\n",
                                       (unsigned long)((time_us_64() - t_scan) / 1000u), web_net_n); }
            else menu_wifi_done(true);
        }
        {
            char new_name[33], new_password[KB_TEXT_MAX + 1];
            bool from_web = false;
            if (web_join_wanted) {                 // a network chosen on the phone setup page
                web_join_wanted = false;
                memcpy(new_name, web_join_name, sizeof new_name);
                memcpy(new_password, web_join_password, sizeof new_password);
                memset(web_join_password, 0, sizeof web_join_password);
                from_web = true;
                printf("Wi-Fi: a network was chosen on the phone setup page\n");
                // The network already in use with the same password: nothing to change, and no new joining
                // (which could move the radio to another channel of a mesh network and the phone off the setup network)
                const wifi_record_t *rec = wifi_record();                 // the saved record, not the details in memory
                if (wifi_connected && !t_switch && rec && strcmp(new_name, rec->name) == 0 && strcmp(new_password, rec->password) == 0 &&
                    strcmp(w_name, rec->name) == 0) {
                    memset(new_password, 0, sizeof new_password);
                    from_web = false;
                    web_try_state = WIFI_TRY_JOINED;
                    printf("Wi-Fi: the chosen network is already in use with that password: nothing changed\n");
                    ap_close_soon();
                }
            }
            if (from_web) {
                char r1[64];
                snprintf(r1, sizeof r1, "Connecting to %s…", new_name);   // as after a choice in the TV menu
                show_message(r1, NULL, 15);
            }
            if (from_web || menu_wifi_connect_requested(new_name, new_password)) {
                try_web = from_web;
                if (!from_web && web_try_state == WIFI_TRY_JOINING) web_try_state = WIFI_TRY_NONE;   // the TV menu took over
                // The new network is first tried with the details in memory. They are saved in flash only when
                // the connection succeeds; if it fails the old network applies again (no lock-out).
                memcpy(try_name, new_name, sizeof try_name);
                memcpy(try_password, new_password, sizeof try_password);
                memset(new_password, 0, sizeof new_password);
                w_name = try_name; w_password = try_password;
                cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
                wifi_connected = false;
                prev_status = 999;
                wifi_connect();
                t_attempt = time_us_64();
                t_switch = t_attempt;
                try_down = false;
            }
        }
        // Forget the saved network: leave it, erase the record, no new attempts. The TV
        // says how to set up Wi-Fi again (the menu or the button); nothing starts by itself
        if (forget_wanted && to_ms_since_boot(get_absolute_time()) - t_forget_ms > 1000u) {
            forget_wanted = false;
            c1_at = 'W';
            if (!wifi_forget_possible()) {                // already forgotten (the other of TV and web), or a new network
                printf("Wi-Fi: nothing to forget (no saved network in use)\n");   // was chosen within that second
            } else {
            web_try_state = WIFI_TRY_NONE;                // the page shows no old outcome
            cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
            t_wifi_hint = 0;
            if (wifi_record_forget() == 0) {
                wifi_choose_details();                    // none: wifi_connect() does nothing until a new network is chosen
                // not over the setup network's name and password on the TV (the phone page is in use then)
                if (!ap_active()) show_message("Wi-Fi network forgotten", wifi_setup_hint(), 20);
            } else {
                printf("Wi-Fi: could not forget the network\n");
                show_message("Network not forgotten", NULL, 5);
                wifi_choose_details();
                wifi_connect();
                t_attempt = time_us_64();
            }
            }
        }
        int s = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
        if (t_switch && s != CYW43_LINK_UP) try_down = true;
        if (t_switch && try_down && s == CYW43_LINK_UP) {  // the new network works: save it
            c1_at = 'W';
            if (wifi_record_save(try_name, try_password) == 0) wifi_choose_details();   // now points to the record in flash
            else { printf("Wi-Fi: could not save the network\n"); show_message("Network not saved", "Connected until restart", 5); }
            memset(try_password, 0, sizeof try_password);
            t_switch = 0;
            if (try_web) { try_web = false; web_try_state = WIFI_TRY_JOINED; ap_close_soon(); }   // the page shows the
                                                                                              // address and PIN; 5 min
        }
        // Wrong password, no network or no contact: the message on the TV, and the old network applies again
        if (t_switch && (s == CYW43_LINK_BADAUTH || s == CYW43_LINK_NONET || s == CYW43_LINK_FAIL ||
                       time_us_64() - t_switch > 30000000u)) {
            char r1[64];
            snprintf(r1, sizeof r1, "%s: %s", try_name, s == CYW43_LINK_BADAUTH ? "wrong password?" :
                     s == CYW43_LINK_NONET ? "network not found" : s == CYW43_LINK_FAIL ? "could not connect" : "no answer");
            disc_log_quiet(true);                                        // the name stays out of the Line21 log
            printf("Wi-Fi: %s (the previous network applies)\n", r1);
            disc_log_quiet(false);
            char r1tv[64];
            snprintf(r1tv, sizeof r1tv, "Can't connect to %s", try_name);
            show_message(r1tv, s == CYW43_LINK_BADAUTH ? "Wrong password? Not saved." :
                         s == CYW43_LINK_NONET ? "Network not found · not saved" : "Not saved", 8);
            memset(try_password, 0, sizeof try_password);
            t_switch = 0;
            if (try_web) {                                               // the page says why
                try_web = false;
                web_try_state = WIFI_TRY_FAILED;
                web_try_why = s == CYW43_LINK_BADAUTH ? "wrong password?" : s == CYW43_LINK_NONET ? "network not found" :
                              s == CYW43_LINK_FAIL ? "could not connect" : "no answer";
            }
            cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
            wifi_choose_details();
            prev_status = s;                         // The error is already printed, not once more
            wifi_connect();
            t_attempt = time_us_64();
        }
        if (s != prev_status) {
            printf("Wi-Fi: %s\n", wifi_status_text(s));
            prev_status = s;
        }
        if (s == CYW43_LINK_UP && !wifi_connected) {
            wifi_connected = true;
            snprintf(ip_text, sizeof ip_text, "http://%s",
                     ip4addr_ntoa(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA])));
            printf("Wi-Fi: the web page is at %s\n", ip_text);
            if (!web_running) { web_start(); web_running = true; }
            show_address();
            ap_home_joined();                    // the phone setup network's channel may have followed (log)
        }
        if (wifi_connected && s != CYW43_LINK_UP) {
            wifi_connected = false;
            printf("Wi-Fi: the connection was lost\n");
        }
        // The saved network has not answered 30 s after the start (new router or password): the TV says how
        // to set up Wi-Fi again, once
        if (t_wifi_hint && (wifi_connected || t_switch || ap_active())) t_wifi_hint = 0;   // not over the password on the TV
        if (t_wifi_hint && time_us_64() - t_wifi_hint > 30000000u) {
            t_wifi_hint = 0;
            printf("Wi-Fi: the saved network has not answered in 30 s (the TV shows how to set up Wi-Fi)\n");
            show_message("Can't reach the home network", wifi_setup_hint(), 20);
        }
        // Not while the phone setup network is on and the home network is down: a new attempt makes the chip
        // search the channels, which would disturb the phone's connection (precaution, not measured)
        if (!wifi_connected && !ap_active() && !prescan && s != CYW43_LINK_JOIN && s != CYW43_LINK_NOIP &&
            time_us_64() - t_attempt > 15000000) {             // try again every 15 seconds
            wifi_connect();
            t_attempt = time_us_64();
        }
        if (show_ip_requested) {
            show_ip_requested = false;
            if (wifi_connected) { printf("Wi-Fi: %s\n", ip_text); show_address(); }
            else printf("Wi-Fi: not connected (%s)\n", wifi_status_text(s));
            show_files();
        }
    }
}

// ---- The captions (core 0) ----
static bool raw = false;      // key x: print every byte pair

static char cc_row[2][128];
static int  cc_count = 0;
static uint8_t cc_damaged_now = 0;

static void request_draw(void) {
    critical_section_enter_blocking(&lock);
    memcpy(request.row, cc_row, sizeof cc_row);
    request.count = cc_count;
    request.damaged = cc_damaged_now;
    requested = true;
    critical_section_exit(&lock);
}

// ---- PIO and DMA ----
// In RAM, so that the start does not wait for flash (core 1 reads flash when the text changes)
static void __not_in_flash_func(start_stream)(const uint32_t *p, uint32_t n) {
    dma_channel_abort(dma_txt);
    dma_channel_abort(dma_snap);                     // the interrupt may have started the chain: drain and reload
    snap_wa = SNAP_EMPTY;
    dma_channel_set_trans_count(dma_snap, 1, false);
    pio_sm_set_enabled(pio, sm_txt, false);
    pio_sm_clear_fifos(pio, sm_txt);
    pio_sm_restart(pio, sm_txt);
    // After a restart the OSR counts as full. Shift it out, so that the first
    // OUT fetches the field's first word from the FIFO (autopull).
    pio_sm_exec(pio, sm_txt, pio_encode_out(pio_null, 32));
    pio_sm_exec(pio, sm_txt, pio_encode_mov(pio_pins, pio_null));   // the outputs low (instead of pio_sm_set_pins in flash)
    pio_sm_exec(pio, sm_txt, pio_encode_jmp(off_txt));
    pio_sm_set_enabled(pio, sm_txt, true);
    dma_channel_set_read_addr(dma_txt, p, false);
    dma_channel_set_trans_count(dma_txt, n, true);
}

// Skip k lines at the start of a stream (one line = delay, number of triples - 1, the triples)
static const uint32_t *__not_in_flash_func(skip_lines)(const uint32_t *p, uint32_t *n, int k) {
    while (k-- > 0 && *n >= 3) {
        uint32_t n_words = 3 + p[1];
        if (n_words > *n) break;
        p += n_words; *n -= n_words;
    }
    return p;
}

// The time (0.1 us) that the words from .. to (not included) in the sync ring cover, counted as
// the pulse clock tp. The number of lines is computed from the time (63.556 us per line) instead of counting the pulses:
// a line sync that a disturbance splits into two words, or that is measured too short, then does not give one line too few.
// (Counted pulses can be one too few both at the start and in the measurement: a jump without a line error.)
#define LINE_TIME 635.56f
static uint32_t __not_in_flash_func(ring_time)(uint32_t from, uint32_t to) {
    uint32_t t = 0;
    for (uint32_t i = from; i != to; i = (i + 1) % SYNC_RING) {
        uint32_t u = sync_ring[i];
        t += u ? 2u * ((u >> 16) + (u & 0xFFFF)) + SYNC_FAST : SYNC_DISTURB;
    }
    return t;
}
static int __not_in_flash_func(ring_lines)(uint32_t from, uint32_t to) {
    return (int)((float)ring_time(from, to) / LINE_TIME + 0.5f);
}

// Wait until a line sync has just ended (low at least 3 us, then high for 3 us more).
// Then the next line sync is about 55 us away, and the stream can be started before it comes. (A line sync
// that passes while the stream is being started makes the picture jump.) At most 200 us.
static bool __not_in_flash_func(wait_after_line_sync)(void) {
    uint32_t t0 = time_us_32();
    while (time_us_32() - t0 < 200) {
        if (gpio_get(SYNC_PIN)) continue;
        uint32_t tl = time_us_32();
        while (!gpio_get(SYNC_PIN)) if (time_us_32() - t0 >= 200) return false;
        if (time_us_32() - tl < 3) continue;               // too short: a disturbance, not a line sync
        uint32_t th = time_us_32();
        while (time_us_32() - th < 3) tight_loop_contents();   // the pulse's word has time to reach the ring
        if (gpio_get(SYNC_PIN)) return true;               // still high: the pulse was over
    }
    return false;
}

static void __not_in_flash_func(start_stream_late)(const uint32_t *p, uint32_t n, int late) {
    stream_p0 = p; stream_n0 = n;
    if (late > 0) p = skip_lines(p, &n, late);
    start_stream(p, n);
    stream_active = true;
}

// The command list for vbi.pio. Started after the line sync on line 10, so the first wait gives line 11.
// Lines 11-20 are sampled early and briefly enough to make the next line sync (55.6 us from about 5.6 us).
// Line 21 is sampled from about 8.6 us and runs into line 22, so the next line sync counted is line 23.
// The brightness lines also run into the next line: 23 + 37 = 60, 62 + 78 = 140, 142 + 78 = 220.
static void build_vbi_cmd(void) {
    int i = 0;
    for (int l = 0; l < VBI_LINES; l++) {
        vbi_cmd[i++] = 0;
        vbi_cmd[i++] = (l == VBI_LINES - 1) ? VBI_DELAY : VBI_EARLY;
        vbi_cmd[i++] = CC_SAMPLES - 1;
    }
    static const uint32_t jump[LIGHT_LINES] = { 37, 78, 78 };
    for (int j = 0; j < LIGHT_LINES; j++) {
        vbi_cmd[i++] = jump[j];
        vbi_cmd[i++] = LIGHT_DELAY;
        vbi_cmd[i++] = CC_SAMPLES - 1;
    }
}

// Samples the lines in this field. DMA feeds the commands and fetches the samples.
static void __not_in_flash_func(start_vbi)(int late) {
    dma_channel_abort(dma_cmd);
    dma_channel_abort(dma_vbi);
    pio_sm_set_enabled(pio, sm_vbi, false);
    pio_sm_clear_fifos(pio, sm_vbi);
    pio_sm_restart(pio, sm_vbi);
    pio_sm_exec(pio, sm_vbi, pio_encode_jmp(off_vbi));
    // If sampling started late, the lines that have already passed are skipped
    vbi_first = late;
    dma_channel_set_write_addr(dma_vbi, vbi_buf[late], false);
    dma_channel_set_trans_count(dma_vbi, (VBI_ROWS - late) * VBI_WORDS, true);
    dma_channel_set_read_addr(dma_cmd, vbi_cmd + 3 * late, false);
    dma_channel_set_trans_count(dma_cmd, (VBI_ROWS - late) * 3, true);
    pio_sm_set_enabled(pio, sm_vbi, true);
}

// How many lines are fully sampled in this field
static int vbi_done_rows(void) {
    uint32_t left = dma_channel_hw_addr(dma_vbi)->transfer_count & 0x0FFFFFFF;
    return vbi_first + (int)(((VBI_ROWS - vbi_first) * VBI_WORDS - left) / VBI_WORDS);
}

// In RAM like start_field, which calls it, and the outputs set low with an
// executed instruction as in start_stream (pio_sm_set_pins lives in flash: a rule break in CONTRIBUTING.md section 3)
static void __not_in_flash_func(stop_text)(void) {
    stream_active = false;
    dma_channel_abort(dma_txt);
    pio_sm_set_enabled(pio, sm_txt, false);
    pio_sm_clear_fifos(pio, sm_txt);
    pio_sm_exec(pio, sm_txt, pio_encode_mov(pio_pins, pio_null));   // the RGB and fast blanking outputs low
}

// The whole field start in RAM with interrupts off: wait for a line sync, count the lines, switch buffer
// and start the text's stream and the VBI sampling. The start time is measured (start max in the status line).
typedef struct { int late, late_ring, lag, race; bool synced, vbi; uint32_t wp, start_us; } field_start_t;
static void __no_inline_not_in_flash_func(start_field)(field_start_t *r, int pl, int kind, uint32_t sync_read) {
    r->synced = wait_after_line_sync();
    uint32_t t0 = time_us_32();
    uint32_t wp = (dma_hw->ch[dma_sync].write_addr - (uint32_t)sync_ring) / 4 % SYNC_RING;
    int late = ring_lines(sync_read, wp);
    r->late_ring = late; r->lag = 0;
    if (!r->synced) {                      // no line sync found
        r->lag = gpio_get(SYNC_PIN) ? 0 : 1;   // in the middle of a line sync that has not arrived yet
        late += r->lag;
    }
    stream_active = false;
    if (pl == 0) {
        if (done) { __dmb(); front = 1 - front; __dmb(); done = false; }   // new text ready: switch buffer (barriers)
        start_stream_late(stream[front][kind], words_in_stream[front][kind], late);
    } else if (pl == 2) {
        start_stream_late(panel_ptr[kind], panel_words[kind], late);
    } else { stop_text(); __dmb(); panel_stopped = true; }   // the stop is visible to core 1 before the flag
    r->vbi = late < VBI_LINES;             // lines 11-21 and the brightness lines (skipped if the start was very late)
    if (r->vbi) start_vbi(late);
    r->start_us = time_us_32() - t0;
    uint32_t wp2 = (dma_hw->ch[dma_sync].write_addr - (uint32_t)sync_ring) / 4 % SYNC_RING;
    bool low_after = !gpio_get(SYNC_PIN);
    r->race = ((!r->lag && low_after) ? 1 : 0) | ((wp2 != wp) ? 2 : 0);
    r->wp = wp; r->late = late;
}

static void show_setting(void) {
    printf("Font %d: %s %s | %s | %s | %s | %s | line %d\n",
           settings.ts + 1, font_name(settings.ts), settings.text_size == 1 ? "Small" : "Normal",
           settings.caps ? "capitals" : "normal case",
           settings.interlace ? "interlace" : "line doubling",
           settings.yellow ? "yellow" : "white", settings.black ? "black box" : "outline",
           settings.line);
}

static void help(void) {
    printf("Keys (+ Enter): h help, w show the web address and the files\n");
    printf("Line21 log: d log on/off (saved as a file), z mark in the log, ! note in the log\n");
    printf("Troubleshooting: 5 RV1 test (short line per second) on/off, y lines 11-21 right now, x raw data off/on, j IR timings off/on\n");
    printf("The box: reset button held 7 s (the LED goes off, let go) = factory reset of everything, including files and Wi-Fi\n");
}

// Which firmware half runs, and whether a new firmware was just confirmed
// A new firmware is confirmed only when it has shown that it works: core 1 has drawn the
// first picture, the Wi-Fi chip has started and core 0's loop is running. Not by then (BUY_DEADLINE_US after the start),
// it is not confirmed, and the bootrom goes back to the previous firmware about 16.7 s after the start.
static void firmware_report(bool pending) {
    extern char __flash_binary_end;
    boot_info_t b;
    int part = rom_get_boot_info(&b) ? b.partition : -1;
    uint32_t size = (uint32_t)&__flash_binary_end - XIP_BASE;
    printf("Firmware: %s, %lu of %lu kB%s\n", part == 0 ? "half A" : part == 1 ? "half B" : "no partition table",
           (unsigned long)(size / 1024u), (unsigned long)(FW_PART_SIZE / 1024u),
           pending ? ", new version on trial (confirmed when it runs)" : "");
}

#define BUY_DEADLINE_US 10000000u          // 10 s after the start; the bootrom's own limit is about 16.7 s
static volatile bool buy_pending = false;  // set by main before core 1 starts, then only core 1 touches it
static bool runs_for_good = true;          // false after an update until the buy worked (then flash may be written)
static volatile uint32_t core0_heartbeat = 0;   // counts core 0's loops: core 1 sees that core 0 runs

// Core 1's loop, until the new firmware is confirmed or given up. The 4 kB work area is the shared buffer, taken only
// when no one owns it (all its owners run on core 1). The buy writes to flash once: a short pause of core 0, as for
// every flash write, and only after an update. flash_run waits at most 1 s for core 0 to pause.
static void firmware_buy_tick(bool wifi_ok) {
    // Flash is written only once the firmware runs for good: the settings get their first copy if
    // they have none, and only then may files be written. Never if the buy failed
    //: the bootrom goes back to the previous firmware, which must find its flash as it left it.
    if (runs_for_good && !files_writable()) {
        settings_allow_writes();
        static uint64_t t_try;
        if (!t_try || time_us_64() - t_try > 5000000u) {   // a failed write is tried again after 5 s
            t_try = time_us_64();
            if (settings_first_copy() == 0) files_allow_writes();
        }
    }
    // A file without start times gets them, one file a second, and only
    // while the subtitles are Off (as at every start): a rewrite takes a second or two, with short pauses of core 0
    static uint64_t t_upgrade;
    if (files_writable() && !player_text_chosen() && time_us_64() - t_upgrade > 1000000u) {
        t_upgrade = time_us_64();
        files_upgrade_step();
    }
    if (!buy_pending) return;
    static uint32_t hb_seen;
    static uint64_t t_seen;
    uint64_t now = time_us_64();
    if (!t_seen) { hb_seen = core0_heartbeat; t_seen = now; }
    bool core0_ok = now - t_seen >= 100000u && core0_heartbeat != hb_seen;
    if (now > BUY_DEADLINE_US) {
        buy_pending = false;
        printf("Firmware: new version not confirmed (%s): Line21 goes back to the previous firmware in a few seconds\n",
               !wifi_ok ? "Wi-Fi chip not started" : !core0_ok ? "core 0 not running" : "buffer busy");
    } else if (wifi_ok && core0_ok && buffer_owner == BUFFER_FREE) {
        // rom_explicit_buy's own steps, but through flash_run, so that the clock knows the picture loss came from flash.
        // If core 0 did not pause in time (flash_run's 1 s) it is tried again in the next loop, until the deadline.
        int r = -1;
        rom_helper_explicit_buy_params_t buy = { .buffer = shared_buffer, .buffer_size = 4096, .res = &r };
        int fr = flash_run(rom_helper_explicit_buy, &buy);
        if (fr != PICO_OK) printf("Firmware: confirming the new version had to wait (flash %d)\n", fr);
        else {
            buy_pending = false;
            runs_for_good = r == 0;
            if (r == 0) printf("Firmware: new version confirmed after %lu ms\n", (unsigned long)(now / 1000u));
            else printf("Firmware: confirming the new version failed (%d): Line21 goes back to the previous firmware\n", r);
        }
    }
}

int main() {
    paint_core0_stack();              // before anything else, so that the measurement sees all of it
    flash_map_data();                 // the files and settings are read through ATRANS1 (files.h)
    // A new firmware (OTA or a .uf2 via BOOTSEL) is only tried: unless it confirms ("buys") itself
    // within about 16.7 s, the chip goes back to the other half. Confirmed on core 1 once it runs (firmware_buy_tick).
#ifndef LINE21_TEST_NO_BUY
    buy_pending = rom_get_last_boot_type() == BOOT_TYPE_FLASH_UPDATE;   // confirmed later, on core 1
    runs_for_good = !buy_pending;
#endif                                // the G3 test firmware (CMakeLists.txt): never confirms itself
    bool factory = led_start();       // First (before USB and the settings), so that the reset always works
    stdio_init_all();
    for (uint64_t t0 = time_us_64(); time_us_64() - t0 < 2000000u; ) {   // USB has time to connect; the LED
        led_tick(false);                                                 // is already blinking (the start sequence)
        sleep_ms(5);
    }
    printf("Line21 " LINE21_VERSION "\n");
    firmware_report(buy_pending);
#ifdef LINE21_TEST_NO_BUY
    // A test firmware that acts as a broken one. It never confirms itself and stops here,
    // so the bootrom's watchdog (about 16.7 s after the start) restarts the chip into the half that ran before.
    printf("TEST (G3): this firmware does not confirm itself and stops here. The box goes back to the other half.\n");
    for (;;) tight_loop_contents();
#endif
    if (factory) printf("Factory reset done: settings, remote, Wi-Fi, web code, files and fingerprints erased\n");
    help();
    settings_load();                        // settings and the remote's buttons from flash
    files_init();                           // the store's files and fingerprints
    critical_section_init(&lock);
    multicore_lockout_victim_init();   // core 0 can be paused while core 1 writes to flash

    // The text row
    off_txt = pio_add_program(pio, &text_line_program);
    sm_txt = pio_claim_unused_sm(pio, true);
    pio_sm_config o = text_line_program_get_default_config(off_txt);
    sm_config_set_out_pins(&o, RGB_BASE, RGB_COUNT);
    sm_config_set_in_pins(&o, SYNC_PIN);
    sm_config_set_jmp_pin(&o, SYNC_PIN);    // The disturbance guard
    sm_config_set_out_shift(&o, true, true, 30);
    sm_config_set_fifo_join(&o, PIO_FIFO_JOIN_TX);
    sm_config_set_clkdiv(&o, clock_get_hz(clk_sys) / TEXT_HZ);
    for (uint p = RGB_BASE; p < RGB_BASE + RGB_COUNT; p++) {
        pio_gpio_init(pio, p);
        gpio_set_drive_strength(p, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_slew_rate(p, GPIO_SLEW_RATE_FAST);
    }
    pio_sm_set_consecutive_pindirs(pio, sm_txt, RGB_BASE, RGB_COUNT, true);
    pio_sm_init(pio, sm_txt, off_txt, &o);
    pio_sm_set_pins(pio, sm_txt, 0);

    dma_txt = dma_claim_unused_channel(true);
    dma_snap = dma_claim_unused_channel(true);      // chained after the text's DMA
    dma_channel_config d = dma_channel_get_default_config(dma_txt);
    channel_config_set_chain_to(&d, dma_snap);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(pio, sm_txt, true));
    dma_channel_configure(dma_txt, &d, &pio->txf[sm_txt], stream[0][0], 0, false);

    // VBI sampling: GP13 in, the sync is read directly from GP10
    off_vbi = pio_add_program(pio, &vbi_program);
    sm_vbi = pio_claim_unused_sm(pio, true);
    pio_sm_config v = vbi_program_get_default_config(off_vbi);
    sm_config_set_in_pins(&v, CC_PIN);
    sm_config_set_jmp_pin(&v, SYNC_PIN);    // The disturbance guard
    sm_config_set_in_shift(&v, true, true, 32);    // right shift, autopush after 32 samples
    sm_config_set_clkdiv(&v, clock_get_hz(clk_sys) / VBI_HZ);
    pio_gpio_init(pio, CC_PIN);
    gpio_disable_pulls(CC_PIN);    // R11 is a pull-up
    pio_sm_set_consecutive_pindirs(pio, sm_vbi, CC_PIN, 1, false);
    pio_sm_init(pio, sm_vbi, off_vbi, &v);

    dma_vbi = dma_claim_unused_channel(true);
    dma_channel_config dv = dma_channel_get_default_config(dma_vbi);
    channel_config_set_transfer_data_size(&dv, DMA_SIZE_32);
    channel_config_set_read_increment(&dv, false);
    channel_config_set_write_increment(&dv, true);
    channel_config_set_dreq(&dv, pio_get_dreq(pio, sm_vbi, false));
    dma_channel_configure(dma_vbi, &dv, vbi_buf, &pio->rxf[sm_vbi], 0, false);

    // The commands to vbi.pio are fed by a DMA channel of its own (14 lines x 3 words do not fit in the FIFO)
    build_vbi_cmd();
    dma_cmd = dma_claim_unused_channel(true);
    dma_channel_config dk = dma_channel_get_default_config(dma_cmd);
    channel_config_set_transfer_data_size(&dk, DMA_SIZE_32);
    channel_config_set_read_increment(&dk, true);
    channel_config_set_write_increment(&dk, false);
    channel_config_set_dreq(&dk, pio_get_dreq(pio, sm_vbi, true));
    dma_channel_configure(dma_cmd, &dk, &pio->txf[sm_vbi], vbi_cmd, 0, false);

    // Sync measurement: added after the text row and VBI, so that it ends up in another PIO block (it does not fit next to them),
    // and DMA fetches the pulses into a ring buffer
    uint off_sync;
    if (!pio_claim_free_sm_and_add_program_for_gpio_range(&sync_measure_program, &pio_sync, &sm_sync, &off_sync, SYNC_PIN, 1, true))
        panic("No free PIO block for the sync measurement");
    pio_sm_config c = sync_measure_program_get_default_config(off_sync);
    sm_config_set_in_pins(&c, SYNC_PIN);
    sm_config_set_jmp_pin(&c, SYNC_PIN);
    sm_config_set_in_shift(&c, false, false, 32);   // left shift, no autopush
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    sm_config_set_clkdiv(&c, clock_get_hz(clk_sys) / SYNC_HZ);
    pio_gpio_init(pio_sync, SYNC_PIN);
    gpio_disable_pulls(SYNC_PIN);  // R23 is a pull-up
    gpio_init(ODD_PIN);            // an input with the pull-up; Q3's collector (Q2 on the test adapter) pulls it low (Rev B)
    gpio_set_dir(ODD_PIN, GPIO_IN);
    gpio_pull_up(ODD_PIN);
    pio_sm_set_consecutive_pindirs(pio_sync, sm_sync, SYNC_PIN, 1, false);
    pio_sm_init(pio_sync, sm_sync, off_sync, &c);
    dma_sync = dma_claim_unused_channel(true);
    dma_channel_config ds = dma_channel_get_default_config(dma_sync);
    channel_config_set_transfer_data_size(&ds, DMA_SIZE_32);
    channel_config_set_read_increment(&ds, false);
    channel_config_set_write_increment(&ds, true);
    channel_config_set_ring(&ds, true, 10);           // the write address wraps after 1 kB
    channel_config_set_high_priority(&ds, true);
    channel_config_set_dreq(&ds, pio_get_dreq(pio_sync, sm_sync, false));
    dma_channel_configure(dma_sync, &ds, sync_ring, &pio_sync->rxf[sm_sync], dma_encode_endless_transfer_count(), true);
    // One word, the sync ring's write address to snap_wa, unpaced (started by the chain)
    dma_channel_config dcfg = dma_channel_get_default_config(dma_snap);
    channel_config_set_transfer_data_size(&dcfg, DMA_SIZE_32);
    channel_config_set_read_increment(&dcfg, false);
    channel_config_set_write_increment(&dcfg, false);
    dma_channel_configure(dma_snap, &dcfg, (void *)&snap_wa, &dma_hw->ch[dma_sync].write_addr, 1, false);
    pio_sm_set_enabled(pio_sync, sm_sync, true);

    disc_log_init();

    // Core 1 draws; wait until the first (empty) picture is built
    // Core 1 gets a larger stack of its own (12 kB): Wi-Fi and the web server need more than the default 2 kB
    // The stack must be at an address divisible by 8 (the ARM rule for the stack). Otherwise printf reads
    // wrong values for 64-bit numbers and doubles (%llX, %f) and can crash.
    // Measured highest use 4 396 B (15 min with film, Magic Sync, the web
    // page in two browsers, uploads, the TV menu and the Wi-Fi list). The deepest chain found by static
    // analysis (-fstack-usage) is a synced SRT export via the web page, about 6.7 kB; 12 kB leaves about
    // 1.8 times that. An overflow would not be noticed: the web connections (conn_pool) lie just below.
    static uint64_t core1_stack[1536] __attribute__((aligned(8)));
    core1_stack_base = (uint32_t *)core1_stack;          // filled with the pattern for the measurement
    core1_stack_words = sizeof core1_stack / 4u;
    for (uint32_t i = 0; i < core1_stack_words; i++) core1_stack_base[i] = STACK_PAINT;
    multicore_launch_core1_with_stack(core1_main, (uint32_t *)core1_stack, sizeof core1_stack);
    request_draw();
    while (!done) tight_loop_contents();
    __dmb(); front = 1 - front; __dmb(); done = false;   // barriers as in start_field
    show_setting();

    const float us_per_step = 2.0f * 1000000.0f / SYNC_HZ;

    uint32_t hs = 0, eq = 0, br = 0;
    bool in_vsync = false;
    uint32_t last_hs = 0, last_eq = 0, last_br = 0;
    uint32_t fields = 0;
    uint64_t window_start = time_us_64();
    bool write_chr = false;
    uint64_t t_field = 0;
    bool waiting_line = false;
    uint32_t broad_pulses = 0;

    // Field parity as in field A = whole line before the first equalizing pulse
    uint64_t tp_hs = 0, tp_known = 0;    // In the pulse clock (0.1 us)
    bool prev_was_hs = false;
    int known = 0, kind = 0;
    uint32_t count_a = 0, count_b = 0, no_parity = 0;
    parity_t par = {0};                // The flywheel
    uint32_t par_dev0 = 0, par_swaps0 = 0, par_restart0 = 0, par_bridged0 = 0;
    fieldpin_t fpin = FIELDPIN_INIT;      // the LM1881's odd/even output on GP11
    uint32_t pin_n = 0; bool pin_lost = false, have_f = false; int known_f = 0;   // fields since the last read; this field's measurement
    uint32_t pin_agreed0 = 0, pin_disagreed0 = 0, pin_corrected0 = 0, pin_mid = 0;

    // CC: first the line (and the field) with clock run-in is searched for, then it is locked
    bool cc_locked = false;
    int search_fields = 0;
    uint8_t hits[2][VBI_LINES];
    memset(hits, 0, sizeof hits);
    // Per search round, lines that decoded to two bytes (accepted or with a parity error) and the run-in's
    // balance on each line; per second, rounds where line 20 or 21 decoded but was not accepted (a weak signal)
    uint8_t decoded[2][VBI_LINES];
    uint16_t bal_high[2][VBI_LINES], bal_total[2][VBI_LINES];
    memset(decoded, 0, sizeof decoded); memset(bal_high, 0, sizeof bal_high); memset(bal_total, 0, sizeof bal_total);
    uint32_t n_rounds = 0, n_weak_rounds = 0, n_bal_high = 0, n_bal_total = 0, n_visits = 0;   // visits: fields read on the locked line
    int cc_l = 0, cc_type = 0;
    int vbi_type = 0, vbi_row = 0;
    bool vbi_waiting = false;
    uint64_t vbi_t = 0;
    field_t field;
    int show_lines = 0;
    uint64_t t_cc_ok = 0;
    uint32_t pic_bits = 0;            // one bit per field: disc picture in the field (the latest 30)
    int pic_count = 0;
    bool sync_gone = false;
    uint32_t n_runin = 0, n_ok = 0, n_par = 0;
    bool new_text = false;
    uint64_t t_painted = 0;
    uint8_t prev_caps = settings.caps;
    // Debugging: the sync measurement's FIFO full, too short fields, longest loop in the main loop
    uint32_t n_fifo_full = 0, n_short_fields = 0, longest_loop = 0, c1_prev = 0;
    uint64_t t_loop = time_us_64();
    uint64_t paused_us = 0;              // how long core 0 stood still since the previous field (flash saves)
    bool pulse_gap = false;              // since the previous field, the ring got no pulse for 12 ms (sync lost)
    uint32_t seen_at = 0; uint64_t t_seen = time_us_64();   // where the ring's write pointer was, and when it moved
    const uint32_t rxstall = 1u << (PIO_FDEBUG_RXSTALL_LSB + sm_sync);
    pio_sync->fdebug = rxstall;
    // The pulses are read from the DMA ring buffer. The pulse clock tp (0.1 us) is computed from the pulses'
    // own lengths, so that time differences are right even when core 0 reads the pulses afterwards.
    uint32_t sync_read = 0;
    uint64_t tp = 0, tp_field = 0, t_last_pulse = time_us_64();
    uint32_t n_disturb = 0, n_late = 0, max_late = 0;
    uint32_t n_le_ok = 0, n_le_down = 0, n_le_up = 0, n_le_race = 0, n_le_lines = 0;   // line errors
    uint32_t n_unsynced = 0;                                 // starts without a found line sync
    uint32_t max_start = 0;                               // longest field start (us)

    while (true) {
        uint64_t t_now = time_us_64();
        if (t_now - t_loop > longest_loop) longest_loop = (uint32_t)(t_now - t_loop);
        uint32_t write_at = (dma_hw->ch[dma_sync].write_addr - (uint32_t)sync_ring) / 4 % SYNC_RING;
        // The DMA fills the ring also while core 0 stands still, so a write pointer that has not moved for 12 ms
        // means no pulses (a pause of core 0 alone moves it)
        if (write_at != seen_at) { seen_at = write_at; t_seen = t_now; }
        else if (t_now - t_seen > 12000) pulse_gap = true;
        if (t_now - t_loop > 12000) {            // core 0 stood still (e.g. flash pause): the ring may have wrapped
            sync_read = write_at; in_vsync = false; waiting_line = false;
            prev_was_hs = false;               // the line sync before the pause says nothing about the field
            tp += (t_now - t_last_pulse) * 10; t_last_pulse = t_now;   // from the last pulse
            paused_us += t_now - t_loop;
        }
        t_loop = t_now;
        core0_heartbeat++;                     // core 1 confirms a new firmware only while this counts
        led_tick(wifi_connected);              // The LED and the reset button
        // The text's DMA is done. Count the line syncs from the start of the stream until then and compare
        // with the stream's number of lines (the last line's pixels are fetched after its line sync, before the next).
        if (stream_active && snap_wa != SNAP_EMPTY) {
            stream_active = false;
            uint32_t si = (snap_wa - (uint32_t)sync_ring) / 4 % SYNC_RING;
            int m = ring_lines(stream_wp, si);
            // The stream's lines and the last line's length (measurable if it has at least 12 triples)
            const uint32_t *q = stream_p0; uint32_t left = stream_n0; int lines_n = 0; uint32_t last = 0;
            while (left >= 3) { uint32_t o = 3 + q[1]; if (o > left) break; last = q[1] + 1; q += o; left -= o; lines_n++; }
            int late = stream_ring + stream_low;
            if (last >= 12 && lines_n - late >= 2) {
                int dev = m + stream_ring - lines_n;       // 0 = right, +1 = one line too late (the box down), -1 = too early
                if (dev == 0) n_le_ok++;
                else {
                    if (dev > 0) n_le_down++; else n_le_up++;
                    if (stream_race) n_le_race++;
                    if (n_le_lines < 5) {                // at most five lines per second
                        n_le_lines++;
                        printf("Line error: %+d line in field %c  (stream lines %d, late start %d, mid-pulse %d, race %d)\n",
                               dev, 'A' + stream_type, lines_n, late, stream_low, stream_race);
                    }
                }
            }
        }
        if (pio_sync->fdebug & rxstall) { n_fifo_full++; pio_sync->fdebug = rxstall; }
        if (sync_read != write_at) {
            uint32_t v = sync_ring[sync_read];
            sync_read = (sync_read + 1) % SYNC_RING;
            uint64_t t = time_us_64();
            uint64_t dt_v = t - t_last_pulse;
            t_last_pulse = t;
            uint32_t low_v = v >> 16, high_v = v & 0xFFFF;
            float w = (v == 0) ? 0.0f : low_v * us_per_step + SYNC_LAG_US;
            if (v == 0) { n_disturb++; tp += SYNC_DISTURB; }          // a disturbance, filtered out in PIO
            else if (dt_v > 12000) tp += dt_v * 10;               // no pulse for a long time: the high time does not fit in 16 bits
            else tp += 2u * (high_v + low_v) + SYNC_FAST;

            if (v == 0) {
                // nothing more: the disturbance is not a sync pulse
            } else if (w > 15.0f) {                 // wide pulse: vertical sync
                if (!in_vsync) {
                    if (tp - tp_field > 150000) {
                        if (hs < 200) n_short_fields++;          // a vertical sync in the middle of the field: probably a mismeasured pulse
                        last_hs = hs; last_eq = eq; last_br = br;
                        hs = eq = br = 0;
                        fields++;
                        uint64_t dt_field = (tp - tp_field) / 10;
                        tp_field = tp;
                        t_field = t;
                        sync_gone = false;
                        waiting_line = true;
                        bool have = (tp - tp_known < 4000);
                        if (!have) no_parity++;
                        // Flywheel. A gap of core 0 pauses is bridged, unless the pulses also stopped
                        kind = parity_next(&par, dt_field, have, known, pulse_gap ? 0 : paused_us);
                        // For GP11, read at the field start
                        if (pulse_gap) pin_lost = true;
                        pin_n += (uint32_t)((dt_field + FIELD_PERIOD_US / 2) / FIELD_PERIOD_US);
                        have_f = have; known_f = known;
                        paused_us = 0; pulse_gap = false;
                        if (kind == 0) count_a++; else count_b++;
                    } else {
                        broad_pulses++;
                    }
                    in_vsync = true;
                }
                br++;
                prev_was_hs = false;
            } else if (w > 3.5f) {           // line sync
                if (waiting_line && tp - tp_field > 3000) {
                    waiting_line = false;
                    // A trusted LM1881 odd/even output decides the field's kind (the flywheel follows it)
                    int k2 = fieldpin_step(&fpin, gpio_get(ODD_PIN), pin_lost ? 0 : pin_n, have_f, known_f, kind);
                    pin_n = 0; pin_lost = false;
                    if (k2 != kind) {
                        if (kind == 0) { count_a--; count_b++; } else { count_b--; count_a++; }
                        kind = k2; par.kind = k2; par.against = 0;
                    }
                    int pl = panel_state;                  // Large panel
                    __dmb();
                    // How many line syncs have already passed since this one (core 0 can
                    // be behind). The text's PIO counts from the next falling edge, so as many lines
                    // are skipped in the stream and in the VBI sampling. Interrupts off while counting and starting.
                    // The stream is started just after a line sync (usually the next), so that no line sync
                    // can pass while it is being started. The lines until then are computed from the time, and everything runs from RAM.
                    uint32_t irq = save_and_disable_interrupts();
                    field_start_t fs;
                    start_field(&fs, pl, kind, sync_read);
                    bool synced = fs.synced;
                    int late = fs.late;
                    if (!synced) n_unsynced++;
                    if (fs.start_us > max_start) max_start = fs.start_us;
                    if (stream_active) {
                        stream_wp = fs.wp; stream_ring = fs.late_ring; stream_low = fs.lag; stream_type = kind;
                        stream_race = fs.race;
                    }
                    if (fs.vbi) { vbi_type = kind; vbi_row = late; vbi_t = t_field; vbi_waiting = true; }
                    else vbi_waiting = false;
                    restore_interrupts(irq);
                    int late_extra = late - (synced ? 1 : 0);   // the line that was waited for does not count as late
                    if (late_extra > 0) { n_late++; if ((uint32_t)late_extra > max_late) max_late = (uint32_t)late_extra; }
                    if (write_chr) {
                        write_chr = false;
                        // Core 0 only takes a snapshot; core 1 prints the line (a print could hold core 0 for
                        // up to 66 ms when USB was busy). If core 1 has not printed the previous one yet, this second is skipped.
                        if (!status_ready) {
                            status_t *s = &status_snap;
                            s->hz = fields * 1000000.0f / (float)(time_us_64() - window_start);
                            s->lines = last_hs + (last_eq + last_br) / 2.0f;
                            s->broad = broad_pulses; s->count_a = count_a; s->count_b = count_b;
                            s->cc_locked = cc_locked; s->cc_line = VBI_FIRST + cc_l; s->cc_field = (char)('A' + cc_type);
                            s->runin = n_runin; s->ok = n_ok; s->par = n_par;
                            s->rounds = n_rounds; s->weak_rounds = n_weak_rounds; s->visits = n_visits;
                            s->bal_high = n_bal_high; s->bal_total = n_bal_total;
                            s->pic = pic_state; s->wifi = wifi_connected;
                            s->fifo_full = n_fifo_full; s->short_fields = n_short_fields;
                            s->par_dev = par.deviations - par_dev0; s->par_swap = par.swaps - par_swaps0;
                            s->par_measured = count_a + count_b - no_parity; s->par_restart = par.restart - par_restart0;
                            s->par_bridged = par.bridged - par_bridged0;
                            s->last_eq = last_eq; s->last_br = last_br;
                            s->pin_agreed = fpin.agreed - pin_agreed0; s->pin_disagreed = fpin.disagreed - pin_disagreed0;
                            s->pin_corrected = fpin.corrected - pin_corrected0; s->pin_mid = pin_mid; s->pin_trusted = fpin.trusted;
                            s->disturb = n_disturb; s->late = n_late; s->max_late = max_late;
                            s->le_down = n_le_down; s->le_up = n_le_up; s->le_race = n_le_race; s->le_ok = n_le_ok;
                            s->unsynced = n_unsynced; s->max_start = max_start; s->longest_loop = longest_loop;
                            s->c1_loops = c1_loops - c1_prev; s->c1_at = c1_at;
                            __dmb();
                            status_ready = true;
                            // The flywheel's counters run on until a second is reported (a log save can hold
                            // the snapshot for a few seconds)
                            par_dev0 = par.deviations; par_swaps0 = par.swaps; par_restart0 = par.restart; par_bridged0 = par.bridged;
                            pin_agreed0 = fpin.agreed; pin_disagreed0 = fpin.disagreed; pin_corrected0 = fpin.corrected; pin_mid = 0;
                        }
                        fields = 0; broad_pulses = 0;
                        count_a = count_b = no_parity = 0;
                        n_runin = n_ok = n_par = 0;
                        n_rounds = n_weak_rounds = n_bal_high = n_bal_total = n_visits = 0;
                        n_fifo_full = n_short_fields = 0;
                        n_disturb = n_late = max_late = 0;
                        n_le_ok = n_le_down = n_le_up = n_le_race = n_le_lines = n_unsynced = max_start = 0;
                        c1_prev = c1_loops;
                        window_start = time_us_64();
                        t_loop = window_start; longest_loop = 0;
                    }
                }
                hs++;
                if (hs == 100 && fieldpin_kind(gpio_get(ODD_PIN)) == kind) pin_mid++;   // GP11 mid-field (diagnosis)
                in_vsync = false;
                tp_hs = tp;
                prev_was_hs = true;
            } else if (w > 1.5f) {           // equalizing pulse (2.3 us)
                eq++;
                if (prev_was_hs) { known = (tp - tp_hs > 450) ? 0 : 1; tp_known = tp; }
                prev_was_hs = false;
            }
        }

        // One line at a time when it is sampled (a line takes at most about 15 us to decode; a few us more
        // when the run-in balance is measured, on the locked line and on decoding lines while searching; not measured)
        if (vbi_waiting && vbi_row < vbi_done_rows()) {
            int r = vbi_row++;
            const uint32_t *smp = vbi_buf[r];
            uint64_t now = time_us_64();
            if (r == vbi_first) {
                memset(&field, 0, sizeof field);
                field.t_us = vbi_t; field.kind = (uint8_t)vbi_type;
                for (int i = 0; i < vbi_first && i < VBI_LINES; i++) field.cls[i] = CLASS_EMPTY;   // Was skipped
            }
            if (r < VBI_LINES) {
                int light = biphase_light(smp, CC_SAMPLES);
                uint32_t code; int start;
                char kc;
                if (r >= 5 && r <= 7 && biphase_read(smp, &code, &start)) { kc = CLASS_BIPHASE; field.code[r] = code; }   // Philips codes: lines 16-18
                else if (cc_has_runin(smp)) kc = CLASS_CC;
                else if (light >= 85) kc = CLASS_WHITE;
                else if (light <= 2) kc = CLASS_EMPTY;
                else kc = CLASS_OTHER;
                field.cls[r] = kc;
                if (!cc_locked) {
                    // The search only counts lines where two bytes decode with correct parity:
                    // the player's own picture has something resembling the run-in but gives no accepted bytes
                    uint8_t s1, s2;
                    cc_line_t res = kc == CLASS_CC ? cc_read_line(smp, &s1, &s2) : CC_NO_RUNIN;
                    if (res == CC_OK && hits[vbi_type][r] < 255) hits[vbi_type][r]++;
                    if ((res == CC_OK || res == CC_PARITY_ERROR) && decoded[vbi_type][r] < 255) {
                        decoded[vbi_type][r]++;
                        uint32_t h = 0, t = 0;
                        cc_runin_balance(smp, &h, &t);
                        bal_high[vbi_type][r] += (uint16_t)h; bal_total[vbi_type][r] += (uint16_t)t;
                    }
                } else if (vbi_type == cc_type && r == cc_l) {
                    uint8_t b1, b2;
                    cc_line_t res = cc_read_line(smp, &b1, &b2);
                    n_visits++;
                    if (res != CC_NO_RUNIN) { n_runin++; field.cc = 1; cc_runin_balance(smp, &n_bal_high, &n_bal_total); }
                    if (res == CC_PARITY_ERROR) n_par++;
                    if (res == CC_NO_RUNIN || res == CC_NO_START) cc_dropped();   // The line was lost
                    if (res == CC_OK) {
                        n_ok++; field.cc = 2; t_cc_ok = now;
                        if (raw && ((b1 & 0x7F) || (b2 & 0x7F)))
                            printf("CC %02X %02X\n", b1 & 0x7F, b2 & 0x7F);
                    }
                    if (res == CC_OK || res == CC_PARITY_ERROR) {
                        if (cc_feed(b1, b2)) new_text = true;
                    }
                }
            } else {
                field.light[r - VBI_LINES] = (uint8_t)biphase_light(smp, CC_SAMPLES);
            }
            if (vbi_row == VBI_ROWS) {          // the whole field done
                vbi_waiting = false;
                if (!cc_locked) {
                    if (++search_fields == 2 * SEARCH_LOOPS) {    // three fields of each type: choose the line with the most run-ins
                        search_fields = 0;
                        int best = 0, bl = 0, bt = 0;
                        for (int tt = 0; tt < 2; tt++)
                            for (int l = 0; l < VBI_LINES; l++)
                                if (hits[tt][l] > best) { best = hits[tt][l]; bl = l; bt = tt; }
                        n_rounds++;
                        if (best >= SEARCH_LOOPS) {
                            cc_locked = true; cc_l = bl; cc_type = bt; t_cc_ok = now;
                            printf("CC found: line %d in field %c (accepted bytes in field A: %d of %d, field B: %d of %d)\n",
                                   VBI_FIRST + bl, 'A' + bt, hits[0][bl], SEARCH_LOOPS, hits[1][bl], SEARCH_LOOPS);
                        } else {
                            // The line that decoded most often; two of three decoded but not locked = weak. Only lines
                            // 20-21, where captions are (21, or 20 if the count is one off): a disc without captions can
                            // have a signal on line 19 that looks like them, and RV1 is not to be adjusted for that
                            int dbest = 0, dl = 0, dt = 0;
                            for (int tt = 0; tt < 2; tt++)
                                for (int l = CC_WEAK_FIRST - VBI_FIRST; l < VBI_LINES; l++)
                                    if (decoded[tt][l] > dbest) { dbest = decoded[tt][l]; dl = l; dt = tt; }
                            if (dbest >= SEARCH_LOOPS - 1) {
                                n_weak_rounds++;
                                n_bal_high += bal_high[dt][dl]; n_bal_total += bal_total[dt][dl];
                            }
                        }
                        memset(hits, 0, sizeof hits);
                        memset(decoded, 0, sizeof decoded); memset(bal_high, 0, sizeof bal_high); memset(bal_total, 0, sizeof bal_total);
                    }
                } else if (now - t_cc_ok > CC_GONE_US) { // no accepted bytes for 2 s: search again
                    cc_locked = false; cc_reset(); new_text = true;
                    printf("CC lost: searching again\n");
                }
                // The disc picture in this field: something on lines 19-20 and no CC-like noise on lines 15-18
                bool white_bits = field.cls[8] != CLASS_EMPTY || field.cls[9] != CLASS_EMPTY;
                bool noise = false;
                for (int l = 4; l <= 7; l++) if (field.cls[l] == CLASS_CC) noise = true;
                bool in_field = white_bits && !noise;
                if (pic_bits & (1u << (PIC_FIELDS - 1))) pic_count--;
                pic_bits = ((pic_bits << 1) | (in_field ? 1u : 0u)) & ((1u << PIC_FIELDS) - 1);
                if (in_field) pic_count++;
                if (!pic_state && pic_count >= PIC_ON) {
                    critical_section_enter_blocking(&lock);
                    pic_state = true;
                    pic_t_changed = vbi_t - (uint64_t)PIC_ON * 16683u;   // roughly when it came
                    critical_section_exit(&lock);
                } else if (pic_state && pic_count <= PIC_OFF) {
                    critical_section_enter_blocking(&lock);
                    pic_state = false;
                    pic_t_changed = vbi_t - (uint64_t)(PIC_FIELDS - PIC_OFF) * 16683u;
                    critical_section_exit(&lock);
                }
                field.disc_picture = pic_state;
                field.cc_line = cc_locked ? (int8_t)cc_l : -1;
                field.cc_type = (uint8_t)cc_type;
                if (disc_log_on) queue_try_add(&disc_log_queue, &field);
                if (show_lines && (show_lines == 2 ? vbi_type == 0 : vbi_type == 1)) {   // key y: field A, then B
                    show_lines--;
                    printf("Lines 11-21 field %c: ", 'A' + vbi_type);
                    for (int l = 0; l < VBI_LINES; l++) {
                        if (field.cls[l] == CLASS_BIPHASE) printf("%d:%06lX ", VBI_FIRST + l, (unsigned long)field.code[l]);
                        else printf("%d:%c ", VBI_FIRST + l, field.cls[l]);
                    }
                    printf(" light %d/%d/%d %%\n", field.light[0], field.light[1], field.light[2]);
                }
            }
        }

        cc_found = cc_locked;
        if (settings.caps != prev_caps) { prev_caps = settings.caps; new_text = true; }   // changed in the menu

        // New text: ask core 1 to draw (at most every 100 ms, so that roll-up does not draw for every character)
        if (new_text && !requested && time_us_64() - t_painted > 100000) {
            new_text = false;
            t_painted = time_us_64();
            cc_count = cc_text(cc_row, settings.caps);
            cc_damaged_now = cc_damaged();
            if (cc_count == 0) printf("CC: (empty)\n");
            for (int i = 0; i < cc_count; i++) printf("CC: %s\n", cc_row[i]);
            request_draw();
        }

        // Core 0 alone stops the text's DMA and PIO for the panel, also
        // without fields. With the sync gone in the middle of a field the DMA waits for its PIO, and core 1 must not write the
        // panel into the buffer the DMA still points at. So the stop and its acknowledgement come within 40 ms whether or
        // not fields come.
        if (panel_state == 1 && !panel_stopped && (!t_field || time_us_64() - t_field > PANEL_STOP_US)) {
            __dmb();
            stop_text();
            __dmb();
            panel_stopped = true;
        }

        // No sync for 0.2 s: no disc picture, and the player counts as switched off
        if (!sync_gone && t_field && time_us_64() - t_field > SYNC_GONE_US) {
            sync_gone = true;
            pic_bits = 0; pic_count = 0;
            critical_section_enter_blocking(&lock);
            pic_sync_nr++;
            if (pic_state) { pic_state = false; pic_t_changed = t_field; }
            critical_section_exit(&lock);
        }

        if (time_us_64() - window_start >= 1000000) {
            if (fields == 0) {
                printf("No vertical sync found. Check the player and the RCA input.\n");
                window_start = time_us_64();
            } else {
                write_chr = true;
            }
        }

        int ch = getchar_timeout_us(0);
        if (ch < 0) note_idle();          // only when no character waits, so that one that came in time is not a command
        if (ch >= 0 && note_key(ch)) continue;
        if (ch < 0 || ch == '\r' || ch == '\n') continue;
        switch (ch) {
            case 'x': case 'X': raw = !raw; break;
            case 'y': case 'Y': show_lines = 2; break;
            case 'j': case 'J': ir_raw = !ir_raw; printf("IR timings: %s\n", ir_raw ? "on" : "off"); break;
            case 'w': case 'W': show_ip_requested = true; break;
            case 'h': case 'H': help(); break;
            case '5': rv_test = !rv_test;
                      printf("RV1 test: %s\n", rv_test ? "on (one short line per second; 5 again for the full status line)" : "off");
                      break;
            case 'd': case 'D': case 'z': case 'Z':
                if (command) printf("Wait a moment, the previous key is not done\n");
                else command = (ch >= 'A' && ch <= 'Z') ? ch + 32 : ch;
                break;
        }
    }
}
