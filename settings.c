// Settings in flash. See settings.h.
// Two copies, each a sector of its own (SETTINGS_COPY_A and _B in files.h). A copy is
// page 0 the settings (L21B), page 1 the Wi-Fi record (L21W) and page 2 a seal with a sequence number and a CRC-32 of the
// two pages, written last. A save writes over the copy that is not in use, so the other one stays whole whatever
// happens; at startup the whole copy with the higher number is read. Without a copy (a new Line21, or after a factory
// reset) the settings are the defaults, and the first copy is written once flash may be written (settings_first_copy).
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "pico/stdlib.h"
#include "pico/flash.h"
#include "hardware/flash.h"
#include "pico/rand.h"
#include "settings.h"
#include "files.h"
#include "text.h"
#include "disc_log.h"

#define SETTINGS_MAGIC    0x4231324Cu    // "L21B" (nine buttons, automation, the clock in the corner)
#define WIFI_MAGIC 0x5731324Cu    // "L21W"

settings_t settings;
volatile bool settings_changed = false;

static const char *name_en[BUTTON_COUNT] = { "Menu", "OK", "Up", "Down", "Left", "Right", "Back", "Play/Pause", "Info" };

const char *settings_button_name(int k) { return (k >= 0 && k < BUTTON_COUNT) ? name_en[k] : "?"; }

static void standard(void) {
    memset(&settings, 0, sizeof settings);
    settings.magic = SETTINGS_MAGIC;
    settings.line = SETTINGS_LINE_DEFAULT;
    settings.interlace = 1;
    settings.text_choice = TEXT_CC;
    settings.automatic = 1;
    settings.text_size = 0;
    settings.h_pos = H_POS_CENTER;
}

int settings_h_steps(void) {
    int s = (int)settings.h_pos - H_POS_CENTER;
    return s < -H_STEPS_MAX || s > H_STEPS_MAX ? 0 : s;
}

// The web code
static bool web_code_valid(void) {
    for (int i = 0; i < WEB_CODE_LENGTH; i++) if (settings.web_code[i] < '0' || settings.web_code[i] > '9') return false;
    return settings.web_code[WEB_CODE_LENGTH] == 0;
}
static void web_code_random(void) {
    uint32_t r = get_rand_32() % 10000u;                 // 4 digits
    snprintf(settings.web_code, sizeof settings.web_code, "%04lu", (unsigned long)r);
}
// The phone setup network's password. 10 characters, capital letters
// and digits without hyphens ("K7PX4M2RHW"; with hyphens nobody knows whether they belong to the password), from 32
// characters that are not mixed up with each other (no I, O, 0 or 1): 50 bits. A saved password that does not
// pass the check is replaced by a new one at startup.
static const char ap_chars[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
static bool ap_password_valid(void) {
    for (int i = 0; i < AP_PASSWORD_LENGTH; i++) {
        char c = settings.ap_password[i];
        if (!c || !strchr(ap_chars, c)) return false;
    }
    return settings.ap_password[AP_PASSWORD_LENGTH] == 0;
}
static void ap_password_random(void) {
    const uint32_t n = sizeof ap_chars - 1;
    for (int i = 0; i < AP_PASSWORD_LENGTH; i++) {
        uint32_t r;
        do r = get_rand_32(); while (r >= 0xFFFFFFFFu / n * n);      // no bias towards the first characters if the set changes
        settings.ap_password[i] = ap_chars[r % n];
    }
    memset(settings.ap_password + AP_PASSWORD_LENGTH, 0, sizeof settings.ap_password - AP_PASSWORD_LENGTH);
}

void settings_new_web_code(void) {
    web_code_random();
    settings_changed = true;
    printf("Web code changed (the new one is shown in the menu)\n");          // the code is not printed
}

void settings_restore(void) {
    settings.line = SETTINGS_LINE_DEFAULT; settings.ts = 0; settings.yellow = 0; settings.black = 0; settings.interlace = 1; settings.caps = 0;
    settings.text_size = 0; settings.h_pos = H_POS_CENTER;
    settings.automatic = 1; settings.clock_visible = 0; settings.magic_choice = 0;
    settings_changed = true;
    printf("Settings reset (remote, Wi-Fi, web code, step and files untouched)\n");
}

// ---- The two copies ----
#define SEAL_MAGIC 0x4332314Cu    // "L21C"
typedef struct { uint32_t magic, seq, crc, check; } seal_t;   // check = ~seq
static int copy_now = -1;          // 0 = copy A, 1 = copy B, -1 = none yet (defaults; settings_first_copy)
static uint32_t copy_seq;

static uint32_t copy_offset(int i) { return i ? SETTINGS_COPY_B : SETTINGS_COPY_A; }

static bool copy_whole(int i, uint32_t *seq) {
    const uint8_t *b = (const uint8_t *)(FLASH_DATA_BASE + copy_offset(i));
    seal_t c;
    memcpy(&c, b + 2 * FLASH_PAGE_SIZE, sizeof c);
    if (c.magic != SEAL_MAGIC || c.check != ~c.seq || c.crc != file_crc32(0, b, 2 * FLASH_PAGE_SIZE)) return false;
    *seq = c.seq;
    return true;
}

static void copy_find(void) {
    uint32_t sa = 0, sb = 0;
    bool a = copy_whole(0, &sa), b = copy_whole(1, &sb);
    copy_now = a && b ? ((int32_t)(sb - sa) > 0 ? 1 : 0) : a ? 0 : b ? 1 : -1;
    copy_seq = copy_now == 1 ? sb : sa;
}

// Page 0 (the settings) or 1 (the Wi-Fi record) of the copy in use; NULL when there is no copy yet
static const void *copy_page(int page) {
    return copy_now < 0 ? NULL : (const void *)(FLASH_DATA_BASE + copy_offset(copy_now) + (uint32_t)page * FLASH_PAGE_SIZE);
}

void settings_load(void) {
    extern char __flash_binary_end;
    if ((uint32_t)&__flash_binary_end - XIP_BASE > FW_PART_SIZE)     // must fit in one firmware half (OTA)
        printf("WARNING: firmware is too large for its half of flash\n");
    copy_find();
    const settings_t *f = copy_page(0);
    if (f && f->magic == SETTINGS_MAGIC) {
        memcpy(&settings, f, sizeof settings);
        settings.text_file[sizeof settings.text_file - 1] = 0;
        if (settings.ts < 0 || settings.ts >= font_count()) settings.ts = 0;
        if (settings.line < 0 || settings.line > 200) settings.line = SETTINGS_LINE_DEFAULT;
        if (settings.text_size != 1) settings.text_size = 0;          // 0xFF from older settings = Normal
        settings.h_pos = (uint8_t)(H_POS_CENTER + settings_h_steps()); // 0 or 0xFF from older settings = centered
        if (settings.magic_choice > 2) settings.magic_choice = 0;
        if (settings.magic_choice == 1) settings.magic_choice = 0;   // 1 is not used: read as Auto
        if (settings.pause_step_ok != 1 || settings.pause_step_ms < -1500 || settings.pause_step_ms > 1500) { settings.pause_step_ok = 0; settings.pause_step_ms = 0; }
        printf("Settings read from flash (%s, %d buttons learned)\n", copy_now ? "copy B" : "copy A",
               settings_button_count());
    } else {
        standard();
        printf("No saved settings: default values\n");
    }
    if (!web_code_valid()) {                                         // The first time or after a reset
        web_code_random();
        settings_changed = true;
        printf("New PIN code picked at random (shown on the TV at startup and in the menu)\n");
    }
    if (!ap_password_valid()) {                                      // the first time, after a reset or from older settings
        ap_password_random();
        settings_changed = true;
        printf("New password picked at random for the phone setup network (shown on the TV and the web page)\n");
    }
}

int settings_button_count(void) {
    int n = 0;
    for (int i = 0; i < BUTTON_COUNT; i++) if (settings.button[i]) n++;
    return n;
}

// A copy: page 0 = the settings, page 1 = the Wi-Fi record, page 2 = the seal. All are written every time.
// The buffer is on the caller's stack (core 1), not in RAM all the time.
typedef struct { uint32_t offset; const uint8_t *data; uint32_t length; } job_t;
static void erase_cb(void *p) { const job_t *j = p; flash_range_erase(j->offset, FLASH_SECTOR_SIZE); }
static void write_cb(void *p) { const job_t *j = p; flash_range_program(j->offset, j->data, j->length); }

static bool may_write;                // not before a new firmware has confirmed itself (see settings_first_copy)
void settings_allow_writes(void) { may_write = true; }

static int write_sector(const void *wifi_page) {
    if (!may_write) return -2;
    uint8_t sides[2 * FLASH_PAGE_SIZE];
    int target = copy_now == 0 ? 1 : 0;    // never the copy in use
    uint32_t seq = copy_now < 0 ? 1 : copy_seq + 1;
    // Up to three tries from the same image in RAM. A later try must not read
    // the Wi-Fi page back from flash: after an erase that worked and a write that failed it would be empty.
    // The Wi-Fi page comes from the copy in use, which is never the one erased here.
    int error = 1;
    for (int i = 0; i < 3 && error; i++) {
        memset(sides, 0xFF, sizeof sides);
        memcpy(sides, &settings, sizeof settings);
        if (wifi_page) memcpy(sides + FLASH_PAGE_SIZE, wifi_page, FLASH_PAGE_SIZE);   // NULL: no record (stays 0xFF)
        seal_t c = { SEAL_MAGIC, seq, file_crc32(0, sides, sizeof sides), ~seq };
        job_t pages = { copy_offset(target), sides, 2 * FLASH_PAGE_SIZE };
        error = flash_run(erase_cb, &pages) != PICO_OK || flash_run(write_cb, &pages) != PICO_OK;
        if (!error) {                      // the seal last: until it is there, the copy in use is the one read
            memset(sides, 0xFF, FLASH_PAGE_SIZE);
            memcpy(sides, &c, sizeof c);
            job_t seal = { copy_offset(target) + 2 * FLASH_PAGE_SIZE, sides, FLASH_PAGE_SIZE };
            uint32_t got;
            error = flash_run(write_cb, &seal) != PICO_OK || !copy_whole(target, &got) || got != seq;
        }
        if (error) printf("Settings: writing copy %c failed (try %d of 3)\n", target ? 'B' : 'A', i + 1);
    }
    memset(sides, 0, sizeof sides);                   // the password does not remain on the stack
    __asm__ volatile ("" :: "r"(sides) : "memory");   // keeps the compiler from dropping the memset above
    if (error) return -2;
    copy_now = target;
    copy_seq = seq;
    return 0;
}

static const void *wifi_page_now(void) { return copy_page(1); }

int settings_save(void) {
    _Static_assert(sizeof(settings_t) <= FLASH_PAGE_SIZE, "settings_t does not fit in a page");
    _Static_assert(sizeof(wifi_record_t) <= FLASH_PAGE_SIZE, "wifi_record_t does not fit in a page");
    _Static_assert(offsetof(settings_t, text_size) == 128 && offsetof(settings_t, h_pos) == 129 &&
                   offsetof(settings_t, ap_password) == 132 && sizeof(settings_t) == 148,
                   "settings_t's layout changed: older saved settings would be read wrongly");
    if (!may_write) return -1;                        // saved later (the change stays marked)
    settings_changed = false;
    if (write_sector(wifi_page_now()) != 0) return -2;   // the Wi-Fi record as it is
    printf("Settings saved\n");
    return 0;
}

// The first copy, written from the settings in RAM (defaults and a new PIN) before anything else is
// written to flash. 0 when there is a copy.
int settings_first_copy(void) {
    if (copy_now >= 0) return 0;
    settings_changed = false;
    int r = write_sector(NULL);
    if (r) { settings_changed = true; return r; }
    printf("Settings: first copy written\n");
    return 0;
}

int wifi_record_forget(void) {
    uint8_t empty[FLASH_PAGE_SIZE];
    memset(empty, 0xFF, sizeof empty);                // no record: wifi_record() returns NULL, as after a factory reset
    settings_changed = false;                         // the settings are rewritten with it
    int r = write_sector(empty);
    if (r == 0) printf("Wi-Fi: the saved network was forgotten\n");
    return r;
}

// ---- the Wi-Fi record ----
static uint32_t wifi_sum(const wifi_record_t *w) {
    const uint8_t *b = (const uint8_t *)w;
    uint32_t s = 2166136261u;                          // FNV-1a over everything except the sum
    for (size_t i = 0; i < offsetof(wifi_record_t, chksum); i++) { s ^= b[i]; s *= 16777619u; }
    return s;
}

const wifi_record_t *wifi_record(void) {
    const wifi_record_t *w = (const wifi_record_t *)wifi_page_now();
    if (!w || w->magic != WIFI_MAGIC || w->chksum != wifi_sum(w) || !w->name[0] || w->name[sizeof w->name - 1] ||
        w->password[sizeof w->password - 1]) return NULL;
    return w;
}

int wifi_record_save(const char *name, const char *password) {
    uint8_t page[FLASH_PAGE_SIZE];
    memset(page, 0xFF, sizeof page);
    wifi_record_t *w = (wifi_record_t *)page;
    memset(w, 0, sizeof *w);
    w->magic = WIFI_MAGIC;
    snprintf(w->name, sizeof w->name, "%s", name);
    snprintf(w->password, sizeof w->password, "%s", password ? password : "");
    w->chksum = wifi_sum(w);
    int r = write_sector(page);
    memset(page, 0, sizeof page);
    if (r == 0) {                                     // the password is never printed; the name stays out of the Line21 log
        settings_changed = false;
        disc_log_quiet(true); printf("Wi-Fi: network %s saved in flash\n", name); disc_log_quiet(false);
    }
    return r;
}
