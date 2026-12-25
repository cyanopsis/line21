// The menu on the TV and learning the remote. See menu.h.
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "pico/stdlib.h"
#include "menu.h"
#include "settings.h"
#include "player.h"
#include "text.h"
#include "web.h"
#include "selftest.h"

#define LEARN_US    60000000   // learning is aborted after 60 s without a key press
#define REP_START_US 400000     // a held-down arrow repeats after 0.4 s ...
#define REP_RATE_US  120000     // ... and then every 0.12 s
#define STEP_TIME_US  1500000    // the time adjustment: the next, larger step after 1.5 s of holding the button
#define ADJ_SHOWN_US 2000000   // the message about the adjustment is shown for 2 s; the sum starts over when it has disappeared
#define KB_CLOSE_US  120000000  // the keyboard closes after 2 min without a key press
#define INFO_S       8          // Info's rows are shown for 8 s; the clock stays until Info or Back

// The order of the items. Right goes to the next item (1 → 2), Left to the previous (1 → the last). Clock on screen,
// Auto start/pause, Record CC, Lines and CC in capitals are only on the web page.
enum { M_TEXT, M_MAGIC, M_POSITION, M_FONT, M_SIZE, M_COLOR, M_BACKGROUND, M_SET, M_REMOTE, M_WIFI, M_NETWORK, M_SELFTEST, M_COUNT };

static bool is_open = false;
static int val = M_TEXT;
static uint64_t t_active = 0, t_drawn = 0;
static uint64_t t_press = 0, t_rep = 0;     // when the button was last pressed / repeated

// Set the clock: hours, minutes and seconds are changed one at a time
static bool set_mode = false;
static int set_field = 1;                   // 0 hours, 1 minutes, 2 seconds

// Position is adjusted in a mode of its own: OK starts it, the four arrows move the text
// (Up/Down 4 lines, Left/Right 4 px), OK keeps the new place and Back or Menu puts the text back where it was
static bool pos_mode = false;
static int16_t pos_line0;
static uint8_t pos_h0;
// Leaves the mode without keeping the new place (Back, Menu, or the menu closed by learning or the Wi-Fi list).
// Nothing is saved while the mode runs (menu_position_running), so flash still holds the old place.
static void pos_undo(void) {
    if (!pos_mode) return;
    pos_mode = false;
    settings.line = pos_line0;
    settings.h_pos = pos_h0;
}

static int32_t adj_sum;                  // the adjustment as long as the message is shown
static uint64_t t_adj;

// The large panel (the network list and the keyboard)
static bool kb_open = false;
static panel_t pan;

static int learn_step = -1;                    // -1 = no learning
static bool learn_first;                       // started by itself: Line21 has neither a remote nor a Wi-Fi network yet

static uint32_t learn_code[BUTTON_COUNT];
static char learn_info[96];

bool menu_is_open(void) { return is_open; }
uint32_t menu_idle_ms(void) { return (uint32_t)((time_us_64() - t_active) / 1000u); }   // since the last key
// The menu is in a fixed place, except when Position is chosen: then it follows the subtitle's place as a preview
bool menu_shows_position(void) { return is_open && !set_mode && val == M_POSITION; }
bool menu_position_running(void) { return pos_mode; }   // no settings are saved meanwhile
// On Font and Text size the menu is drawn in the subtitles' font, as a preview (otherwise always in Modern);
// also on Color and Background, the other choices about how the subtitles look
bool menu_shows_font(void) {
    return is_open && !set_mode && (val == M_FONT || val == M_SIZE || val == M_COLOR || val == M_BACKGROUND);
}

// ---- the large panel: the network list and the keyboard ----
static uint32_t pan_version = 1;              // increases at every change (core 1 redraws when it changes)
static void pan_changed(void) { pan_version++; t_active = time_us_64(); }
uint32_t menu_panel_version(void) { return pan_version; }
bool menu_panel(panel_t *dst) {
    if (!kb_open) return false;
    if (dst) *dst = pan;
    return true;
}
bool menu_panel_open(void) { return kb_open; }

static bool wifi_from_menu;       // the list was opened from the menu, so Back goes back there

static void pan_close(const char *reason) {
    kb_open = false;
    wifi_from_menu = false;
    memset(pan.text, 0, sizeof pan.text);          // the password does not remain in memory
    pan_changed();
    printf("Panel: closed (%s)\n", reason);
}

static void kb_begin(const char *title) {
    pan.kind = PANEL_KEYBOARD;
    snprintf(pan.title, sizeof pan.title, "%s", title);
    memset(pan.text, 0, sizeof pan.text);
    pan.screen = 0; pan.row = 0; pan.col = 0; pan.hide = 0;
    pan_changed();
}

// ---- The network list ----
static bool wifi_scan_flag, wifi_connect_flag;
// "Forget saved network" asks once: OK again forgets, any other key keeps it (the row below the list says so)
static bool forget_confirm;
static char info_before[64];
static void forget_cancel(void) {
    if (!forget_confirm) return;
    forget_confirm = false;
    snprintf(pan.info, sizeof pan.info, "%s", info_before);
    pan_version++;                                    // the row below the list is redrawn, also after a key that does nothing
}
static char chosen_name[33], chosen_password[KB_TEXT_MAX + 1];

void menu_wifi_open(void) {
    memset(&pan, 0, sizeof pan);
    pan.kind = PANEL_LIST;
    snprintf(pan.title, sizeof pan.title, "Choose Wi-Fi network");
    snprintf(pan.info, sizeof pan.info, "Searching…");
    pan.forget = wifi_forget_possible();             // a saved network can be forgotten here
    forget_confirm = false;
    kb_open = true;
    pos_undo();
    is_open = false;
    wifi_scan_flag = true;
    pan_changed();
    printf("Wi-Fi: network list opened, scanning\n");
}

bool menu_wifi_scan_requested(void) { bool b = wifi_scan_flag; wifi_scan_flag = false; return b; }

// A hit from the scan: the same name once (strongest signal), sorted by signal, at most PANEL_NET_MAX
void menu_wifi_found(const char *name, int rssi, bool open_net) {
    if (!kb_open || pan.kind != PANEL_LIST || !name[0]) return;
    int step = rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
    int i;
    for (i = 0; i < pan.n; i++) if (strcmp(pan.nets[i].name, name) == 0) break;
    if (i < pan.n) { if (step <= pan.nets[i].step) return; }      // already present with an equally strong signal
    else if (pan.n < PANEL_NET_MAX) i = pan.n++;
    else {                                                        // full: replace the weakest if the new one is stronger
        i = pan.n - 1;
        if (step <= pan.nets[i].step) return;
    }
    snprintf(pan.nets[i].name, sizeof pan.nets[i].name, "%s", name);
    pan.nets[i].step = (int8_t)step;
    pan.nets[i].open_net = open_net;
    for (; i > 0 && pan.nets[i].step > pan.nets[i - 1].step; i--) {   // strongest first
        panel_network_t t = pan.nets[i]; pan.nets[i] = pan.nets[i - 1]; pan.nets[i - 1] = t;
    }
    pan.selected = 0; pan.first = 0;
    forget_cancel();                                              // the highlight left the row
    pan_version++;                                                // no button: t_active is not changed
}

void menu_wifi_done(bool ok) {
    if (!kb_open || pan.kind != PANEL_LIST) return;
    forget_confirm = false;
    if (!ok) snprintf(pan.info, sizeof pan.info, "Search failed · Search again");
    else if (!pan.n) snprintf(pan.info, sizeof pan.info, "No networks found · Search again");
    else snprintf(pan.info, sizeof pan.info, "OK select \xC2\xB7 Back cancel");
    pan_version++;
    printf("Wi-Fi: scan done, %d networks\n", pan.n);
}

// The keyboard's OK on a password, or an open network: core 1 saves and connects (line21.c)
static void wifi_choose(const char *password) {
    snprintf(chosen_password, sizeof chosen_password, "%s", password);
    wifi_connect_flag = true;
    char r1[64];
    snprintf(r1, sizeof r1, "Connecting to %s…", chosen_name);
    pan_close("network chosen");
    show_message(r1, NULL, 15);
}

bool menu_wifi_connect_requested(char name[33], char password[KB_TEXT_MAX + 1]) {
    if (!wifi_connect_flag) return false;
    wifi_connect_flag = false;
    memcpy(name, chosen_name, 33);
    memcpy(password, chosen_password, KB_TEXT_MAX + 1);
    memset(chosen_password, 0, sizeof chosen_password);
    return true;
}

static bool list_button(int k) {
    int rows = pan.n + 1 + pan.forget;                           // the networks, Search again (and Forget)
    if (forget_confirm && k == BUTTON_BACK) { forget_cancel(); pan_changed(); return true; }   // keeps it, the list stays
    if (k != BUTTON_OK) forget_cancel();
    switch (k) {
        case BUTTON_UP: case BUTTON_DOWN:
            pan.selected = (uint8_t)((pan.selected + (k == BUTTON_DOWN ? 1 : rows - 1)) % rows);
            if (pan.selected < pan.first) pan.first = pan.selected;
            if (pan.selected >= pan.first + PANEL_LIST_ROWS) pan.first = (uint8_t)(pan.selected - PANEL_LIST_ROWS + 1);
            break;
        case BUTTON_OK:
            if (pan.selected == pan.n) { menu_wifi_open(); return true; }   // search again
            if (pan.selected == pan.n + 1) {                              // forget the saved network
                if (!forget_confirm) {
                    forget_confirm = true;
                    snprintf(info_before, sizeof info_before, "%s", pan.info);
                    snprintf(pan.info, sizeof pan.info, "OK again forgets \xC2\xB7 Back keeps");
                    break;
                }
                forget_confirm = false;
                pan_close("network forgotten");
                wifi_forget_request();                    // core 1; the TV then says how to set up Wi-Fi again
                show_message("Forgetting the network…", NULL, 3);
                return true;
            }
            snprintf(chosen_name, sizeof chosen_name, "%s", pan.nets[pan.selected].name);
            if (pan.nets[pan.selected].open_net) { wifi_choose(""); return true; }
            {
                char title[64];
                snprintf(title, sizeof title, "Password for %s", chosen_name);
                kb_begin(title);
            }
            return true;
        case BUTTON_BACK: case BUTTON_MENU: {
            bool to_menu = k == BUTTON_BACK && wifi_from_menu;
            pan_close(k == BUTTON_BACK ? "Back" : "Menu");
            show_message("Wi-Fi unchanged", NULL, 2);
            // Back goes back to the menu on Wi-Fi, as in Set clock and Position; Menu closes
            if (to_menu) { is_open = true; val = M_WIFI; }
            return true;
        }
        default: return false;
    }
    pan_changed();
    return true;
}

// ---- The keyboard ----
// Up and down: the nearest key on the row above or below, counted from the middle of the highlighted one
static void kb_switch_row(int step) {
    int x0, x1, y;
    kb_key(pan.screen, pan.row, pan.col, &x0, &x1, &y);
    int middle = (x0 + x1) / 2, n = kb_rows(pan.screen);
    pan.row = (int8_t)((pan.row + step + n) % n);
    int best = 0, best_dist = 1 << 30;
    for (int k = 0; k < kb_keys(pan.screen, pan.row); k++) {
        kb_key(pan.screen, pan.row, k, &x0, &x1, &y);
        int d = (x0 + x1) / 2 - middle;
        if (d < 0) d = -d;
        if (d < best_dist) { best_dist = d; best = k; }
    }
    pan.col = (int8_t)best;
}

static void kb_ok(void) {
    size_t n = strlen(pan.text);
    if (!kb_is_lower(pan.screen, pan.row)) {
        if (n < KB_TEXT_MAX) { pan.text[n] = kb_char(pan.screen, pan.row, pan.col); pan.text[n + 1] = 0; }
        return;
    }
    switch (pan.col) {
        case KB_ABC: case KB_ABC_UPPER: case KB_123:              // change screen, stay on the tab
            pan.screen = pan.col;
            pan.row = (int8_t)(kb_rows(pan.screen) - 1);
            break;
        case KB_SPACE:  if (n < KB_TEXT_MAX) { pan.text[n] = ' '; pan.text[n + 1] = 0; } break;
        case KB_HIDE:   pan.hide = !pan.hide; break;
        case KB_DELETE: if (n) pan.text[n - 1] = 0; break;
        case KB_OK:
            if (!n) { show_message("Enter password first", NULL, 2); break; }
            if (n < 8) { show_message("Password too short", "Min. 8 characters", 3); break; }
            wifi_choose(pan.text);                                  // the password is never printed
            break;
    }
}

static bool kb_button(int k) {
    if (pan.kind == PANEL_LIST) return list_button(k);
    int n = kb_keys(pan.screen, pan.row);
    switch (k) {
        case BUTTON_LEFT: pan.col = (int8_t)((pan.col + n - 1) % n); break;
        case BUTTON_RIGHT:   pan.col = (int8_t)((pan.col + 1) % n); break;
        case BUTTON_UP:     kb_switch_row(-1); break;
        case BUTTON_DOWN:     kb_switch_row(1); break;
        case BUTTON_OK:      kb_ok(); if (!kb_open) return true; break;
        case BUTTON_BACK: case BUTTON_MENU:                     // back to the list (search again)
            memset(pan.text, 0, sizeof pan.text);
            menu_wifi_open();
            return true;
        default: return false;                                    // Pause and Clock do nothing while the panel is shown
    }
    pan_changed();
    return true;
}
bool menu_learn_running(void) { return learn_step >= 0; }

static void time_str(uint32_t ms, char *dst, size_t max) {
    snprintf(dst, max, "%lu:%02lu:%02lu", (unsigned long)(ms / 3600000u), (unsigned long)(ms / 60000u % 60u),
             (unsigned long)(ms / 1000u % 60u));
}

// ---- Learning ----
static void learn_begin(bool first) {
    learn_first = first;
    learn_step = 0;
    memset(learn_code, 0, sizeof learn_code);
    learn_info[0] = 0;
    pos_undo();
    is_open = false;
    t_active = time_us_64();
    printf("Learning the remote: press the button that should be %s\n", settings_button_name(0));
}
void menu_learn(void) { learn_begin(false); }
void menu_learn_first(void) { learn_begin(true); }

// Line21's button was pressed: the phone setup network's name and password must be seen on the TV, and
// the dashboard's buttons and the saving of settings must work. The old buttons (or none) apply.
void menu_learn_stop(void) {
    if (learn_step < 0) return;
    learn_step = -1;
    printf("Learning stopped: Line21's button was pressed\n");
}

static void learn_button(uint32_t code, const ir_event_t *h) {
    int k = learn_step;
    if (k >= BUTTONS_REQUIRED && code == learn_code[BUTTON_OK]) {          // optional button: OK skips
        learn_code[k] = 0;
        printf("Learning: %s skipped\n", settings_button_name(k));
    } else {
        for (int i = 0; i < k; i++)
            if (learn_code[i] == code) {
                snprintf(learn_info, sizeof learn_info, "%s is taken · try another", settings_button_name(i));
                printf("Learning: the button is already %s, press another one\n", settings_button_name(i));
                return;
            }
        learn_code[k] = code;
        printf("Learning: %s = code %08lX (%s, %d bits, data %llX)\n", settings_button_name(k),
               (unsigned long)code, ir_prot_name(h->ram.prot), h->ram.bits, (unsigned long long)h->ram.data);
    }
    learn_info[0] = 0;
    learn_step++;
    if (learn_step == BUTTON_COUNT) {
        memcpy(settings.button, learn_code, sizeof settings.button);
        settings_changed = true;
        learn_step = -1;
        char r2[64];
        snprintf(r2, sizeof r2, "%d buttons learned", settings_button_count());
        printf("Learning done: %d buttons. Saved in flash.\n", settings_button_count());
        show_message("Remote saved", r2, 4);
    } else {
        printf("Learning: press the button that should be %s%s\n", settings_button_name(learn_step),
               learn_step >= BUTTONS_REQUIRED ? " (or OK to skip)" : "");
    }
}

// ---- The menu ----
// The Info button shows the clock in the corner and two rows in
// the menu's panel: what is shown (the file, the side) and how it goes (Magic Sync, CC, the adjustment).
// Info again or Back closes it. The clock on the TV all the time is set with Clock on screen on the web page.
static uint32_t info_msg;                    // the message number while Info's rows are shown (message_shown())
static bool info_on;                         // Info is on: the clock in the corner until Info or Back
static uint32_t ok_msg;                      // the message number of "Subtitles hidden/shown"
static bool subs_hidden_by_user = false;     // OK with the menu closed

bool menu_subtitles_hidden(void) { return subs_hidden_by_user; }
// The web page's "Show on TV", the same as OK with the menu closed
void menu_set_subtitles_hidden(bool hide) {
    if (hide == subs_hidden_by_user) return;
    subs_hidden_by_user = hide;
    printf("Subtitles %s from the web page\n", hide ? "hidden" : "shown");
    show_message(hide ? "Subtitles hidden" : "Subtitles shown", hide ? "OK to show" : NULL, 2);
    ok_msg = message_shown();                          // as with OK: the next OK toggles again, it does not only close the sign
}
bool menu_info_on(void) { return info_on; }             // the status dot is shown while Info is on

static bool info_showing(void) { return info_msg && message_shown() == info_msg; }

static void info_close(void) {
    if (info_showing()) hide_message();
    info_msg = 0;
    info_on = false;
    player_corner_hide();
}

// Info's two rows, from the same state as the status dot (updated while Info is shown)
static void info_rows(char r1[128], char r2[128]) {
    player_info_t i;
    player_get_info(&i);
    if (i.source == TEXT_OFF) snprintf(r1, 128, "Subtitles off");
    else if (i.source == TEXT_CC) snprintf(r1, 128, "Closed captions from disc");
    else {
        // The file's name only: the sides Magic Sync has learned do not say which side is playing; a file's page in Files shows what is learned
        const char *name = player_source_name();
        int len = (int)strlen(name);                 // the panel is narrow: the name without ".srt"
        if (len > 4 && !strcasecmp(name + len - 4, ".srt")) len -= 4;
        snprintf(r1, 128, "%.*s", len, name);
    }
    // Row 2 in order of importance (the panel cuts the end with "…"; the adjustment is left out whole): shown or
    // hidden (OK), sync, CC when not good, the adjustment
    const char *cc = web_cc_state();             // "searching", "found", "weak", "none"
    const char *cc_text = !strcmp(cc, "found") ? "" : !strcmp(cc, "weak") ? "CC weak"
                        : !strcmp(cc, "none") ? "No captions" : "Searching for CC";   // short: row 2 is cut at 504 px
    const char *sync;
    char adj[32] = "";
    int32_t a = i.adjust_ms < 0 ? -i.adjust_ms : i.adjust_ms;
    if (i.source != TEXT_OFF && a >= 100) {     // + = the clock forward = the text earlier
        if (a < 60000) snprintf(adj, sizeof adj, "Text %ld.%ld s %s", (long)(a / 1000), (long)(a / 100 % 10),
                                i.adjust_ms > 0 ? "earlier" : "later");
        else snprintf(adj, sizeof adj, "Text %ld:%02ld %s", (long)(a / 60000), (long)(a / 1000 % 60),
                      i.adjust_ms > 0 ? "earlier" : "later");
    }
    r2[0] = 0;
    // A pause you made yourself is said first (sync_view gives no word then)
    bool paused = sync_view(&sync) == DOT_PAUSE;
    const char *shown = i.source == TEXT_OFF ? "" : paused ? (subs_hidden_by_user ? "Subtitles hidden, paused" : "Subtitles paused")
                      : subs_hidden_by_user ? "Subtitles hidden" : "Subtitles shown";
    const char *cc_part = i.source < 0 && !cc_text[0] ? "CC good" : cc_text;
    // CC before adj: it explains a red dot. Weak CC also comes before the sync word, which can be as long as
    // "Confirming sync", so that the reason for the red dot is not the part that is cut
    bool weak = !strcmp(cc, "weak");
    const char *part[4] = { shown, weak ? cc_part : sync, weak ? sync : cc_part, adj };
    // The adjustment is left out when it does not fit whole (the dashboard's Timing shows it), so that "Magic Sync paused"
    // is not cut; the other parts are cut, so a partly shown "CC w…" still explains a red dot
    for (int k = 0; k < 4; k++) {
        if (!part[k][0]) continue;
        size_t n = strlen(r2);
        snprintf(r2 + n, 128 - n, "%s%s", n ? " · " : "", part[k]);
        if (k == 3 && n && text_width(0, r2) > MENU_W - 24) r2[n] = 0;   // Info is drawn in font 0, room as in text.c
    }
}

static void info_show(void) {
    char r1[128], r2[128];
    info_rows(r1, r2);
    show_message(r1, r2, INFO_S);
    info_msg = message_shown();
    info_on = true;
    player_corner_show(2000);                    // kept up by menu_tick while info_on
}

static void info_refresh(void) {                 // every second while Info's rows are shown
    static uint64_t t;
    if (!info_showing() || time_us_64() - t < 1000000u) return;
    t = time_us_64();
    char r1[128], r2[128];
    info_rows(r1, r2);
    update_message(info_msg, r1, r2);
}

static void info_button(void) {
    if (info_on && (info_showing() || !settings.clock_visible)) info_close();
    else info_show();                            // with Clock on screen: Info shows the rows again
}

// The time runs while you set it, and Up/Down moves the clock directly (the texts follow).
// OK closes, Back or Menu undoes. set_sum = how much the clock has been moved.
static int32_t set_sum;

static void set_begin(void) {
    player_info_t i;
    player_get_info(&i);
    if (i.mode == CLOCK_STOP) player_set_time(0, 0);   // starts the clock (paused if the disc picture is not visible)
    set_sum = 0;
    set_field = 2;
    set_mode = true;
}

static void set_move(int32_t ms) {
    player_info_t a, b;
    player_get_info(&a);
    player_adjust(ms);
    player_get_info(&b);
    set_sum += (int32_t)b.clock_ms - (int32_t)a.clock_ms;
}

// Buttons while the clock is being set. Returns true if the panel should be redrawn.
static bool set_button(int k) {
    static const int32_t step[3] = { 3600000, 60000, 1000 };
    switch (k) {
        case BUTTON_UP:     set_move(step[set_field]); break;
        case BUTTON_DOWN:     set_move(-step[set_field]); break;
        case BUTTON_LEFT: set_field = (set_field + 2) % 3; break;
        case BUTTON_RIGHT:   set_field = (set_field + 1) % 3; break;
        case BUTTON_OK: {
            set_mode = false;
            is_open = false;
            player_info_t i; char t[24];
            player_get_info(&i);
            time_str(i.clock_ms, t, sizeof t);
            show_message("Clock set", t, 2);
            if (set_sum) player_clock_as_player();   // the clock now follows the player's time
            break;
        }
        case BUTTON_MENU: case BUTTON_BACK:
            set_mode = false;
            if (set_sum) { player_adjust(-set_sum); show_message("Clock unchanged", NULL, 2); }
            break;
        default: return false;
    }
    return true;
}

static void pos_begin(void) {
    pos_line0 = settings.line;
    pos_h0 = settings.h_pos;
    pos_mode = true;
}

// Buttons while the position is adjusted. Returns true if the menu should be redrawn.
static bool pos_button(int k) {
    switch (k) {
        case BUTTON_UP: case BUTTON_DOWN: {
            int line = settings.line + (k == BUTTON_UP ? -4 : 4);      // a lower line number = higher on the screen
            if (line < 0) line = 0;
            if (line > MAX_LINE) line = MAX_LINE;
            settings.line = (int16_t)line;
            break;
        }
        case BUTTON_LEFT: case BUTTON_RIGHT: {
            int s = settings_h_steps() + (k == BUTTON_RIGHT ? 1 : -1);
            if (s < -H_STEPS_MAX) s = -H_STEPS_MAX;
            if (s > H_STEPS_MAX) s = H_STEPS_MAX;
            settings.h_pos = (uint8_t)(H_POS_CENTER + s);
            break;
        }
        case BUTTON_OK:                                   // kept: saved like any other change (3 s after the menu closes)
            pos_mode = false;
            if (settings.line != pos_line0 || settings.h_pos != pos_h0) {
                settings_changed = true;
                printf("Position: line %d, %d px sideways\n", settings.line, settings_h_steps() * H_STEP_PX);
            }
            break;
        case BUTTON_MENU: case BUTTON_BACK: pos_undo(); break;   // undone: the text goes back to where it was
        default: return false;
    }
    return true;
}

static void change(int step) {                       // Up/Down on an item
    switch (val) {
        case M_TEXT:       if (step > 0) player_next_source(); else player_prev_source(); break;
        case M_MAGIC:       player_magic_choice(settings.magic_choice == 2 ? 0 : 2); break;   // Auto or Off
        case M_FONT:   settings.ts = (int8_t)((settings.ts + step + font_count()) % font_count());
                           settings_changed = true; break;
        case M_SIZE:   settings.text_size = settings.text_size == 1 ? 0 : 1; settings_changed = true; break;
        case M_COLOR:       settings.yellow = !settings.yellow; settings_changed = true; break;
        case M_BACKGROUND:   settings.black = !settings.black; settings_changed = true; break;
        default: break;
    }
}

static void ok(void) {
    switch (val) {
        case M_SET: set_begin(); break;
        case M_POSITION: pos_begin(); break;
        case M_MAGIC: is_open = false; player_magic_sync(); break;
        case M_REMOTE: menu_learn(); break;
        case M_WIFI: menu_wifi_open(); wifi_from_menu = true; break;
        case M_SELFTEST: is_open = false; selftest_start(); break;
        default: is_open = false; break;            // OK on a value closes the menu
    }
}

static int button_for(uint32_t code) {
    for (int k = 0; k < BUTTON_COUNT; k++) if (settings.button[k] && settings.button[k] == code) return k;
    return -1;
}

static bool button(int k, bool repeat, uint64_t now);

// A button while the self test runs. Back ends the test and opens the menu again on Self test
static bool selftest_key(uint32_t code, int k) {
    bool redraw = selftest_button(code, k);
    if (selftest_take_back()) { is_open = true; val = M_SELFTEST; t_active = time_us_64(); }
    return redraw;
}

bool menu_ir(const ir_event_t *h) {
    uint64_t now = time_us_64();
    if (learn_step >= 0) {
        if (h->repeat) return false;
        t_active = now;
        learn_button(h->code, h);
        return true;
    }
    int k = button_for(h->code);
    if (selftest_running()) return h->repeat ? false : selftest_key(h->code, k);   // any remote counts
    if (k < 0) return false;                       // another remote, or a button that is not used
    return button(k, h->repeat, now);
}

// The web page's remote buttons: the same as a short press on the remote
bool menu_button(int k) {
    if (k < 0 || k >= BUTTON_COUNT || learn_step >= 0) return false;   // learning requires the real remote
    if (selftest_running()) return selftest_key(0, k);
    return button(k, false, time_us_64());
}

static bool button(int k, bool repeat, uint64_t now) {
    bool arrow = k == BUTTON_UP || k == BUTTON_DOWN || k == BUTTON_LEFT || k == BUTTON_RIGHT;
    if (repeat) {
        if (!arrow || now - t_press < REP_START_US || now - t_rep < REP_RATE_US) return false;
        // The time adjustment with large steps repeats more calmly, so that it can be followed
        if (!is_open && (k == BUTTON_LEFT || k == BUTTON_RIGHT) && now - t_press >= 4 * STEP_TIME_US && now - t_rep < 300000) return false;
        t_rep = now;
    } else {
        t_press = now;
        t_rep = now;
    }
    t_active = now;
    if (kb_open) return kb_button(k);                // The keyboard takes all buttons
    if (k == BUTTON_INFO && !set_mode && !is_open) {
        if (!player_side_ask_shown()) info_button();                  // not over "Restart from the beginning?": OK must answer what is shown
        return true;
    }
    if (is_open && set_mode) return set_button(k);
    if (is_open && pos_mode) return pos_button(k);
    if (!is_open) {
        player_info_t i;
        if (k == BUTTON_OK && player_side_ask_shown()) { player_side_change(); return true; }   // "Restart from the beginning?" answered (only while shown)
        if (k == BUTTON_BACK && player_side_ask()) { player_side_decline(); return true; }   // Back answers no
        if (k == BUTTON_BACK && info_on && (info_showing() || !settings.clock_visible)) { info_close(); return true; }   // Back closes Info
        switch (k) {
            case BUTTON_MENU: if (info_on) info_close(); is_open = true; val = M_TEXT; return true;
            case BUTTON_OK:                                                  // OK hides or shows the subtitles
                if (message_shown() && message_shown() != ok_msg) {           // a sign on the screen (e.g. after Up/Down): OK closes it
                    if (info_showing()) info_msg = 0;                         // Info's rows close, the clock stays
                    hide_message();
                    return true;
                }
                subs_hidden_by_user = !subs_hidden_by_user;
                printf("Subtitles %s with OK\n", subs_hidden_by_user ? "hidden" : "shown");
                if (subs_hidden_by_user) show_message("Subtitles hidden", "OK to show", 2);
                else show_message("Subtitles shown", NULL, 2);
                ok_msg = message_shown();
                return true;
            case BUTTON_UP:     player_next_source(); return true;
            case BUTTON_DOWN:     player_prev_source(); return true;
            case BUTTON_LEFT: case BUTTON_RIGHT:
                player_get_info(&i);
                if (i.mode == CLOCK_STOP) { show_message("Start subtitles first", settings.button[BUTTON_PAUSE] ? "Press Play/Pause" : "Start on web page", 2); return true; }
                {
                    // If the button is held in the steps get larger: 0.5 s, 1 s, 5 s, 10 s, 30 s, 1 min, 5 min
                    static const int32_t step[] = { 500, 1000, 5000, 10000, 30000, 60000, 300000 };
                    static const char *name[] = { "0.5 s", "1 s", "5 s", "10 s", "30 s", "1 min", "5 min" };
                    int n = (int)((now - t_press) / STEP_TIME_US);
                    if (n > 6) n = 6;
                    if (now - t_adj > ADJ_SHOWN_US) adj_sum = 0;   // the message had disappeared: new sum
                    uint32_t before = i.clock_ms;
                    player_adjust(k == BUTTON_RIGHT ? step[n] : -step[n]);
                    char r1[32], r2[48];
                    player_get_info(&i);
                    adj_sum += (int32_t)i.clock_ms - (int32_t)before;  // what the clock was actually moved
                    t_adj = now;
                    player_corner_show(PLAYER_ADJ_CORNER_MS);
                    int32_t j = adj_sum;
                    uint32_t a = (uint32_t)(j < 0 ? -j : j);
                    // What the text does (Right = the clock forward = the next subtitle comes earlier)
                    snprintf(r1, sizeof r1, "Text %s %s", name[n], k == BUTTON_RIGHT ? "earlier" : "later");
                    const char *dir = j > 0 ? "earlier" : "later";
                    if (j == 0) r2[0] = 0;
                    else if (a < 60000) snprintf(r2, sizeof r2, "Total %lu.%lu s %s",
                                                 (unsigned long)(a / 1000), (unsigned long)(a / 100 % 10), dir);
                    else snprintf(r2, sizeof r2, "Total %lu:%02lu %s",
                                  (unsigned long)(a / 60000), (unsigned long)(a / 1000 % 60), dir);
                    show_message(r1, r2[0] ? r2 : NULL, 2);
                }
                return true;
            case BUTTON_PAUSE:
                player_get_info(&i);
                if (i.mode == CLOCK_STOP) player_start(); else player_pause();
                return true;
            default: return false;
        }
    }
    switch (k) {
        case BUTTON_MENU: case BUTTON_BACK: is_open = false; break;
        case BUTTON_OK:      ok(); break;
        // Left/Right go between the items (the boxes at the bottom), Up/Down change
        // the value, as Up/Down change the subtitles outside the menu
        case BUTTON_RIGHT: val = (val + 1) % M_COUNT; break;
        case BUTTON_LEFT:  val = (val + M_COUNT - 1) % M_COUNT; break;
        case BUTTON_UP:    change(1); break;
        case BUTTON_DOWN:  change(-1); break;
        case BUTTON_PAUSE:    { player_info_t i; player_get_info(&i);
                              if (i.mode == CLOCK_STOP) player_start(); else player_pause(); } break;
    }
    return true;
}

bool menu_tick(void) {
    uint64_t now = time_us_64();
    if (learn_step >= 0 && now - t_active > LEARN_US) {
        if (learn_first) {      // nothing is set up yet, and the TV may have been off: the question stays until it is answered
            printf("Learning: no button for 60 s, starting over (no remote and no Wi-Fi network yet)\n");
            menu_learn_first();
            return true;
        }
        learn_step = -1;
        printf("Learning aborted (no button for 60 s). %s\n", settings_button_count() ? "The old buttons apply." : "No remote is learned.");
        show_message("Remote setup canceled", NULL, 3);
        return true;
    }

    if (kb_open && now - t_active > KB_CLOSE_US) { pan_close("2 min without a key"); show_message("Wi-Fi unchanged", NULL, 2); return true; }
    if (info_on && (learn_step >= 0 || kb_open)) info_close();   // learning or the Wi-Fi list (also started from the web)
    if (info_on && player_cc_chosen() && !info_showing()) info_close();   // with CC no clock stays, so Info ends with its rows
    if (info_on) player_corner_show(2000);          // the clock stays until Info or Back
    info_refresh();
    if (is_open && set_mode && now - t_drawn > 1000000) return true;   // the clock ticks
    return false;
}

// "Position: line 188 · 2 right" (steps of 4 px; "center" when not moved sideways)
static void position_row(char row1[128]) {
    int s = settings_h_steps();
    if (s) snprintf(row1, 128, "Position: line %d · %d %s", settings.line, s < 0 ? -s : s, s < 0 ? "left" : "right");
    else snprintf(row1, 128, "Position: line %d · center", settings.line);
}

static int page_shown = -1;              // the item while the list of items is shown, else -1
int menu_page(int *pages) { *pages = M_COUNT; return page_shown; }

bool menu_rows(char row1[128], char row2[128]) {
    t_drawn = time_us_64();
    page_shown = -1;
    if (learn_step >= 0) {
        snprintf(row1, 128, "Press %s on your remote", settings_button_name(learn_step));
        if (learn_info[0]) snprintf(row2, 128, "%s", learn_info);
        else if (learn_step >= BUTTONS_REQUIRED) snprintf(row2, 128, "Button %d of %d · optional · OK skip", learn_step + 1, BUTTON_COUNT);
        else if (learn_first && learn_step == 0) snprintf(row2, 128, "%s", "Or Line21's button to use a phone");
        else snprintf(row2, 128, "Button %d of %d", learn_step + 1, BUTTON_COUNT);
        return true;
    }
    if (!is_open) return false;
    player_info_t i;
    player_get_info(&i);
    const char *help = HELP_UPDOWN "change · OK close";   // drawn ▲▼
    if (set_mode) {
        // The field being changed is in square brackets: 0:[23]:41
        // The time runs: the fields show the clock as it runs right now
        uint32_t secs = i.clock_ms / 1000u;
        int v[3] = { (int)(secs / 3600u), (int)(secs / 60u % 60u), (int)(secs % 60u) };
        char f[3][8];
        snprintf(f[0], sizeof f[0], set_field == 0 ? "[%d]" : "%d", v[0]);
        snprintf(f[1], sizeof f[1], set_field == 1 ? "[%02d]" : "%02d", v[1]);
        snprintf(f[2], sizeof f[2], set_field == 2 ? "[%02d]" : "%02d", v[2]);
        snprintf(row1, 128, "Set clock: %s:%s:%s", f[0], f[1], f[2]);
        snprintf(row2, 128, "Arrows set · OK save · Back cancel");   // like Position
        return true;
    }
    if (pos_mode) {
        position_row(row1);
        snprintf(row2, 128, "Arrows move · OK save · Back cancel");
        return true;
    }
    switch (val) {
        case M_TEXT:       snprintf(row1, 128, "Subtitles: %s", player_source_name()); break;
        case M_SET:        snprintf(row1, 128, "Set clock"); help = "OK, then match player time"; break;
        case M_MAGIC:      snprintf(row1, 128, "Magic Sync: %s", player_magic_choice_name(settings.magic_choice));
                           help = HELP_UPDOWN "change · OK sync now"; break;
        case M_POSITION:   position_row(row1); help = "OK adjust"; break;
        case M_FONT:       snprintf(row1, 128, "Font: %s", font_name(settings.ts)); break;
        case M_SIZE:       snprintf(row1, 128, "Text size: %s", settings.text_size == 1 ? "Small" : "Normal"); break;
        case M_COLOR:      snprintf(row1, 128, "Color: %s", settings.yellow ? "Yellow" : "White"); break;
        case M_BACKGROUND: snprintf(row1, 128, "Background: %s", settings.black ? "Black box" : "Outline"); break;
        case M_REMOTE:     snprintf(row1, 128, "Set up remote"); help = "OK start · 9 buttons"; break;
        case M_WIFI:
            if (wifi_network()[0]) snprintf(row1, 128, "Wi-Fi: %s%s", wifi_network(), web_address()[0] ? "" : " (not connected)");
            else snprintf(row1, 128, "Wi-Fi: none");
            help = "OK search"; break;
        case M_NETWORK:    snprintf(row1, 128, "%s", web_address()[0] ? web_address() : "Not connected");
                           { static char code_help[48];          // The PIN code is shown next to the address
                             snprintf(code_help, sizeof code_help, "PIN %s", settings.web_code);
                             help = web_address()[0] ? code_help : "Set up Wi-Fi first"; } break;
        case M_SELFTEST:   snprintf(row1, 128, "Self test"); help = "OK start"; break;
    }

    snprintf(row2, 128, "%s", help);
    page_shown = val;
    return true;
}
