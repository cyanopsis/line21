// Settings saved in flash: the remote's buttons, text choice,
// appearance, automatic clock and the clock in the corner.
// Read by both cores, changed by core 1 (the menu, the web page, the player).
// Saved by core 1 a while after a change.
#pragma once
#include <stdint.h>
#include <stdbool.h>

enum { BUTTON_MENU, BUTTON_OK, BUTTON_UP, BUTTON_DOWN, BUTTON_LEFT, BUTTON_RIGHT,
       BUTTON_BACK, BUTTON_PAUSE, BUTTON_INFO, BUTTON_COUNT };
#define BUTTONS_REQUIRED 6        // the first six must be learned, the last three are optional

#define SETTINGS_LINE_DEFAULT 188   // the subtitle's default position and the menu's place (192 is too low on a CRT)
#define TEXT_OFF  (-2)
#define TEXT_CC  (-1)

typedef struct {
    uint32_t magic;
    uint32_t button[BUTTON_COUNT];   // IR code per button, 0 = not learned
    int16_t  line;                // the text's first line in the field
    int8_t   ts;                   // font family 0-2 (Modern, Teletext, VCR)
    uint8_t  yellow;                  // 0 white, 1 yellow
    uint8_t  black;                // 0 outline, 1 black box behind the text
    uint8_t  interlace;            // 1 interlace, 0 line doubling
    uint8_t  caps;             // 0 turns ALL-CAPS TEXT into normal case, 1 keeps it
    int8_t   text_choice;              // TEXT_OFF, TEXT_CC or file slot 0-15
    char     text_file[64];          // the file's name when the text choice is a file
    uint8_t  automatic;            // 1 = the clock starts and pauses by itself with the disc picture
    uint8_t  clock_visible;        // 1 = the box's clock is shown in the top right corner
    uint8_t  magic_choice;             // Magic Sync: 0 Auto, 2 Off (1 is read as Auto). Lives in
                                   // the struct's padding, which was 0 in flash: old settings give Auto.
    // The player's step after a pause (it can resume about 0.5 s further on), learned by the fingerprint.
    // The fields come after the old struct: older settings have 0xFF there, i.e. not learned.
    int16_t  pause_step_ms;         // size of the step in ms (+ = the player resumes further on)
    uint8_t  pause_step_ok;         // 1 = learned (used at Play after a pause), anything else = not learned
    // The web page's code, four digits that the box picks at random and shows in the TV menu. Older settings
    // have 0xFF here (invalid code), and then a new one is picked at startup.
    char     web_code[8];
    uint8_t  unused_127;            // may hold an old value in flash, so it is not used
    // The subtitles' size. After the old struct: older settings have 0xFF here, i.e. Normal.
    uint8_t  text_size;             // 1 = Small, anything else = Normal
    // The text's place sideways, in steps of H_STEP_PX. Lies in the struct's old padding:
    // older settings have 0 or 0xFF here, and every value outside H_POS_CENTER ± H_STEPS_MAX means centered.
    uint8_t  h_pos;                 // H_POS_CENTER + steps (- = left, + = right)
    uint8_t  spare_130[2];          // the struct's old padding (0 or 0xFF in older settings): free, not used
    // The password of the phone setup network, "K7PX4M2RHW", picked at
    // random the first time and kept through firmware updates; only the reset button's factory reset gives a new one.
    // After the old struct: older settings have 0xFF here (invalid), and then a new one is picked at startup.
    // Shown on the TV and on the logged-in web page, never printed.
    char     ap_password[16];
} settings_t;

#define H_POS_CENTER 100
#define H_STEPS_MAX  6               // ± 6 steps of 4 px = ± 24 px = ± 1.9 us: after the back porch and before the next line sync
#define H_STEP_PX    4
int settings_h_steps(void);          // -H_STEPS_MAX .. H_STEPS_MAX

extern settings_t settings;
extern volatile bool settings_changed;  // something has changed and should be saved

// Reads the settings from flash, or sets default values. Called by core 0 at startup.
void settings_load(void);

// Saves to flash (core 1 only). Returns 0, -2 on error, or -1 if writing is not allowed yet (the change stays marked).
int settings_save(void);
// Writing is allowed only after a new firmware has confirmed itself (core 1). Then
// settings_first_copy writes the first copy if there is none (a new Line21, or after a factory reset): 0 when there is a
// copy, and only then may the files be written (files_allow_writes).
void settings_allow_writes(void);
int settings_first_copy(void);

// Wi-Fi name and password in a record of its own in the settings sector (own magic "L21W"), so that
// changed settings formats do not erase them. The password is never printed.
typedef struct {
    uint32_t magic;
    char     name[33];             // SSID, at most 32 bytes
    char     password[64];            // empty = open network
    uint8_t  reserved[2];
    uint32_t chksum;
} wifi_record_t;
// The record in flash, or NULL if there is none (or it is damaged)
const wifi_record_t *wifi_record(void);
// Saves the record (core 1 only; the settings are rewritten at the same time). Returns 0, or -2 on error.
int wifi_record_save(const char *name, const char *password);
// Forgets the saved network (the page is erased, as at a factory reset; the settings,
// the PIN and the setup network's password stay). Core 1 only. Returns 0, or -2 on error.
int wifi_record_forget(void);

// The web code (the PIN code) and the reset
#define WEB_CODE_LENGTH 4      // a PIN code of 4 digits; an old 6-digit code is replaced at startup
void settings_new_web_code(void);        // new random code (saved as an ordinary change)
#define AP_PASSWORD_LENGTH 10  // 10 capital letters and digits, no hyphens
// Reset settings: appearance, the clock in the corner, automation, Magic Sync and the LED back to default. The remote,
// Wi-Fi, the PIN code, the learned step, the text choice and the files are not touched.
void settings_restore(void);

// Number of learned buttons
int settings_button_count(void);

// The button's name in English (for the TV and the web page) and for the log
const char *settings_button_name(int k);
