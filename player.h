// Playback of SRT files and recording of CC to SRT . Runs on core 1.
// The box has a clock of its own. It starts and pauses by itself with the disc picture (automation):
// the clock starts from 0 when the disc picture appears, pauses when it disappears and resumes when it
// comes back. Magic Sync compares the start times of the CC captions with the SRT file's and
// moves the clock when they do not match, e.g. after a chapter jump. The time adjustment moves the clock.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef enum { CLOCK_STOP, CLOCK_RUNS, CLOCK_PAUSE } clock_state_t;

typedef struct {
    int      source;          // -2 = off, -1 = CC from the disc, otherwise the file slot
    clock_state_t mode;
    uint32_t clock_ms;
    int32_t  adjust_ms;   // the sum of the time adjustments since start
    bool     recording;     // CC recording chosen
    bool     recording_now;      // the recording is running right now
    uint32_t recorded;      // captions in the recording
    uint32_t recorded_damaged; // Of which damaged (something was lost in the decoding)
    uint32_t recorded_bytes;
    char     text[2][128];   // the text shown from the file
    int      text_count;
    bool     disc_picture;       // core 0 sees a disc picture right now
    bool     automatic;      // the clock follows the disc picture
} player_info_t;

void player_choose(int source);       // TEXT_OFF (-2), TEXT_CC (-1) or the file slot; the clock keeps running
void player_next_source(void);     // CC -> file -> next file -> off -> CC
void player_prev_source(void);     // the same order backwards
void player_start_with_choice(void);  // at startup: the text choice from flash, without a message
const char *player_source_name(void);  // "Closed captions (CC)", "Off" or the file name
bool player_cc_chosen(void);          // The subtitles are CC from the disc
bool player_text_chosen(void);        // Subtitles are on (CC or a file, not Off)
void player_start(void);           // the clock from 0
void player_pause(void);            // pause or resume
void player_stop(void);
void player_adjust(int32_t ms);   // move the clock (+ = forward, the text comes earlier)
void player_recording(bool pa);
#define PLAYER_SIDE_UNKNOWN INT32_MIN   // the film time without the player's counter
void player_set_time(uint32_t ms, int32_t side_start); // set the clock from the player's display; side_start = where
                                                        // that side starts in the film (0 = the film time itself)
void player_automatic(bool pa);    // the clock starts and pauses by itself with the disc picture
void player_reset(void);       // Reset clock: 0:00:00, runs at once if the disc picture is visible, otherwise when it appears
void player_magic_sync(void);      // Magic Sync by hand (the TV menu)
const char *player_magic_mode(void);// "off", "checking", "searching", "confirming", "in sync" or "re-checking"
void player_magic_choice(int v);       // the Magic Sync setting: 0 Auto, 2 Off (1, the former Manual, gives Auto)
const char *player_magic_choice_name(int v);
// Magic Sync's state for the web page: captions toward the confirmation (n of needed), the latest score and how long the state has lasted
// Rate = the file's rate (1 = normal), rate_text e.g. "PAL speed, 4 % slow"
// Lock_how = how the lock came about ("search", "fingerprint", "check", "quiet check")
typedef struct { int n, needed; float score; bool score_valid; uint32_t seconds; double rate; char rate_text[32];
                 const char *lock_how; } player_magic_info_t;
void player_magic_get(player_magic_info_t *m);

// The fingerprint on the web page and Clear fingerprint
#include "magic.h"
#include "files.h"
typedef struct {
    bool file, possible, confirmed;  // a file is chosen · the file can have a fingerprint · the lock is confirmed
    int in_memory, saved, max;    // captions in memory, in flash (at the last save), at most
    int waiting;                    // heard captions that are added only when the lock is confirmed
    int32_t seconds_since_saved; // -1 = not saved since the file was chosen
    int save_error;                   // 0 = the last save went well
    int n_starts;
    int32_t starts[FILE_STARTS_MAX];
    magic_counters_t r;
    bool step_ok;                  // The player's step after a pause is learned ...
    int32_t step_ms;               // ... this large
    int step_measurements;            // measurements since start (the three latest decide)
} player_fp_info_t;
void player_fp_get(player_fp_info_t *a);
int  player_clear_fp(int slot);   // 0 = cleared; see file_fp_erase
// Forgets one side (its start and statistics) of a file; the captions learned stay. 0 = forgotten,
// -1 no file, -2 flash error, -4 no side starts there, -5 it is the side in use now, -6 the shared buffer is busy
int  player_forget_side(int slot, int32_t start);
// Magic Sync's events for the web page, newest last: i = 0 .. count-1. Returns the number (at most 16).
int  player_magic_event(int i, uint32_t *secs, char *text, size_t max);
uint32_t player_magic_event_nr(void);   // counted up at every new event
int  player_fp_count(void);   // captions in the CC fingerprint for the chosen file

// The sides' status per file (in the film's order). Green = start known, end known (the next side's start
// or the end of the file for the last known side) and enough confirmed playback at the current rate.
// Yellow = start known but too little confirmed. Red = start unknown (sides that are not in the list).
typedef struct {
    int      index;              // position in the file's list of side starts
    int32_t  start;              // the file's time where the side starts (ms, can be negative)
    int64_t  end;               // the file's time where the side ends (the next side's start, otherwise the end of the file)
    bool     end_of_file;        // the end is the end of the file (no later side known)
    bool     end_kept;           // a done side whose next side was forgotten: the end is the one kept with it
    uint32_t confirmed_s, required_s;     // confirmed playback and what green requires (s)
    int32_t  max_ms;             // the longest file time that has been confirmed (-1 = none)
    bool     green;
    bool     playing;             // the side being played right now
    int8_t   label;               // the side's number (1..FILE_STARTS_MAX), 0 = none ("Side from h:mm:ss")
} player_side_t;
typedef struct {
    int n;
    player_side_t s[FILE_STARTS_MAX];
    double rate; char rate_text[32];
    uint32_t file_end;           // the file's last time (ms)
    uint32_t file_first;         // the file's first time (ms)
    bool selected;                   // the file is chosen
    bool playing_unknown;           // the file is chosen and playing, but the side's start is not known (red)
    bool numbered;                  // the numbers come from the user's "Edit side"
} player_sides_t;
// Give the side that starts at start (the file's time, ms) the number nr; the others follow in the film's order.
// 0 = done, -1 no file, -4 no such side, -7 the number does not fit the other sides, -6 busy, -2 not saved
int  player_set_side_number(int slot, int32_t start, int nr);
int  player_sides(int slot, player_sides_t *dst);   // number of sides, -1 = no file
bool player_film_done(int slot);                    // the saved sides cover the whole file (the package is allowed)
bool player_sides_done(const player_sides_t *sd);   // the same rule for sides already read (from flash: not the chosen file)
const player_sides_t *player_sides_read(int slot);  // the same in a shared buffer (valid until the next call), NULL = no file
// Synced SRT file for side no. (1 = first in the film's order), green sides only.
// The export is done in pieces, so that it does not need the shared buffer (it works while the disc log
// or a recording is running). player_export_begin checks the side, counts captions and length and gives a
// suggested file name; player_export_part writes the next piece (whole lines) to dst.
enum { PLAYER_EXPORT_NO_FILE = -1, PLAYER_EXPORT_NO_SIDE = -2, PLAYER_EXPORT_NOT_GREEN = -3, PLAYER_EXPORT_TOO_BIG = -4,
       PLAYER_EXPORT_CHANGED = -5 };
typedef struct {
    int8_t   slot, nr;
    int32_t  start;              // the side when the export started (the file's time, ms)
    int64_t  end;
    double   rate;
    char     rate_text[40];
    uint32_t pos, count;         // the position in the file; captions so far
    uint32_t file_ver, file_length, file_captions;   // the file must not be changed meanwhile
} player_export_t;
// Returns the whole length in bytes, or a negative error. *count = captions in the export.
long player_export_begin(player_export_t *e, int slot, int nr, char *name, size_t name_max, uint32_t *count);
// Next piece: number of bytes (0 = done), PLAYER_EXPORT_CHANGED if the file has been changed, PLAYER_EXPORT_TOO_BIG if a line
// does not fit in max.
long player_export_part(player_export_t *e, uint8_t *dst, size_t max);

// The question that OK answers: "Synced after m:ss. Restart?" when Magic Sync has locked.
// True while it is shown. player_side_change answers OK.
bool player_side_ask(void);
bool player_side_ask_shown(void);    // the question is asked and still on the screen
void player_side_change(void);
void player_side_decline(void);   // Back answers no and closes the question
// Set clock in the menu was finished with OK after a change: the clock now shows the player's time
void player_clock_as_player(void);
// The file's offset at the start of the side (SRT time when the side starts), if it is known
bool player_side_start(int32_t *ms);
int  player_side_starts(void);   // number of known side starts for the chosen file

// The clock is shown in the corner for a while after you change the time, and while Info is open (not
// by itself when the clock starts, resumes or is moved by Magic Sync)
bool player_corner_temporary(void);
void player_corner_hide(void);
#define PLAYER_ADJ_CORNER_MS 4000u   // the clock shows in the corner 4 s after you change the time (remote, dashboard)
void player_corner_show(uint32_t ms);
// player_corner_text writes the clock in the corner.
int  player_corner_text(char *dst, size_t max);

// The clock as text, "0:23:41" (or "-:--:--" when it is stopped). Returns the brightness: 15 when it runs, 8 otherwise.
int player_clock_text(char *dst, size_t max);

// Called often from core 1. Returns true when the text from the file has changed.
bool player_tick(void);

// The text to draw when a file is chosen: number of rows (0-2), -1 if CC is chosen, -2 if the text is off.
int player_text(char row[2][128]);

// New CC text from core 0 (for the recording)
// damaged: the CC decoding lost something in the text; counts for the time but not in the fingerprint.
// The causes as bits (1 = parity error, 2 = lost line in the middle of the text), logged in the disc log
void player_cc(const char row[2][128], int count, uint8_t damaged);

// A file has been overwritten or deleted (stops playback if it is the chosen file)
void player_file_changed(int slot, bool erased);

void player_get_info(player_info_t *info);

// Defined in line21.c: free memory in bytes (the heap), now and the lowest since start
uint32_t mem_free_now(void);
uint32_t mem_lowest(void);
// The memory figures for Settings › Advanced (highest use since start). Read on core 1 (the web server).
typedef struct {
    uint32_t c0_used, c0_size;   // core 0's stack (c0_measured false: not painted, so not measured)
    uint32_t c1_used, c1_size;   // core 1's stack
    bool     c0_measured, net_started;
    uint32_t net_used, net_size; // lwIP's heap (after Wi-Fi has started)
    uint32_t conn_used, conn_size;   // lwIP's TCP connections (pcb)
} mem_report_t;
void mem_report(mem_report_t *r);

// Captions in the file's fingerprint for side i of sd: a done side to its end, others as far as they have been followed
int player_side_captions(int slot, const player_sides_t *sd, int i);

// Defined in line21.c: the TV is redrawn (e.g. when learning is started from the web page)
void request_redraw(void);
void player_save_before_restart(void); // saves the fingerprint before Firmware update mode
bool usb_computer(void);             // a computer is connected to Line21's USB (line21.c)
void request_update_mode(void);      // Firmware update mode from the web page (line21.c, restarts in 1 s)

// Defined in line21.c: shows a message on the TV
void show_message(const char *r1, const char *r2, int seconds);
// Defined in line21.c: removes the message that is showing
void hide_message(void);
// Defined in line21.c: the number of the message that is showing (counted up by every message), 0 = none
uint32_t message_shown(void);
void update_message(uint32_t serial, const char *r1, const char *r2);
int sync_view(const char **word);    // the status dot's color (DOT_* in text.h) and Info's word for Magic Sync
// Defined in line21.c: core 0 has found a CC signal on the disc
bool web_cc_found(void);

// True while the subtitles (SRT and CC) are hidden because the disc picture is gone.
bool player_subtitles_hidden(void);
bool player_paused_by_you(void);    // paused with Play/Pause, not by the automation

// Defined in line21.c: the disc picture according to core 0. t_changed = when the state last changed
// (time_us_64), sync_nr increases every time the sync disappears (the player is switched off).
bool disc_picture_state(uint64_t *t_changed, uint32_t *sync_nr);
