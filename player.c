// Playback of SRT files and recording of CC to SRT. See player.h.
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include "pico/stdlib.h"
#include "player.h"
#include "files.h"
#include "srt.h"
#include "settings.h"
#include "disc_log.h"
#include "magic.h"
#include "version.h"
#include "web.h"

#define NEW_START_US (60ull * 60u * 1000000u)   // disc picture gone longer than 60 min: the next disc picture = new start
#define SIDE_END_MS  60000u                     // the disc picture disappeared at most 60 s before the end of the file: the side is over
#define LONG_GAP_US     15000000u              // disc picture gone more than 15 s: a new side is possible (no question,
                                               // Magic Sync tries the candidate places instead; 15 s, so that a side
                                               // change by hand counts with margin (28.7-30.3 s measured on one player; players that
                                               // turn the disc themselves are probably faster and may still fall below the limit)
// Magic Sync
#define MAGIC_SEARCH_US     10000000u              // search every 10 seconds, in steps of at most about 3 ms per loop on core 1
#define MAGIC_STEP_US    3000u                  // how long the search may work per loop
#define RESTART_WAIT_US 120000000u            // after OK on "Restart from the beginning?": how long the box waits for the interruption
#define REF_MAX         100                    // CC times since the clock got a known disc time (for the check after an interruption)
#define MAGIC_GIVE_UP_N 100                   // captions heard without a match: probably the wrong file. Counted in captions, not in
                                              // time: a quiet film can need a long time (simulated: the right file within 71)
#define MAGIC_CHECK_N 15                     // CC captions before the quiet check may show the sign
// Magic Sync is shown during the whole process
#define RESTART_ASK_US 20000000u             // the restart question ("Synced after m:ss. Restart?") is shown for 20 s
// The question only when enough dialogue was missed at the start of the side. Missed = the SRT
// captions from the side's start up to the move that made the clock right; asked when at least RESTART_MIN_CAPTIONS were
// missed and the first of them came at least RESTART_MIN_MS before that move (one caption followed by silence: no question)
#define RESTART_MOVE_MS 2000                 // a move this large (or larger) is the one that made the clock right
#define RESTART_MIN_MS 60000u
#define RESTART_MIN_CAPTIONS 3
#define MAGIC_SMALL_MS     60000                  // moves under 1 min are shown as "corrected" (short sign)
#define MAGIC_EVENTS  16                     // events that the web page shows
#define MAGIC_FP_EQUAL_MS 300               // the fingerprint points to the same place (at most this far off): the lock is confirmed
#define REC_SIDE_END_US     30000000u              // a CC recording is saved when the picture has been gone 30 s
#define SIDE_CHANGE_MIN_US  10000000u              // the end of the side requires the disc picture to have been gone at least 10 s
#define BOOT_PICTURE_US     10000000u              // a disc picture within 10 s of Line21's own start was there already (the middle of a side)
#ifndef MAGIC_ERROR_LIMIT
#define MAGIC_ERROR_LIMIT  (-2.0f)                // score below this after the lock: the lock is checked
#endif
#define MAGIC_AFTER_US     30000000u              // the check after the confirmation: every 30 s (Auto only)
#define MAGIC_AFTER_N      20                     // ... with the 20 latest captions
#define MAGIC_AFTER_NEW    10                     // ... and at least 10 of them new since the previous check
#define MAGIC_AFTER_LIMIT_MS 400                  // corrected when the median deviates at least this much twice in a row
#define MAGIC_AFTER_MIN_CAP 12                    // ... computed on at least 12 captions within 1.5 s of an SRT caption
#define MAGIC_AFTER_SPREAD 500                 // ... that do not spread more than this
#define MAGIC_AFTER_BIG_MS 700                   // larger error: the score decides (the best place at least this far away)
#define MAGIC_AFTER_MAX_MS 2000                   // ... which looks for a small deviation within ±2 s
#define MAGIC_TOLERANCE_MS  300                    // principle: deviations under 0.3 s are not corrected
#define MAGIC_RATE_PAL     0.95904f               // 23.976/25: a file made for PAL (25 frames/s) runs 4 % too fast
#define MAGIC_RATE_N       25                     // captions before the box tries PAL rate (every third search)
// The rate in the box
#define DRIFT_MIN_MS       300000                 // the drift is estimated at the earliest over 5 min of file time (at least 8 checks) ...
#define DRIFT_FREE_MS       600000                 // ... a rate that is not a known rate only over 10 min
#define DRIFT_MIN_N        8
#define DRIFT_FREE_MIN      0.0008                 // A first estimated rate requires at least 0.08 % drift (less
                                                 // is noise between SRT and CC: C1 estimated +0.054 % on a correct file)
// The sides' status, the export and the player's step after a pause
#define SIDE_REQ_S       1200                   // green: at least 20 min of confirmed playback at the current rate ...
#define SIDE_REQ_PART     0.8                    // ... or 80 % of a shorter side
#define SIDE_SAVE_S      120                    // the statistics count as changed (saved with the fingerprint) every 2 min
#define STEP_SPREAD_MS 150                    // three measurements of the step within 0.15 s: the step is learned
#define STEP_MAX_MS       1500                   // larger than this is not a step after a pause (a jump)

static int source = -1;
static clock_state_t mode = CLOCK_STOP;
static int64_t t0;                  // time_us_64() when the clock showed 0 (can be before the box started)
// The file's rate. The clock shows the file's time and runs rate ms per ms on the disc: 1 = normal file,
// 0.95904 = the file made for PAL (25 frames/s), 1.001 = small drift. Saved with the fingerprint.
static double rate = 1.0;
static bool   rate_changed;          // the rate has changed since the fingerprint was saved
static uint32_t pause_ms;
static int32_t  adjustment;

static srt_markers_t markers;
static uint32_t shown_id;
static char shown[2][128];
static int  shown_count;
static uint64_t t_tick;
static uint32_t file_end_ms;        // the chosen file's last time (0 = CC, off or unknown)
static uint32_t file_first_ms;      // and its first time (for player_film_done)
#define DONE_NUDGE_MAX_MS  2000     // a done side's start may still move a quarter of an error below this
#define FILM_END_MARGIN_MS 60000    // a side is followed "to its end" within a minute of it (player_film_done)

// The automation
static bool     auto_disc = false;  // the disc picture the automation saw last
static bool     auto_paused = false;// the clock was paused by the automation (not by you)
static bool     side_end = false;    // the disc picture disappeared near the end of the file
static uint64_t t_gone;            // when the disc picture disappeared
static uint64_t rec_gone_us;       // the same, also without Auto start (0 = the picture is there)
static bool     rec_side_over;     // the recording is being saved because the side is over
static uint32_t sync_nr_gone;

// The recording
// Magic Sync: MAGIC_OFF (no file or no CC), MAGIC_CHECKING (quiet, new section), MAGIC_SEARCHING (the sign is shown),
// MAGIC_LOCKED (the clock matches the file; the CC fingerprint is built)
// MAGIC_DOUBT: the lock seemed wrong, the box checks with the clock kept
typedef enum { MAGIC_OFF, MAGIC_CHECKING, MAGIC_SEARCHING, MAGIC_LOCKED, MAGIC_DOUBT } magic_mode_t;
static magic_mode_t magic = MAGIC_OFF;
static uint64_t magic_t_search;
static int      magic_heard;                // captions since the search (or the check with the clock kept) began
static bool     magic_prev;                 // the previous search locked ...
static int32_t  magic_prev_d;               // ... on this offset (two in a row are required)
static int      magic_saved;                // number in the fingerprint when it was last saved
static uint32_t fp_seen;                    // file_fp_version when the saved fingerprint was last read
static bool     fp_full_said;               // the event that the fingerprint is full has been given
static uint64_t t_fp_saved;           // when the fingerprint was last saved (0 = not in this run)
static int      fp_error;                // the latest result from file_fp_save
static bool     magic_confirmed;             // the lock has held (the fingerprint is built only then)
static bool     magic_after_gap;         // The lock existed before an interruption and is checked, with the clock kept
static bool     magic_manual;               // You adjusted the clock: Magic Sync waits until the next interruption
static uint64_t magic_t_score, magic_t_after; // the latest score check before / after the confirmation
static bool     after_prev;                // the previous check after the confirmation found a deviation ...
static int32_t  after_prev_d;              // ... of this size (two in a row are required)
static uint32_t after_latest_t;              // the newest caption in the previous check
static int32_t  fp_dev[3];                  // the fingerprint's deviations after the confirmation (three in a row are required)
static int      fp_dev_n;
static int      magic_search_nr;                // searches in the section (every third tries PAL rate)
static bool     magic_search_rate;              // the search in progress tries PAL rate
// The drift is estimated with a straight line through the checks' medians (plus the corrections since
// the estimate began): the slope is how much the file drifts against the clock
#define DRIFT_POINTS 40                     // one check per about 30 s: the latest about 20 min
static int32_t  drift_sum;                 // small corrections since the estimate began
static int      drift_n;                     // points
// The clock carried on over an interruption without being checked against the fingerprint. A player can resume
// about 0.4 s further on, which the SRT file does not reveal reliably. New captions are then kept out of the fingerprint until
// known captions (CC against CC) show where the clock stands. The first time a side is played there are none: then the SRT file
// tells, by how it lay against CC just before the interruption and how it lies now.
static bool     fp_paused;
static int32_t  verify_d[3];                   // known captions after the interruption: the deviations
static int      verify_n;
static int32_t  before_med, before_spread;        // The median against the SRT file just before the interruption ...
static int      before_nm;                    // ... and the number of captions it is based on
static uint32_t drift_x[DRIFT_POINTS];       // the clock's time at the check
static int32_t  drift_y[DRIFT_POINTS];       // the corrections so far + the median
static float    magic_normal_score;          // the best score in the latest ordinary search
static uint64_t corner_to;                  // the clock is shown in the corner until this time
static uint64_t side_ask_to;                // "In sync. Restart from the beginning?" is shown until this time
static uint32_t side_ask_msg;               // the question's message number (message_shown())
static uint64_t magic_search_t0, magic_search_work, magic_search_max;   // the search in progress: start, work time and longest loop (µs)
static uint32_t magic_search_k;                 // the clock time when the search started
static uint64_t magic_t_mode;                // when the state started (for the web page)
static float    magic_latest_score;          // the latest score (the check or the search)
static bool     magic_score_valid;
static float    magic_lock_score;             // the score at the current clock since the lock (the log shows it)
static bool     magic_lock_score_valid;
typedef struct { uint32_t secs; char text[96]; } magic_event_t;
static magic_event_t magic_events[MAGIC_EVENTS];
static volatile uint32_t magic_event_n;   // number of events since start (the ring shows the 16 latest)

// The offset at the start of the side. ref_shift = the clock - the disc's time, known when
// the clock started with the disc picture (the side starts) or was set from the player's time. After an interruption
// (pause or jump?) it is decided at the next lock: if the CC captions before the interruption match the same offset
// it was a pause.
static bool     ref_ok, ref_unsure;
static bool     ref_mid;                     // the reference is from a picture that was there when Line21 started: the middle of a side
static int32_t  placed_adjustment;           // your total adjustment when Magic Sync confirmed the place (film_place)
static int32_t  ref_shift;
static uint32_t ref_t[REF_MAX];             // CC times since the reference was set (the clock's time)
static int      ref_n, ref_before;            // ref_before = number before the latest interruption
static bool     start_known, start_changed;   // this side's start is known (start_ms) / the list has changed
static int32_t  start_ms;
static int32_t  starts[FILE_STARTS_MAX];   // the file's known side starts (saved with the fingerprint;
static int      n_starts;                  // one file for the whole film covers several disc sides)
// Statistics per side start (same order as starts[]), saved with the fingerprint
static file_side_t sides[FILE_STARTS_MAX];
static int      side_nr = -1;               // the side being played (index in starts[]), -1 = unknown
static int32_t  num_start;                  // the user's side number: the side that starts at num_start is
static int      num_nr;                     // number num_nr (0 = none), the others in the film's order from it
static uint64_t t_confirmed;                     // the latest tick (for the confirmed time)
static uint32_t confirmed_rest_us;               // time that has not yet become a whole second
static uint32_t unproved_us;                     // played since the picture came, before Magic Sync had confirmed the place. The film
                                                 // ran on unbroken, so the confirmation proves it too: then it counts as confirmed
#define UNPROVED_MAX_US 3600000000u              // (a side is at most an hour)
static uint32_t confirmed_unsaved;               // seconds since the statistics were saved
static bool     sides_changed;
static bool     rate_estimated;               // the rate is estimated (not a known rate): refined faster
static uint8_t  lock_how;                    // the latest lock: 0 the search, 1 the fingerprint, 2 the check, 3 quiet check
// The player's step after a pause. The fingerprint measures the step; three measurements within 0.15 s give the mean,
// which is then applied directly at Play (settings.pause_step_ms). The measurements continue and adjust the step.
static int32_t  step_measured[3];
static int      step_n;
static int32_t  step_now;                    // the step applied at this resume
static bool     step_waiting;                // a resume after a pause waits for the fingerprint's measurement
static bool     restart_now;                 // start_at is called for the restart after OK on the question
static int32_t  shift_sum;                // Magic Sync's moves since the clock started
static uint32_t big_shift_at;             // the clock's time right after the latest move of 2 s or more (0 = none since the start)
static bool     restart_asked;
static bool     side_decided;               // the side was decided under this clock
static uint64_t restart_to;               // OK on the question: the next disc picture after an interruption restarts
// Candidate places. After a long gap or a start at the beginning of a side the place is probably one of
// a few: where the clock stood, a known side start, or the start of the file. Choosing between a few places needs much less
// dialogue than the search over the whole file (simulated: median 1:35 instead of 2:10-3:20, no wrong choice).
// A candidate wins only if the ordinary search's best place lies within it as well; without that guard a wrong candidate
// won in 9 % of the cases where the right place was not a candidate.
#define CAND_MAX        (FILE_STARTS_MAX + 2)
#define CAND_CONTINUE   (-1)                   // where the clock stood
#define CAND_FILE_START (-2)                   // the start of the file (a side whose start is not known yet)
#define CAND_POINT_MS   1000                   // a known place: +-1 s (the player starts a side a little differently each time)
#define CAND_FILE_MS    10000                  // the start of the file: +-10 s (where the disc starts in the file is not known)
#define CAND_MIN        4.0f                   // the candidate's score at least ...
#define CAND_LEAD       3.0f                   // ... and this far ahead of every other candidate ...
#define CAND_GLOBAL     1.0f                   // ... and this far ahead of the search's best place more than 3 s away
#define CAND_EVALS      3                      // score evaluations per loop on core 1 (about 0.4 ms each)
#define MID_SIDE_MS     60000                  // started this far into a side that has been played: not from the beginning
typedef struct { int32_t d, half; int8_t side; } cand_t;   // d = the place minus the clock (ms); side: index in starts[] or CAND_*
static cand_t   cands[CAND_MAX];
static float    cand_score[CAND_MAX];
static int      cand_n;
static uint64_t cand_t_picture;              // when the disc picture came (the disc's time 0 if a side start wins)
static bool     cand_pending;                // a search answer waits while the other candidates are scored
static magic_answer_t cand_s;
// ---- Which side of the disc plays ----
// A side starts with a picture after a long gap, but a long pause looks the same. What tells them apart is where the film was
// when the picture went away and where it came back, and that is known only when Magic Sync has confirmed the place. So the
// picture is remembered (ref_*: the clock's time when it came, which follows the clock), whatever file is chosen and however
// the clock moves meanwhile, and the side is decided once, at the confirmation (side_decide).
#define PAUSE_BACK_MS   1000                   // the film came back at most this far behind where it was: a pause. A new side starts
                                               // a few s back (the sides overlap on the disc)
#define PAUSE_ON_MS     2500                   // ... or this far ahead: a player goes on up to about 1 s further on
#define OVERLAP_MS      12000                  // a side starts at most this far before the place where the one before it ended
#define NEAR_MS         60000                  // a new side is looked for this far around the place where the film was
#define NEAR_A          5.0f                   // ... with less proof than in the rest of the file
#define NEAR_B          3.0f
typedef struct { bool ok, weak; uint32_t crc; int32_t ms; } place_t;   // in the file's own time. crc: the file (file_crc).
                                             // weak: locked but not confirmed again since the latest pause or skip
static place_t  left;                        // where the film was at left_t, when its file was left or the clock reset ...
static uint64_t left_t;
static double   left_rate;                   // ... and the file's rate (the film goes on until the picture goes away)
static place_t  before;                      // where the film was when the picture went away
static place_t  ref_from;                    // the same for the picture in ref_shift. Not ok = not known
static bool     ref_sure;                    // a side started with that picture unless ref_from says a pause (the clock started with it)
static bool     ref_again;                   // another long gap before the side was decided: that picture came at ref_again_shift
static int32_t  ref_again_shift;
static struct { bool ok; uint32_t crc; int32_t start; } on_side;   // the side that plays, kept when its file is left
static bool     near_prev, near_now;         // the search around ref_from: the previous one locked (on near_prev_d) / it runs now
static int32_t  near_prev_d;
static int      cand_i;                      // the candidate being scored ...
static int32_t  cand_e;                      // ... and the offset within it

static bool selected = false, recording_now = false;
static uint32_t log_len, log_count, log_damaged;
static bool open_damaged;
static bool is_open = false;          // a caption has started but not ended
static uint32_t open_start;
static char open_text[2][128];
static int  open_count;
static char cc_now[2][128];
static int  cc_now_count;

static void time_short(uint32_t ms, char *dst, size_t max);
static void drift_reset(void);

// The clock at time t (time_us_64)
static uint32_t clock_at(uint64_t t) {
    if (mode == CLOCK_STOP) return 0;
    if (mode == CLOCK_PAUSE) return pause_ms;
    int64_t d = (int64_t)t - t0;
    return d > 0 ? (uint32_t)((double)d * rate / 1000.0) : 0;
}

// This many µs on the disc correspond to ms in the file's time
static int64_t us_of(int64_t ms) { return (int64_t)((double)ms * 1000.0 / rate + (ms < 0 ? -0.5 : 0.5)); }

static uint32_t clock_ms(void) { return clock_at(time_us_64()); }
// The clock's time at t while it runs, also before 0 (a side start before the file's first caption is negative)
static int32_t clock_at_signed(uint64_t t) { return (int32_t)((double)((int64_t)t - t0) * rate / 1000.0); }

static void time_whole(uint32_t ms, char *dst, size_t max) {
    snprintf(dst, max, "%lu:%02lu:%02lu", (unsigned long)(ms / 3600000u), (unsigned long)(ms / 60000u % 60u),
             (unsigned long)(ms / 1000u % 60u));
}

int player_clock_text(char *dst, size_t max) {
    if (mode == CLOCK_STOP) { snprintf(dst, max, "-:--:--"); return 8; }
    time_whole(clock_ms(), dst, max);
    return mode == CLOCK_RUNS ? 15 : 8;
}

// An event in the Serial Monitor (and so in the Line21 log)
static void note(const char *fmt, uint32_t ms) {
    char t[24], row[64];
    time_short(ms, t, sizeof t);
    snprintf(row, sizeof row, fmt, t);
    printf("Clock: %s\n", row);
}

static void time_short(uint32_t ms, char *dst, size_t max) {
    snprintf(dst, max, "%lu:%02lu:%02lu.%lu", (unsigned long)(ms / 3600000u), (unsigned long)(ms / 60000u % 60u),
             (unsigned long)(ms / 1000u % 60u), (unsigned long)(ms / 100u % 10u));
}

// ---- Magic Sync ----
// Only where the note adds a figure (ms) that the event beside it lacks
static void magic_note(const char *text, int32_t d) {
    char row[80], t[24];
    time_short(clock_ms(), t, sizeof t);
    snprintf(row, sizeof row, "MAGI %s %+ld ms, now %s", text, (long)d, t);
    printf("Clock: %s\n", row);
}

// An event for the /sync list (English, like the texts on the TV), with the clock's time first. Also printed,
// so that the Line21 log has all of them
static void magic_event(const char *fmt, ...) {
    magic_event_t *h = &magic_events[magic_event_n % MAGIC_EVENTS];
    char t[24];
    time_short(clock_ms(), t, sizeof t);
    int n = snprintf(h->text, sizeof h->text, "%s ", mode == CLOCK_STOP ? "-" : t);
    va_list ap;
    va_start(ap, fmt);
    if (n > 0 && n < (int)sizeof h->text) vsnprintf(h->text + n, sizeof h->text - (size_t)n, fmt, ap);
    va_end(ap);
    h->secs = (uint32_t)(time_us_64() / 1000000u);
    __asm volatile ("" ::: "memory");
    magic_event_n++;
    printf("Magic Sync event: %s\n", h->text);   // every event in the log
}

// A move as text: "+0.4 s" under a minute, otherwise "+39:50.7" or "+1:02:03.4"
static void shift_text(int32_t d, char *dst, size_t max) {
    char chr = d < 0 ? '-' : '+';
    uint32_t a = (uint32_t)(d < 0 ? -(int64_t)d : d);
    a = (a + 50u) / 100u * 100u;                      // Rounded to 0.1 s (-65 ms is shown as -0.1 s)
    if (a < (uint32_t)MAGIC_SMALL_MS) snprintf(dst, max, "%c%lu.%lu s", chr, (unsigned long)(a / 1000u), (unsigned long)(a / 100u % 10u));
    else if (a < 3600000u) snprintf(dst, max, "%c%lu:%02lu.%lu", chr, (unsigned long)(a / 60000u),
                                    (unsigned long)(a / 1000u % 60u), (unsigned long)(a / 100u % 10u));
    else { char t[24]; time_short(a, t, sizeof t); snprintf(dst, max, "%c%.20s", chr, t); }
}

static void magic_set_mode(magic_mode_t fresh) {
    if (fresh != magic) magic_t_mode = time_us_64();
    magic = fresh;
    if (fresh == MAGIC_OFF) { cand_n = 0; cand_pending = false; }
}

// New section (the clock started, was set or the disc picture came back): CC is compared from now
static void magic_section(void) {
    magic_live_reset(clock_ms());
    magic_prev = near_prev = false;
    cand_n = 0; cand_pending = false;             // set again by the caller when a new side is possible
    magic_t_search = time_us_64();
    // Auto: quiet check in every new section (a search you started continues). Off: never.
    if (source < 0 || magic_srt_count() < 3 || settings.magic_choice == 2) magic_set_mode(MAGIC_OFF);
    else if (magic == MAGIC_SEARCHING) {}
    else magic_set_mode(settings.magic_choice == 0 ? MAGIC_CHECKING : MAGIC_OFF);
    magic_confirmed = false;
    magic_pending_reset();
    magic_after_gap = magic_manual = false;
    after_prev = false; after_latest_t = 0; fp_dev_n = 0;
    magic_search_nr = 0;
    magic_t_score = magic_t_after = time_us_64();
    drift_reset();
    fp_paused = false; verify_n = 0;
}

// The disc picture was gone for a while (pause or jump). If the clock was locked the lock continues, but it
// is checked with the clock kept: same place = confirmed again, another place = the clock is moved. Captions
// that were waiting for the confirmation remain, so that a pause does not throw away what has already been heard.
static void magic_section_gap(void) {
    if (magic != MAGIC_LOCKED || settings.magic_choice != 0 || source < 0 || magic_manual) { magic_section(); return; }
    if (!magic_confirmed) magic_pending_add(0);
    {   // How the SRT file lay against CC just before the interruption (compared with the same measure afterwards)
        uint32_t t[MAGIC_AFTER_N];
        int n = magic_live_latest(t, MAGIC_AFTER_N);
        before_nm = magic_median_deviation(t, n, 1500, &before_med, &before_spread);
    }
    magic_live_reset(clock_ms());
    magic_prev = near_prev = false;
    uint64_t now = time_us_64();
    magic_t_search = magic_t_score = magic_t_after = now;
    magic_confirmed = false;
    magic_after_gap = true;
    magic_lock_score_valid = false;
    after_prev = false; after_latest_t = 0; fp_dev_n = 0;
    magic_search_nr = 0;
    drift_reset();                                 // The drift is estimated over unbroken playback
    if (!fp_paused) magic_event("After the gap: new captions wait until known ones check the clock");
    fp_paused = true; verify_n = 0;
    magic_event("After the gap: checking the lock, clock kept");
}

// You moved the clock by -0.5 / +0.5 s. In Auto, Magic Sync waits until the next pause or jump,
// so that your adjustment is not moved back.
static void magic_adjusted(void) {
    if (magic == MAGIC_OFF) return;
    cand_n = 0; cand_pending = false;                   // you placed the clock yourself
    magic_live_reset(clock_ms());
    magic_prev = near_prev = false;
    drift_reset();
    if (settings.magic_choice == 0 && !magic_manual) {
        magic_manual = true;
        magic_event("Adjusted by hand: Magic Sync waits until the next pause or skip");
    }
}

// Magic Sync reads the chosen file's saved fingerprint where it lies in flash. When a
// fingerprint post is written, dropped or erased (by this file or by another with the same content) it is read again;
// the new captions in RAM stay, as they are not in the saved one.
static void fp_fresh(void) {
    if (fp_seen == file_fp_version) return;
    fp_seen = file_fp_version;
    const uint32_t *ft = NULL; const uint16_t *fs = NULL;
    int na = source >= 0 ? file_fp(source, &ft, &fs) : 0;
    int dropped = magic_fp_rebase(ft, fs, na > 0 ? na : 0);   // new ones the other post already has are dropped
    if (dropped > 0) printf("Magic Sync: the saved fingerprint changed: %d new captions were already in it or did not fit\n", dropped);
    magic_saved = magic_fp_count() - magic_fp_new_count();
}

// An event once when no more captions can be added (all 5000, or 1200 new ones before the next pause or stop)
static void fp_full_check(void) {
    if (fp_full_said || magic_fp_room() > 0) return;
    fp_full_said = true;
    if (magic_fp_count() >= MAGIC_FP_MAX) magic_event("Fingerprint full: %d captions", MAGIC_FP_MAX);
    else magic_event("Fingerprint: %d new captions, more are learned after the next pause or stop", magic_fp_new_count());
}

static void fp_item(void *ctx, int k, uint32_t *t, uint16_t *chksum) { (void)ctx; magic_fp_item(k, t, chksum); }

static void magic_save_fp(void) {
    if (source < 0) return;
    fp_fresh();
    if (magic_fp_new_count() < 20 && !start_changed && !rate_changed && !sides_changed && confirmed_unsaved < SIDE_SAVE_S) return;
    int count = magic_fp_count();
    // The saved captions (flash) and the new ones (RAM) are merged while the new post is written; the old post stays
    // until the new one is whole
    int r = file_fp_save(source, fp_item, NULL, count, n_starts, starts, rate, sides, num_start, num_nr);
    printf("CC fingerprint: %d captions (%d new), %d side starts and the rate %.6f %s\n", count, magic_fp_new_count(),
           n_starts, rate, r == 0 ? "saved" : "could not be saved");
    fp_error = r;
    if (r == 0) {
        const uint32_t *ft = NULL; const uint16_t *fs = NULL;
        int na = file_fp(source, &ft, &fs);
        magic_fp_load(ft, fs, na > 0 ? na : 0);         // the new ones are in the saved post now
        fp_seen = file_fp_version;
        if (magic_fp_count() < MAGIC_FP_MAX) fp_full_said = false;
        magic_saved = magic_fp_count(); start_changed = rate_changed = sides_changed = false; confirmed_unsaved = 0;
        t_fp_saved = time_us_64();
    } else fp_fresh();                                  // a failed write may have dropped nothing, or the old post
}

// Before Firmware update mode restarts the chip, as when the picture disappears (same rules for when it saves)
void player_save_before_restart(void) { magic_save_fp(); }

static void reset_text(void);

static void ref_set(int32_t shift) {
    ref_ok = true; ref_unsure = false; ref_shift = shift; ref_n = ref_before = 0;
    ref_mid = false;
    ref_from.ok = ref_again = false; ref_sure = true;
}

static void ref_move(int32_t d) {                   // the clock was moved d ms: the CC times follow
    if (!ref_ok) return;
    ref_shift += d; ref_again_shift += d;
    for (int i = 0; i < ref_n; i++) { int64_t t = (int64_t)ref_t[i] + d; ref_t[i] = t < 0 ? 0 : (uint32_t)t; }
}

static void ref_cc(uint32_t t) {
    if (!ref_ok) return;
    if (ref_n == REF_MAX) {
        memmove(ref_t, ref_t + 1, (REF_MAX - 1) * sizeof ref_t[0]);
        ref_n--;
        if (ref_before > 0) ref_before--;
    }
    if (ref_n == 0 || t >= ref_t[ref_n - 1]) ref_t[ref_n++] = t;
}

// The disc picture was gone before the side was decided: a pause or a jump? The captions heard before it tell (ref_holds)
static void ref_gap(void) {
    if (!ref_ok) return;
    ref_unsure = true;
    ref_before = ref_n;
}

// The disc picture came back after a long gap, when the clock was at: a new side may have started with it
static void ref_picture(int32_t at, place_t from) {
    side_decided = false;
    if (ref_ok) { ref_gap(); ref_again = true; ref_again_shift = at; return; }   // the one before it is not decided yet
    ref_set(at);
    ref_from = from;
    ref_sure = false;
}

static bool ref_holds(void) { return !ref_unsure || (ref_before >= 8 && magic_score_list(ref_t, ref_before, 0) >= 5.0f); }

// Moves the clock d ms (Magic Sync), without counting it as your time adjustment
static void shift_by(int32_t d) {
    ref_move(d);
    shift_sum += d;
    near_prev = false;
    bool big_move = d >= RESTART_MOVE_MS || d <= -RESTART_MOVE_MS;
    for (int i = 0; i < cand_n; i++) cands[i].d -= d;   // the candidates are places, the clock moved
    if (mode == CLOCK_RUNS) {
        int64_t now = (int64_t)time_us_64();
        t0 -= us_of(d);
        if (t0 > now) t0 = now;
    } else if (mode == CLOCK_PAUSE) {
        int64_t p = (int64_t)pause_ms + d;
        pause_ms = p < 0 ? 0 : (uint32_t)p;
    }
    if (big_move) big_shift_at = clock_ms();          // from here the text is right (the restart question counts up to it)
    reset_text();
}

// The clock is moved d ms and the section's captions follow (before a confirmation, so that they
// end up right in the fingerprint)
static void shift_with_live(int32_t d) {
    if (!d) return;
    shift_by(d);
    magic_live_if(0.0, (double)d, 1.0);
}

static void drift_reset(void) { drift_sum = 0; drift_n = 0; }

// Magic Sync has confirmed the clock and nothing has happened since: the clock is the film's place in the chosen file
static bool place_sure(void) {
    return source >= 0 && mode != CLOCK_STOP && magic == MAGIC_LOCKED && magic_confirmed && !magic_after_gap;
}
// Where the film is then: your own adjustment since the confirmation moved the subtitles, not the film
static int32_t film_place(uint64_t t) { return clock_at_signed(t) - (adjustment - placed_adjustment); }

// The file is left (or chosen again) or the clock reset while the film goes on
static void place_leave(void) {
    if (source >= 0 && side_nr >= 0 && side_nr < n_starts) {
        on_side.ok = true; on_side.crc = file_crc(source); on_side.start = starts[side_nr];
    }
    if (mode != CLOCK_RUNS || !place_sure()) return;
    left_t = time_us_64();
    left_rate = rate;
    left = (place_t){ file_crc(source) != 0, false, file_crc(source), film_place(left_t) };
}

// The disc picture went away at t
static void place_gone(uint64_t t) {
    before.ok = false;
    if (mode == CLOCK_RUNS && source >= 0 && magic == MAGIC_LOCKED && !ref_ok) {
        uint32_t crc = file_crc(source);
        before = (place_t){ crc != 0, !magic_confirmed || magic_after_gap, crc, film_place(t) };
    } else if (left.ok) { before = left; before.ms += (int32_t)((double)((int64_t)t - (int64_t)left_t) * left_rate / 1000.0); }
    left.ok = false;
}

// Did the film come back at a place where a side starts: a known one, or near where the film was?
static bool place_likely(int32_t at, const place_t *from) {
    if (from->ok && from->crc == file_crc(source) && at - from->ms > -NEAR_MS && at - from->ms < NEAR_MS) return true;
    for (int i = 0; i < n_starts; i++) if (at - starts[i] > -2500 && at - starts[i] < 2500) return true;
    return false;
}

// Is it a pause? The film came back at the place at, and was at from before
static bool place_paused(int32_t at, const place_t *from) {
    if (!from->ok) return false;
    int32_t e = at - from->ms;
    if (from->crc == file_crc(source)) return e >= -PAUSE_BACK_MS && e <= PAUSE_ON_MS;
    // Another file can be the same film, timed for another release or at another speed: only sure when far apart
    int32_t near = MID_SIDE_MS + (from->ms > 0 ? from->ms / 20 : 0);
    return e >= -near && e <= near;
}

// The known side that holds the place t, as far as it has been followed (index in starts[]), or -1
static int side_by_place(int32_t t) {
    int k = -1;
    for (int i = 0; i < n_starts; i++)
        if (t >= starts[i] - 2000 && t <= sides[i].max_ms && (k < 0 || starts[i] > starts[k])) k = i;
    return k;
}

// No new side started, and the film is at t: the side that was playing goes on, if the place can be on it
static void side_goes_on(int32_t t) {
    int k = side_nr;
    if (k < 0 && on_side.ok && on_side.crc == file_crc(source))
        for (int i = 0; i < n_starts; i++) if (starts[i] - on_side.start >= -2000 && starts[i] - on_side.start <= 2000) k = i;
    bool fits = k >= 0 && k < n_starts && t >= starts[k] - 2000 && (sides[k].end_ms < 0 || t <= sides[k].end_ms + 10000);
    for (int i = 0; fits && i < n_starts; i++) if (starts[i] > starts[k] && t >= starts[i] + 10000) fits = false;
    if (!fits) k = side_by_place(t);
    if (k >= 0 && side_nr < 0) {
        char s[24]; time_short(starts[k] < 0 ? 0u : (uint32_t)starts[k], s, sizeof s);
        magic_event("Still on the side that started at %s", s);
    }
    side_nr = k;
}

// The rate as text for the log and the web page: "PAL" for a file made for 25 frames/s, otherwise in per cent
static void rate_text(double t, char *dst, size_t max) {
    if (t > 0.9585 && t < 0.9596) snprintf(dst, max, "PAL speed, 4 %% slow");
    else if (t > 1.0422 && t < 1.0432) snprintf(dst, max, "4 %% fast");
    else if (t > 0.99995 && t < 1.00005) snprintf(dst, max, "normal speed");
    else snprintf(dst, max, "%+.2f %%", (t - 1.0) * 100.0);
}

// The file's rate changes. The clock shows k_new instead of clock_ms() and then runs at the new
// rate. The CC times in the section and since the reference are recomputed, so that they belong to the new clock.
static bool known_rate(double t);

// The side number is tied to its side's start, so it follows when that start is moved
static void num_follow(int32_t from, int32_t to) { if (num_nr && num_start == from) num_start = to; }

// What is done stays done. A side that is Done (green and followed to its end) keeps its
// start and its confirmed time; once one side is done the file's speed is kept (it has held for at least 20 min); when
// the whole film is done no side start is learned. Only Forget and Reset Magic Sync change them. From memory (the chosen file).
static int sides_fill(int slot, player_sides_t *dst, bool flash, uint32_t *first);
static bool side_done_at(const player_sides_t *sd, int i);
enum { LOCK_ANY, LOCK_FILM };
static bool rate_kept_said;                         // "rate kept" printed once per chosen file
static bool chosen_locked(int what) {                // about 0.7 kB on core 1's stack with sides_fill
    player_sides_t sd;
    if (source < 0 || sides_fill(source, &sd, false, NULL) <= 0) return false;
    if (what == LOCK_FILM) return player_sides_done(&sd);
    for (int i = 0; i < sd.n; i++) if (side_done_at(&sd, i)) return true;
    return false;
}
// Which sides of the chosen file are done, one bit per index in starts[], and bit 31 for the whole film
static unsigned chosen_done_mask(void) {
    player_sides_t sd;
    unsigned m = 0;
    if (source < 0 || sides_fill(source, &sd, false, NULL) <= 0) return 0;
    for (int i = 0; i < sd.n; i++) if (sd.s[i].index >= 0 && sd.s[i].index < 31 && side_done_at(&sd, i)) m |= 1u << sd.s[i].index;
    if (player_sides_done(&sd)) m |= 1u << 31;          // the whole film: Synced in Files
    return m;
}
static bool chosen_side_done(int k) {               // k = index in starts[]
    player_sides_t sd;
    if (source < 0 || k < 0 || sides_fill(source, &sd, false, NULL) <= 0) return false;
    for (int i = 0; i < sd.n; i++) if (sd.s[i].index == k) return side_done_at(&sd, i);
    return false;
}
// A start at t inside a done side (a new start there would split a finished side). The last known side only where it
// has been followed (up to max_ms): a later side's start beyond it must still be learned.
// A done side whose next side is not known ends about where it was followed to: the next side's start may come a little before.
static bool chosen_inside_done(int32_t t) {
    player_sides_t sd;
    if (source < 0 || sides_fill(source, &sd, false, NULL) <= 0) return false;
    for (int i = 0; i < sd.n; i++) {
        int64_t end = sd.s[i].end_of_file ? (int64_t)sd.s[i].max_ms : sd.s[i].end_kept ? sd.s[i].end - MID_SIDE_MS : sd.s[i].end;
        if (side_done_at(&sd, i) && (int64_t)t > (int64_t)sd.s[i].start + 2000 && (int64_t)t < end) return true;
    }
    return false;
}
// The known side whose part of the file holds t (index in starts[]), -1 = none: the side playing after a refused start
static int chosen_side_at(int32_t t) {
    int k = -1;
    for (int i = 0; i < n_starts; i++) if (starts[i] <= t && (k < 0 || starts[i] > starts[k])) k = i;
    return k;
}

static void rate_switch(double fresh, double k_new) {
    uint32_t k = clock_ms();
    uint32_t c = k_new < 0 ? 0u : (uint32_t)(k_new + 0.5);
    double q = fresh / rate;
    // The side's start is recomputed the same way (it belongs to the same playback as the clock)
    if (start_known) {
        int32_t new_s = (int32_t)floor((double)c + ((double)start_ms - (double)k) * q + 0.5);
        for (int i = 0; i < n_starts; i++)
            if (starts[i] == start_ms) { num_follow(starts[i], new_s); starts[i] = new_s; start_changed = true; break; }
        if (new_s != start_ms) {
            char r[80]; snprintf(r, sizeof r, "MAGI side start recomputed for the rate: %+ld -> %+ld ms", (long)start_ms, (long)new_s);
            printf("Clock: %s\n", r);
        }
        start_ms = new_s;
    }
    // An estimated rate: the confirmed time is counted from now. A known rate: the time counts as before.
    // A small refinement of an estimated rate (under 0.03 %) keeps the time.
    bool was_estimated = rate_estimated;
    rate_estimated = !known_rate(fresh);
    if (rate_estimated && (!was_estimated || fabs(fresh - rate) > 0.0003)) {
        for (int i = 0; i < n_starts; i++) sides[i].confirmed_s = 0;
        confirmed_rest_us = unproved_us = 0; sides_changed = true;
    }
    if (ref_ok) {
        ref_shift = (int32_t)((double)c + ((double)ref_shift - (double)k) * q);
        ref_again_shift = (int32_t)((double)c + ((double)ref_again_shift - (double)k) * q);
        for (int i = 0; i < ref_n; i++) {
            double t = (double)c + ((double)ref_t[i] - (double)k) * q;
            ref_t[i] = t < 0 ? 0u : (uint32_t)(t + 0.5);
        }
    }
    magic_live_if((double)k, (double)c, q);
    rate = fresh;
    rate_changed = true;
    if (mode == CLOCK_RUNS) {
        int64_t now = (int64_t)time_us_64();
        t0 = now - us_of(c);
        if (t0 > now) t0 = now;
    } else if (mode == CLOCK_PAUSE) pause_ms = c;
    after_prev = false; after_latest_t = 0; fp_dev_n = 0;
    magic_t_after = time_us_64();
    drift_reset();
    reset_text();
}

// Known rates: normal, 24 against 23.976 frames/s in both directions, and PAL (25 frames/s) in both directions
static const double KNOWN_RATES[] = { 1.0, 1.001001, 0.999001, 0.959041, 1.042708 };
static bool known_rate(double t) {
    for (int i = 0; i < (int)(sizeof KNOWN_RATES / sizeof KNOWN_RATES[0]); i++)
        if (t > KNOWN_RATES[i] - 0.00001 && t < KNOWN_RATES[i] + 0.00001) return true;
    return false;
}

// A small correction after the confirmation (the check, the fingerprint or the check with the clock kept)
// The correction concerns how the file lies against the disc, so the side's start is moved equally. Otherwise the
// start is recomputed wrongly when the rate changes (the test with 1.002: 2.5 s off). A step after a pause is not corrected here.
static void drift_correct(int32_t d) {
    if (ref_ok) return;                               // the side is not decided: the clock moved with the picture, not with the file
    drift_sum += d;
    if (start_known && side_nr >= 0 && side_nr < n_starts && starts[side_nr] == start_ms && d && !chosen_side_done(side_nr)) {
        num_follow(start_ms, start_ms + d);
        start_ms += d; starts[side_nr] = start_ms; start_changed = true;
        char r[64]; snprintf(r, sizeof r, "MAGI side start follows the correction %+ld ms", (long)d);
        printf("Clock: %s\n", r);
    }
}

// A check after the confirmation with a reliable median (at least 10 captions, small spread). The points
// since the estimate began give a straight line. A slope near a known rate (and reliable enough) gives that rate;
// another slope applies only after 10 min and when it is clearly different from zero.
static bool drift_point(uint32_t k, int32_t med) {
    if (drift_n == DRIFT_POINTS) {                     // oldest out
        memmove(drift_x, drift_x + 1, (DRIFT_POINTS - 1) * sizeof drift_x[0]);
        memmove(drift_y, drift_y + 1, (DRIFT_POINTS - 1) * sizeof drift_y[0]);
        drift_n--;
    }
    drift_x[drift_n] = k; drift_y[drift_n] = drift_sum + med; drift_n++;
    if (drift_n < DRIFT_MIN_N) return false;
    double span = (double)drift_x[drift_n - 1] - (double)drift_x[0];
    if (span < DRIFT_MIN_MS) return false;
    double mx = 0, my = 0;
    for (int i = 0; i < drift_n; i++) { mx += (double)drift_x[i] - drift_x[0]; my += drift_y[i]; }
    mx /= drift_n; my /= drift_n;
    double sxx = 0, sxy = 0;
    for (int i = 0; i < drift_n; i++) { double x = (double)drift_x[i] - drift_x[0] - mx; sxx += x * x; sxy += x * (drift_y[i] - my); }
    if (sxx <= 0) return false;
    double b = sxy / sxx, ssr = 0;                    // slope (ms per ms) and the spread around the line
    for (int i = 0; i < drift_n; i++) { double x = (double)drift_x[i] - drift_x[0] - mx; double e = drift_y[i] - my - b * x; ssr += e * e; }
    double se = sqrt(ssr / (drift_n - 2) / sxx);
    double fresh = rate * (1.0 + b), u = rate * (2.0 * se > 0.00005 ? 2.0 * se : 0.00005);
    char row[112];
    snprintf(row, sizeof row, "MAGI drift %+.3f %% (+-%.3f) over %ld s, %d checks", b * 100.0, 2.0 * se * 100.0,
             (long)(span / 1000), drift_n);
    printf("Clock: %s\n", row);
    int best = 0; double a1 = 1e9, a2 = 1e9;
    for (int i = 0; i < (int)(sizeof KNOWN_RATES / sizeof KNOWN_RATES[0]); i++) {
        double a = fresh > KNOWN_RATES[i] ? fresh - KNOWN_RATES[i] : KNOWN_RATES[i] - fresh;
        if (a < a1) { a2 = a1; a1 = a; best = i; } else if (a < a2) a2 = a;
    }
    bool known = a1 <= (u > 0.0002 ? u : 0.0002) && a2 > 4.0 * u;     // near a known rate and clearly separate from the others
    if (known) fresh = KNOWN_RATES[best];
    // A rate that is already estimated is refined after 5 min (otherwise 10 min)
    // (before 10 min a clearer slope is required: 4 times the uncertainty instead of 3)
    else if (span < (rate_estimated ? DRIFT_MIN_MS : DRIFT_FREE_MS) || (b < 3.0 * se && -b < 3.0 * se)) return false;
    else if (span < DRIFT_FREE_MS && b < 4.0 * se && -b < 4.0 * se) return false;
    else if (!rate_estimated && b < DRIFT_FREE_MIN && -b < DRIFT_FREE_MIN) return false;
    double difference = fresh > rate ? fresh - rate : rate - fresh;
    if (difference < 0.0001) return false;               // the same rate as now
    if (chosen_locked(LOCK_ANY)) {                       // a done side keeps the speed it was followed at
        if (!rate_kept_said) printf("Clock: MAGI rate %.6f kept (a side is done; drift suggests %.6f)\n", rate, fresh);
        rate_kept_said = true;
        return false;
    }
    char before[32], after[32];
    rate_text(rate, before, sizeof before);
    rate_text(fresh, after, sizeof after);
    snprintf(row, sizeof row, "MAGI rate %.6f -> %.6f (%s)", rate, fresh, known ? "known rate" : "estimated");
    printf("Clock: %s\n", row);
    magic_event("The file drifts: speed set to %s (was %s)", after, before);
    // The clock is also moved to where the line says the file is now, so that the error that has built up disappears
    double now_error = my + b * ((double)clock_ms() - drift_x[0] - mx) - drift_sum;
    int32_t moved = (int32_t)now_error;
    rate_switch(fresh, (double)clock_ms() + (moved >= MAGIC_TOLERANCE_MS || moved <= -MAGIC_TOLERANCE_MS ? moved : 0));
    return true;                                      // no sign (Info and the web page show Magic Sync)
}

// The fingerprint measured where the clock stood after a resume (d = the deviation, after a learned step that
// was already applied). The whole step = step_now + d. Three measurements in a row within 0.15 s: the mean becomes the player's step.
static void step_measurement(int32_t d) {
    if (!step_waiting) return;
    step_waiting = false;
    int32_t whole = step_now + d;
    if (d > STEP_MAX_MS || d < -STEP_MAX_MS) return;  // a jump, not a pause
    if (step_n == 3) { step_measured[0] = step_measured[1]; step_measured[1] = step_measured[2]; step_n = 2; }
    step_measured[step_n++] = whole;
    char r[112];
    snprintf(r, sizeof r, "MAGI step after pause %+ld ms (applied %+ld, measured %+ld), measurement %d of 3", (long)whole,
             (long)step_now, (long)d, step_n);
    printf("Clock: %s\n", r);
    if (step_n < 3) return;
    int32_t mn = step_measured[0], mx = step_measured[0], sum = 0;
    for (int i = 0; i < 3; i++) { if (step_measured[i] < mn) mn = step_measured[i]; if (step_measured[i] > mx) mx = step_measured[i]; sum += step_measured[i]; }
    if (mx - mn > STEP_SPREAD_MS) return;
    int32_t mean = (sum + (sum >= 0 ? 1 : -1)) / 3;
    bool first = settings.pause_step_ok != 1;
    int32_t stale = first ? 0 : settings.pause_step_ms;
    if (!first && mean - stale < 20 && stale - mean < 20) return;   // the same step: flash is not written unnecessarily
    settings.pause_step_ms = (int16_t)mean;
    settings.pause_step_ok = 1;
    settings_changed = true;
    char shift_str[24]; shift_text(mean, shift_str, sizeof shift_str);
    snprintf(r, sizeof r, "MAGI the player's step after pause %s: %+ld ms (applied at Play)", first ? "learned" : "adjusted", (long)mean);
    printf("Clock: %s\n", r);
    magic_event("%s the player's step after a pause: %s (applied at Play)", first ? "Learned" : "Adjusted", shift_str);
}

// The clock resumes after a pause. With a learned step the clock is moved as much as the player
// usually jumps ahead (the disc's time is moved, so the side's start and the times before the pause do not change).
#define STEP_MIN_GAP_US 1000000u                 // interruptions shorter than 1 s are not a pause on the player (picture drop-out)
static void step_at_resume(uint64_t gap_us) {
    step_now = 0;
    step_waiting = source >= 0 && gap_us >= STEP_MIN_GAP_US;
    if (!step_waiting || settings.pause_step_ok != 1 || settings.pause_step_ms == 0) return;
    step_now = settings.pause_step_ms;
    int64_t now = (int64_t)time_us_64();
    t0 -= us_of(step_now);
    if (t0 > now) t0 = now;
    reset_text();
    char shift_str[24], r[80]; shift_text(step_now, shift_str, sizeof shift_str);
    snprintf(r, sizeof r, "CLOCK learned step after pause %+ld ms applied", (long)step_now);
    printf("Clock: %s\n", r);
    magic_event("Resumed: clock moved %s (the player's learned step)", shift_str);
}

static void magic_lock(int32_t d, const char *how) {
    magic_mode_t prev = magic;
    cand_n = 0; cand_pending = false;                   // any lock ends the candidates
    bool step_after_gap = fp_paused && magic_after_gap && strcmp(how, "fingerprint") == 0;
    // The section's captions, in the file's time, for the fingerprint later. After an interruption with a small correction
    // (a pause) the captions from before the interruption remain; a large move (a jump) starts over.
    if (magic_after_gap && d > -1000 && d < 1000) magic_pending_add(d);
    else magic_pending_save(d);
    shift_by(d);
    magic_set_mode(MAGIC_LOCKED);
    magic_confirmed = false;
    magic_after_gap = false;
    magic_lock_score_valid = false;
    magic_live_reset(clock_ms());
    magic_prev = near_prev = false;
    magic_t_search = magic_t_score = time_us_64();
    after_prev = false; after_latest_t = 0; fp_dev_n = 0;
    if (prev == MAGIC_DOUBT && d > -3000 && d < 3000) drift_correct(d);   // The check corrected a little: drift?
    else drift_reset();
    if (step_after_gap) {
        char r[64]; snprintf(r, sizeof r, "MAGI step after the gap %+ld ms (the fingerprint)", (long)d);
        printf("Clock: %s\n", r);
        step_measurement(d);
    } else step_waiting = false;                       // A lock in another way does not measure the step
    lock_how = strcmp(how, "fingerprint") == 0 ? 1 : prev == MAGIC_SEARCHING ? 0 : prev == MAGIC_DOUBT || prev == MAGIC_LOCKED ? 2 : 3;
    fp_paused = false; verify_n = 0;                // A new lock: the clock has a new basis
    magic_note(how, d);
    char shift_str[24];
    shift_text(d, shift_str, sizeof shift_str);
    bool big = prev == MAGIC_SEARCHING || d >= MAGIC_SMALL_MS || d <= -MAGIC_SMALL_MS;
    if (!big && d > -100 && d < 100) {               // the clock was already right: no sign
        magic_event("Clock checked %s: right (%s)", strcmp(how, "fingerprint") == 0 ? "by fingerprint" : "quietly", shift_str);
        return;
    }
    magic_event("%s %s: clock moved %s", big ? "Locked" : "Corrected",
                  strcmp(how, "fingerprint") == 0 ? "by fingerprint" : prev == MAGIC_SEARCHING ? "by search" :
                  prev == MAGIC_DOUBT ? "by the check" : "by quiet check", shift_str);
    // The clock does not come up in the corner by itself: the dot says what Magic Sync does, and the clock shows only when you ask for it
}

// The lock has held: the fingerprint is built, the side's start is decided or adjusted, and perhaps the question about restart
// why: empty = the score was enough; otherwise one text for the log and one for the web page
// Implied = where the side would start if playback began when the picture came. If that lies at least
// MID_SIDE_MS into a known side, inside the part that has been confirmed on it, playback cannot have started at the beginning.
// The margin at the top end keeps the next side, which starts about where this one ends in a file for several sides.
static int mid_side(int32_t implied) {
    for (int i = 0; i < n_starts; i++)
        if (implied - starts[i] >= MID_SIDE_MS && sides[i].max_ms >= 0 && implied + MID_SIDE_MS <= sides[i].max_ms) return i;
    return -1;
}

// The place is confirmed: which side plays? Decided once for every picture that came after a long gap (or started the clock)
static void side_decide(void) {
    int32_t now = clock_at_signed(time_us_64());
    bool open = ref_ok, mid = ref_mid, sure = ref_sure;
    int32_t at = ref_shift;                           // where in the file the film was when the picture came
    place_t from = ref_from;
    ref_ok = false;
    if (!open) { side_goes_on(now); return; }
    side_decided = true;
    if (!ref_holds()) unproved_us = 0;
    if (!ref_holds() && !place_likely(at, &from)) {   // a jump since
        magic_event("Side start unknown (%s)", ref_before >= 8 ? "skip" : "too few captions before the gap");
        if (!ref_again) { side_nr = side_by_place(now); return; }
        at = ref_again_shift; from.ok = sure = mid = false;
    }
    if (place_paused(at, &from)) {
        printf("Clock: the film went on where it was before the picture went away: no side start\n");
        side_goes_on(now);
        return;
    }
    if (from.weak && (at < from.ms - OVERLAP_MS || at > from.ms)) from.ok = false;
    if (!from.ok && !sure) {                          // a pause or a side? Not known, but a known side start is still recognized
        int k = -1;
        for (int i = 0; i < n_starts; i++) if (at - starts[i] >= -2000 && at - starts[i] <= 2000) k = i;
        if (k >= 0) {
            char t[24]; time_short(starts[k] < 0 ? 0u : (uint32_t)starts[k], t, sizeof t);
            magic_event("Known side recognized: started at %s (%+ld ms)", t, (long)(at - starts[k]));
        }
        side_nr = k >= 0 ? k : side_by_place(now);
        return;
    }
    // The clock started at the beginning of the side: at is the file's time where the side starts. If it is already in
    // the list (at most 2 s off) it is adjusted, otherwise it is a new side (one file for the whole film covers
    // several sides).
    int k = -1;
    if (!mid)
        for (int i = 0; i < n_starts; i++) { int32_t e = at - starts[i]; if (e >= -2000 && e <= 2000) { k = i; break; } }
    char t[24]; time_short(at < 0 ? 0u : (uint32_t)at, t, sizeof t);
    int inside = k >= 0 ? -1 : side_by_place(now) >= 0 ? side_by_place(now) : mid_side(at);
    if (inside >= 0) {
        // The place is clearly further into a side that has been played than the time played since
        // the picture came, so playback did not start at the beginning of the side: no side start and no question
        magic_event("Started in the middle of a known side: no side start learned");
        side_nr = inside;
        k = -2;
    } else if (mid) {
        // Line21 started while the disc was playing. The place where it started is not the start of a side,
        // and it is not a known side either: nothing is learned and nothing is asked
        magic_event("Line21 started in the middle of a side: no side start learned");
        side_nr = side_by_place(now);
        k = -2;
    } else if (k < 0 && (chosen_locked(LOCK_FILM) || chosen_inside_done(at))) {
        // A finished film, or a finished side, learns no new side start
        // The side that holds this place is the one playing (not "side start unknown" on the dashboard)
        magic_event("%s synced: no side start learned at %s", chosen_locked(LOCK_FILM) ? "The film is" : "That side is", t);
        side_nr = chosen_side_at(at);
        k = -2;
    }
    if (k == -2) {}
    else if (k >= 0) {
        int32_t e = at - starts[k];
        side_nr = k;
        unsigned done = (e >= MAGIC_TOLERANCE_MS || e <= -MAGIC_TOLERANCE_MS) ? chosen_done_mask() : 0;
        if (done & (1u << k)) {
            // A done side keeps its start. A small error (under 2 s) is still
            // corrected a quarter at a time, in the background: with a start saved late the first captions
            // would come late every time. The move is undone if any side would stop being done, so Files never changes.
            int32_t move = e / 4;
            if (e > -DONE_NUDGE_MAX_MS && e < DONE_NUDGE_MAX_MS) {
                int32_t was = starts[k];
                starts[k] += move;
                if ((chosen_done_mask() & done) != done) { starts[k] = was; move = 0; }
                else { num_follow(was, starts[k]); start_changed = true; }
            } else move = 0;
            if (move) {
                time_short(starts[k] < 0 ? 0u : (uint32_t)starts[k], t, sizeof t);
                char shift_str[24]; shift_text(move, shift_str, sizeof shift_str);
                magic_note("done side: start adjusted", move);
                magic_event("Saved side start adjusted %s (measured %+ld ms, now %s)", shift_str, (long)e, t);
            } else magic_note("done side: start kept", e);   // the log only
        } else if (e >= MAGIC_TOLERANCE_MS || e <= -MAGIC_TOLERANCE_MS) {   // Small deviations are variation
            // A quarter of the deviation, so that the saved start settles in the middle of the
            // player's spread (a side can start about +-0.4 s differently each time) instead of jumping with it
            int32_t move = e / 4;
            int32_t was = starts[k];
            starts[k] += move;
            if (done && (chosen_done_mask() & done) != done) {   // nor may it end a neighbour's done status
                starts[k] = was;
                magic_note("side start kept (a done side next to it)", e);
            } else {
                num_follow(was, starts[k]); start_changed = true;
                time_short(starts[k] < 0 ? 0u : (uint32_t)starts[k], t, sizeof t);
                char shift_str[24]; shift_text(move, shift_str, sizeof shift_str);
                magic_note("side start adjusted", move);
                magic_event("Saved side start adjusted %s (measured %+ld ms, now %s)", shift_str, (long)e, t);
            }
        }
    } else {
        if (n_starts == FILE_STARTS_MAX) {
            // The list is full: the oldest side that is not done makes room (a done side stays)
            int out = 0;
            while (out < n_starts && chosen_side_done(out)) out++;
            if (out == n_starts) out = 0;                 // all eight done (no film has that many sides): the oldest
            if (num_nr && num_start == starts[out]) num_nr = 0;   // the number goes with the side
            memmove(starts + out, starts + out + 1, (size_t)(FILE_STARTS_MAX - 1 - out) * sizeof starts[0]);
            memmove(sides + out, sides + out + 1, (size_t)(FILE_STARTS_MAX - 1 - out) * sizeof sides[0]);
            n_starts--;
        }
        sides[n_starts] = FILE_SIDE_NONE;
        side_nr = n_starts;
        starts[n_starts++] = at; start_changed = true;
        magic_note("side start (new)", at);
        magic_event("Side start learned: %s in the file (%d known)", t, n_starts);
    }
    if (k != -2) { start_known = true; start_ms = k >= 0 ? starts[k] : at; }
    // The text was wrong at the beginning of the side: offer a restart from the beginning,
    // only when enough was missed (RESTART_MIN_*); a known side found in a few seconds asks nothing
    // big_shift_at = 0: only small moves (each under 2 s), so the text was never far off: no question
    if (k != -2 && !restart_asked && big_shift_at && (shift_sum > RESTART_MOVE_MS || shift_sum < -RESTART_MOVE_MS)) {
        uint32_t side0 = at < 0 ? 0u : (uint32_t)at;
        uint32_t right_at = big_shift_at;
        uint32_t first = 0;
        int missed = right_at > side0 ? magic_srt_between(side0, right_at, &first) : 0;
        uint32_t span = missed ? right_at - first : 0;
        int64_t after_s = (int64_t)right_at - at;      // from the side's start, also when it lies before the file's 0
        uint32_t after = after_s > 0 ? (uint32_t)after_s : 0;
        char a[16];
        if (after >= 3600000u)
            snprintf(a, sizeof a, "%lu:%02lu:%02lu", (unsigned long)(after / 3600000u),
                     (unsigned long)(after / 60000u % 60u), (unsigned long)(after / 1000u % 60u));
        else snprintf(a, sizeof a, "%lu:%02lu", (unsigned long)(after / 60000u), (unsigned long)(after / 1000u % 60u));
        if (missed >= RESTART_MIN_CAPTIONS && span >= RESTART_MIN_MS) {
            restart_asked = true;
            side_ask_to = time_us_64() + RESTART_ASK_US;
            char r1[40]; snprintf(r1, sizeof r1, "Synced after %s. Restart?", a);
            show_message(r1, settings.button[BUTTON_BACK] ? "OK yes · Back no" : "OK yes", RESTART_ASK_US / 1000000u);
            side_ask_msg = message_shown();
            disc_log_note("CLOCK question: restart from the beginning (20 s)");
            magic_event("Question shown: restart? Synced after %s, %d captions missed over %lu s", a, missed,
                        (unsigned long)(span / 1000u));
        } else
            magic_event("No restart question: synced after %s, %d captions missed over %lu s", a, missed,
                        (unsigned long)(span / 1000u));
    }
}

static void magic_confirm(const char *why, const char *why_one) {
    magic_set_mode(MAGIC_LOCKED);
    magic_confirmed = true;
    placed_adjustment = adjustment;
    magic_after_gap = false;
    cand_n = 0; cand_pending = false;
    magic_t_after = time_us_64();
    after_prev = false; after_latest_t = 0; fp_dev_n = 0;
    fp_fresh();
    int fresh = magic_pending_to_fp2(!fp_paused);   // After an interruption only those from before
    fp_full_check();
    if (why[0]) magic_event("Confirmed (%s), +%d fingerprint lines", why_one, fresh);
    else magic_event("Confirmed, +%d fingerprint lines", fresh);
    side_decide();
    on_side.ok = side_nr >= 0 && side_nr < n_starts;  // not known which side: nor is it later, after a pause
    on_side.crc = file_crc(source);
    if (on_side.ok) on_side.start = starts[side_nr];
}
static void magic_begin_search(void) {
    magic_set_mode(MAGIC_SEARCHING);
    magic_heard = 0;
    magic_event("Searching");
}

static void magic_search_result(magic_answer_t s, uint32_t k);

// The rate the scaled search tries: PAL for a normal file, otherwise back to normal
static double magic_try_scale(void) {
    return (rate > 0.99 && rate < 1.01) ? (double)MAGIC_RATE_PAL : 1.0 / rate;
}

// The lock seems wrong (score under -2): the clock stays while a new search decides, same place = confirmed,
// another place (twice) = the clock is moved there.
static void magic_doubt(uint64_t now, float p) {
    magic_event("Lock doubtful (score %.1f): checking, clock kept", (double)p);
    magic_set_mode(MAGIC_DOUBT);
    magic_confirmed = false;
    magic_after_gap = false;
    magic_heard = 0;
    magic_live_reset(clock_ms());
    magic_prev = near_prev = false;
    magic_t_search = now - MAGIC_SEARCH_US;                    // the first search as soon as there are captions
}

// A small correction after the confirmation (the text has drifted)
static void magic_correct(int32_t d, const char *how, const char *how_one) {
    shift_by(d);
    magic_live_reset(clock_ms());                 // the old times applied before the correction
    after_prev = false; after_latest_t = 0; fp_dev_n = 0;
    magic_note(how, d);
    char shift_str[24];
    shift_text(d, shift_str, sizeof shift_str);
    magic_event("Corrected %s after confirmation: clock moved %s", how_one, shift_str);
    drift_correct(d);                                     // Does the file drift? Then the rate is changed
}

// After an interruption without known captions: the SRT file's median now against the one just before it shows the player's step
static void fp_file_check(int32_t med) {
    bool base = before_nm >= MAGIC_AFTER_MIN_CAP && before_spread <= MAGIC_AFTER_SPREAD;
    int32_t step = med - (base ? before_med : 0);
    bool move = step >= MAGIC_TOLERANCE_MS || step <= -MAGIC_TOLERANCE_MS;
    if (move) { shift_with_live(step); magic_note("corrected by the file after the gap", step); }
    fp_paused = false; verify_n = 0;
    after_prev = false; after_latest_t = 0; fp_dev_n = 0;
    magic_pending_add(0);                         // what was heard since the interruption
    magic_event("The file shows the clock %s after the gap: +%d fingerprint lines", move ? "was off" : "is right",
                magic_pending_to_fp2(false));
}

// The check after the confirmation (Auto only). Every 30 s the 20 latest captions are compared with
// the SRT file. A deviation of at least 0.4 s (the median) that shows twice in a row is corrected; a large deviation
// (the score under -2 and no better place within ±2 s) leads to the check with the clock kept.
static void magic_after_check(uint64_t now) {
    if (settings.magic_choice != 0 || now - magic_t_after < MAGIC_AFTER_US) return;
    uint32_t t[MAGIC_AFTER_N];
    int n = magic_live_latest(t, MAGIC_AFTER_N);
    if (n < MAGIC_AFTER_N) return;
    // Two checks in a row should be based on different captions: wait until at least 10 of the 20 are new
    int added = 0;
    for (int i = 0; i < n; i++) if (t[i] > after_latest_t) added++;
    if (added < MAGIC_AFTER_NEW) return;
    magic_t_after = now;
    after_latest_t = t[0] > t[n - 1] ? t[0] : t[n - 1];
    float p0 = magic_score_list(t, n, 0), pb = p0;
    int32_t bd = 0;
    for (int32_t d = -MAGIC_AFTER_MAX_MS; d <= MAGIC_AFTER_MAX_MS; d += 100) {
        float p = magic_score_list(t, n, d);
        if (p > pb + 0.01f) { pb = p; bd = d; }
    }
    magic_latest_score = p0; magic_score_valid = true;
    char row[140];
    int32_t med, spr;
    int nm = magic_median_deviation(t, n, 1500, &med, &spr);
    snprintf(row, sizeof row, "MAGI after-check score %.1f at 0, %.1f at %+ld ms, median %+ld ms (%d cap, spread %ld)",
             (double)p0, (double)pb, (long)bd, (long)med, nm, (long)spr);
    printf("Clock: %s\n", row);
    if (fp_paused && nm >= MAGIC_AFTER_MIN_CAP && spr <= MAGIC_AFTER_SPREAD) {
        fp_file_check(med);
        return;
    }
    // A reliable median is a point for the estimate of the drift (at the middle of the captions)
    if (nm >= 10 && spr <= MAGIC_AFTER_SPREAD) {
        uint32_t lo = t[0], hi = t[0];
        for (int i = 1; i < n; i++) { if (t[i] < lo) lo = t[i]; if (t[i] > hi) hi = t[i]; }
        if (drift_point(lo + (hi - lo) / 2, med)) return;   // the rate changed: the check starts over
    }
    // Correction: the median of the distance to the nearest SRT caption is at least 0.4 s in the same direction in two checks
    // in a row (different captions). CC and SRT differ ±0.3 s here and there even with the right file, hence 0.4 s.
    // If the error is larger than about 1 s the median becomes unreliable (the nearest SRT caption may be another caption). Then
    // the score applies: the best place at least 0.7 s away and at least 5 points better than the clock's place.
    int32_t dev = 0;
    if (nm >= MAGIC_AFTER_MIN_CAP && spr <= MAGIC_AFTER_SPREAD && (med >= MAGIC_AFTER_LIMIT_MS || med <= -MAGIC_AFTER_LIMIT_MS)) dev = med;
    else if ((bd >= MAGIC_AFTER_BIG_MS || bd <= -MAGIC_AFTER_BIG_MS) && pb >= 7.0f && pb - p0 >= 5.0f) dev = bd;
    if (dev) {
        if (after_prev && ((dev > 0) == (after_prev_d > 0)))
            magic_correct((dev + after_prev_d) / 2, "corrected (after-check)", "by the check");
        else { after_prev = true; after_prev_d = dev; }
        return;
    }
    after_prev = false;
    if (p0 < MAGIC_ERROR_LIMIT && pb < 5.0f) magic_doubt(now, p0);
}

// The score was enough after an interruption. The lock stays, but new captions are kept out of the fingerprint
// until known captions have shown where the clock stands (fp_paused). The medians against the SRT file before and after
// the interruption are logged to be compared with the fingerprint's measurement; they do not correct, because in tests on a computer
// the SRT file and CC differ up to about 0.4 s from one minute to the next, as much as the step.
static void magic_after_gap_check(void) {
    uint32_t t[MAGIC_AFTER_N];
    int n = magic_live_latest(t, MAGIC_AFTER_N);
    int32_t med = 0, spr = 0;
    int nm = magic_median_deviation(t, n, 1500, &med, &spr);
    char row[112];
    snprintf(row, sizeof row, "MAGI after the gap: median %+ld ms (%d cap, spread %ld), before %+ld ms (%d cap, spread %ld)",
             (long)med, nm, (long)spr, (long)before_med, before_nm, (long)before_spread);
    printf("Clock: %s\n", row);
    magic_confirm(" after the gap", "after the gap");
}

// ---- Candidate places ----
// t_picture = when the disc picture came; at_clock = include where the clock stands now (after a gap)
static void cand_setup(uint64_t t_picture, bool at_clock) {
    cand_n = 0; cand_pending = false;
    if (source < 0 || settings.magic_choice != 0 || magic_srt_count() < 3 || magic == MAGIC_OFF) return;
    uint64_t now = time_us_64();
    int32_t k = clock_at_signed(now);
    int32_t since = (int32_t)((double)(now - t_picture) * rate / 1000.0);   // the clock's time since the picture
    cand_t_picture = t_picture;
    if (at_clock) cands[cand_n++] = (cand_t){ 0, CAND_POINT_MS, CAND_CONTINUE };
    bool near_zero = false;
    for (int i = 0; i < n_starts && cand_n < CAND_MAX - 1; i++) {
        int32_t d = starts[i] + since - k;
        if (starts[i] > -CAND_FILE_MS && starts[i] < CAND_FILE_MS) near_zero = true;
        bool dup = false;                              // the same place as one already listed
        for (int j = 0; j < cand_n; j++) if (d - cands[j].d < 2 * CAND_POINT_MS && cands[j].d - d < 2 * CAND_POINT_MS) dup = true;
        if (!dup) cands[cand_n++] = (cand_t){ d, CAND_POINT_MS, (int8_t)i };
    }
    if (!near_zero) cands[cand_n++] = (cand_t){ since - k, CAND_FILE_MS, CAND_FILE_START };
    if (cand_n < 2) { cand_n = 0; return; }          // one candidate alone is not a choice: the ordinary search decides
    char row[96];
    snprintf(row, sizeof row, "MAGI candidates: %d (%s%d side starts, file start %s)", cand_n, at_clock ? "clock, " : "",
             n_starts, near_zero ? "is a side start" : "+-10 s");
    printf("Clock: %s\n", row);
}

// A search answer arrived: score the other candidates a few evaluations per loop, then decide (cand_tick)
static void cand_answer(magic_answer_t s) {
    if (!cand_n) return;
    cand_s = s; cand_pending = true; cand_i = 0; cand_e = -cands[0].half;
    for (int i = 0; i < cand_n; i++) cand_score[i] = -99.0f;
}

static void cand_decide(void) {
    const magic_answer_t s = cand_s;
    int j = -1;
    for (int i = 0; i < cand_n && j < 0; i++) if (s.d >= cands[i].d - cands[i].half && s.d <= cands[i].d + cands[i].half) j = i;
    if (j < 0) return;                                // the search's best place is not a candidate
    float other = -99.0f;
    for (int i = 0; i < cand_n; i++) if (i != j && cand_score[i] > other) other = cand_score[i];
    char row[96];
    snprintf(row, sizeof row, "MAGI candidate %d: score %.1f, other candidates %.1f, search second %.1f (%d cap)",
             j, (double)s.best, (double)other, (double)s.second, s.captions);
    printf("Clock: %s\n", row);
    if (s.best < CAND_MIN || s.best - other < CAND_LEAD || s.best - s.second < CAND_GLOBAL) return;
    int8_t side = cands[j].side;
    // The lock is kept after a gap (or is being checked): if it held, the check confirms it with the
    // pause protections (fp_paused, the step after the gap), so the clock's own place does not lock here
    if (side == CAND_CONTINUE && magic == MAGIC_LOCKED && magic_after_gap) return;
    if (side == CAND_CONTINUE && magic == MAGIC_DOUBT) return;
    cand_n = 0;
    magic_event("Found at a candidate: %s", side >= 0 ? "a known side start" : side == CAND_FILE_START ? "the start of the file" :
                "where the clock was");
    magic_lock(s.d, "candidate");
}

// Scores the other candidates, CAND_EVALS evaluations per loop. True while it works (the search waits meanwhile).
static bool cand_tick(void) {
    if (!cand_pending) return false;
    if (!cand_n) { cand_pending = false; return false; }
    uint32_t k = clock_ms();
    for (int n = 0; n < CAND_EVALS && cand_i < cand_n; n++) {
        const cand_t *c = &cands[cand_i];
        float p = magic_score(c->d + cand_e, k);
        if (p > cand_score[cand_i]) cand_score[cand_i] = p;
        cand_e += c->half > CAND_POINT_MS ? 500 : 250;
        if (cand_e > c->half) { cand_i++; if (cand_i < cand_n) cand_e = -cands[cand_i].half; }
    }
    if (cand_i < cand_n) return true;
    cand_pending = false;
    cand_decide();
    return false;
}

// The same place was found twice, and it is the clock's place (true: nothing more to do)
static bool magic_same_place(int32_t d) {
    if (!(magic == MAGIC_DOUBT || (magic == MAGIC_LOCKED && magic_after_gap)) || d <= -1000 || d >= 1000) return false;
    shift_with_live(d);                               // The captions follow to the fingerprint
    if (magic == MAGIC_DOUBT) drift_correct(d);
    magic_note("the check found the same place", d);
    if (magic == MAGIC_DOUBT) magic_confirm(" after check", "the check found the same place");
    else magic_confirm(" after the gap", "after the gap, same place");
    return true;
}

static void near_result(magic_answer_t s) {
    bool ok = s.captions >= 4 && s.best >= NEAR_A && s.best - s.second >= NEAR_B;
    if (ok && near_prev && s.d - near_prev_d < 500 && near_prev_d - s.d < 500 && (s.d <= -1000 || s.d >= 1000)) {
        near_now = near_prev = false;                 // (at the clock's own place the ordinary check decides)
        magic_t_search = time_us_64();
        magic_lock(s.d, "near where the film was");
        return;
    }
    near_prev = ok; near_prev_d = s.d;
}

static void magic_tick(void) {
    if (magic == MAGIC_OFF || mode != CLOCK_RUNS || magic_manual) return;
    uint64_t now = time_us_64();
    if (magic == MAGIC_LOCKED) {                          // does the lock hold? Otherwise it is checked, with the clock kept
        if (magic_confirmed) { magic_after_check(now); return; }
        if (now - magic_t_score >= MAGIC_SEARCH_US && magic_live_count() >= MAGIC_CHECK_N) {
            magic_t_score = now;
            float p = magic_score(0, clock_ms());
            magic_latest_score = p; magic_score_valid = true;
            magic_lock_score = p; magic_lock_score_valid = true;
            { char row[64]; snprintf(row, sizeof row, "MAGI score check %.1f (%d cap)", (double)p, magic_live_count()); printf("Clock: %s\n", row); }
            if (p >= 5.0f) {
                if (magic_after_gap) { magic_after_gap_check(); return; }
                magic_confirm("", NULL);
                return;
            }
            if (p < MAGIC_ERROR_LIMIT) { magic_doubt(now, p); return; }
        }
        if (!magic_after_gap) return;              // after an interruption the box also searches, quietly
    }
    if (magic == MAGIC_DOUBT && magic_heard >= MAGIC_GIVE_UP_N) {
        magic_event("Check gave no answer in %d captions, clock kept", MAGIC_GIVE_UP_N);
        magic_set_mode(MAGIC_LOCKED);                   // confirmed or checked again as after a lock
        magic_t_search = now;
        magic_live_reset(clock_ms());
        return;
    }
    if (magic == MAGIC_SEARCHING) {
        if (magic_heard >= MAGIC_GIVE_UP_N) {
            magic_set_mode(MAGIC_OFF);
            magic_event("No match in %d captions, Magic Sync stopped", MAGIC_GIVE_UP_N);
            show_message("Magic Sync: no match", "Right file for this side?", 6);   // you must act: kept
            return;
        }
    }
    if (cand_tick()) return;                                 // the candidates are scored first
    if (near_now && !magic_search_running() && magic_live_count() < 4) near_now = false;
    if (magic_search_running()) {                           // the search continues a few ms per loop
        bool done;
        do done = magic_search_step(); while (!done && time_us_64() - now < MAGIC_STEP_US);
        uint64_t turns = time_us_64() - now;
        magic_search_work += turns;
        if (turns > magic_search_max) magic_search_max = turns;
        if (!done) return;
        magic_answer_t s = magic_search_answer();
        if (near_now) { near_result(s); return; }    // still set: the whole file is searched next
        char row[128];
        snprintf(row, sizeof row, "MAGI search%s %lu ms work, longest loop %lu ms, %lu ms total, %d cap, score %.1f/%.1f",
                 magic_search_rate ? " (PAL rate)" : "",
                 (unsigned long)(magic_search_work / 1000u), (unsigned long)((magic_search_max + 999u) / 1000u),
                 (unsigned long)((time_us_64() - magic_search_t0) / 1000u), s.captions, (double)s.best, (double)s.second);
        printf("Clock: %s\n", row);
        magic_search_result(s, magic_search_k);
        return;
    }
    if (now - magic_t_search < MAGIC_SEARCH_US || magic_live_count() < 4) return;
    // First around the place where the film was, which needs less proof, then the whole file with the same captions
    if (!near_now && ref_ok && !ref_unsure && ref_from.ok && ref_from.crc == file_crc(source)) {
        int32_t d = ref_from.ms - ref_shift;
        magic_search_k = clock_ms();
        if (magic_search_begin(d - NEAR_MS, d + NEAR_MS, magic_search_k)) { near_now = true; return; }
    }
    near_now = false;
    magic_t_search = now;
    magic_search_t0 = now;
    magic_search_work = magic_search_max = 0;
    magic_search_k = clock_ms();
    magic_search_nr++;
    // Every third search (with at least 25 captions) tries whether the file is made for PAL
    // If the file already has another rate, normal rate is tried instead
    magic_search_rate = (magic == MAGIC_SEARCHING || magic == MAGIC_CHECKING) && magic_live_count() >= MAGIC_RATE_N && magic_search_nr % 3 == 0 &&
                        !chosen_locked(LOCK_ANY);   // the speed is kept once a side is done
    magic_search_begin_scale(-2000000000, 2000000000, magic_search_k, magic_search_rate ? (float)magic_try_scale() : 1.0f);
}

static void magic_search_result(magic_answer_t s, uint32_t k) {
    if (magic_search_rate) {                              // The test with the other rate
        magic_search_rate = false;
        // The other rate matches clearly better: the clock gets it and locks directly (confirmed as usual)
        if (s.locked && s.best >= magic_normal_score + MAGIC_B) {
            double shift_str = magic_try_scale();
            uint32_t k_now = clock_ms(), ls = magic_live_begin();
            char before[32], after[32];
            rate_text(rate, before, sizeof before);
            rate_text(rate * shift_str, after, sizeof after);
            char row[96];
            snprintf(row, sizeof row, "MAGI rate %.6f -> %.6f (the search)", rate, rate * shift_str);
            printf("Clock: %s\n", row);
            magic_event("File speed set to %s (was %s): captions match better", after, before);
            rate_switch(rate * shift_str, (double)ls + ((double)k_now - (double)ls) * shift_str);   // as in the scaled search
            magic_lock(s.d, "lock with other rate");
        }
        return;
    }
    magic_latest_score = s.best; magic_score_valid = true;
    magic_normal_score = s.best;
    if (s.locked && magic_prev && s.d - magic_prev_d < 500 && magic_prev_d - s.d < 500) {
        if (magic_same_place(s.d)) return;
        magic_lock(s.d, magic == MAGIC_SEARCHING ? "lock" : magic == MAGIC_DOUBT ? "check, other place" :
                      magic == MAGIC_LOCKED ? "after gap, other place" : "quiet check");
        return;
    }
    magic_prev = s.locked;
    magic_prev_d = s.d;
    cand_answer(s);                                         // is the best place one of the candidates?
    // The quiet check shows the sign only when CC contradicts the clock
    if (magic == MAGIC_CHECKING && magic_live_count() >= MAGIC_CHECK_N && magic_score(0, k) < -2.0f) magic_begin_search();
}

static const char *source_name(void) {
    if (source == TEXT_OFF) return "Off";
    const file_header_t *h = file_header(source);
    return h ? h->name : "CC";
}

// The subtitle choice says when the disc has no CC (the box has looked for 60 s with a disc picture)
static bool cc_missing(void) { return !strcmp(web_cc_state(), "none"); }

const char *player_source_name(void) {
    if (source == TEXT_CC) return cc_missing() ? "No captions found" : "Closed captions (CC)";
    return source_name();
}

bool player_cc_chosen(void) { return source == TEXT_CC; }
bool player_text_chosen(void) { return source != TEXT_OFF; }

// ---- The recording ----
static void log_write_caption(uint32_t end) {
    if (!is_open) return;
    is_open = false;
    if (end <= open_start) end = open_start + 1;
    char a[13], b[13], post[400];
    srt_time_text(open_start, a);
    srt_time_text(end, b);
    int n = snprintf(post, sizeof post, "%lu\r\n%s --> %s\r\n", (unsigned long)(log_count + 1), a, b);
    for (int i = 0; i < open_count; i++)
        n += snprintf(post + n, sizeof post - (size_t)n, "%s\r\n", open_text[i]);
    n += snprintf(post + n, sizeof post - (size_t)n, "\r\n");
    if (n >= (int)sizeof post) return;
    if (log_len + (uint32_t)n > BUFFER_MAX) {
        printf("Recording: the buffer is full\n");
        return;
    }
    memcpy(shared_buffer + log_len, post, (size_t)n);
    log_len += (uint32_t)n;
    log_count++;
    if (open_damaged) log_damaged++;
}

static bool log_begin(void) {
    if (recording_now) return true;
    if (buffer_owner != BUFFER_FREE) {
        bool rec_log = buffer_owner == BUFFER_DISC_LOG;
        // A firmware update may be using the buffer
        printf("Recording: %s, try again\n", rec_log ? "the Line21 log is on" : "the buffer is in use (firmware update)");
        show_message("Recording not started", rec_log ? "Log is running" : "Line21 is busy", 4);
        return false;
    }
    // Space for the longest recording. The oldest logs make room, and it is kept for it
    if (!file_make_room(BUFFER_MAX, true, file_seq_now())) {
        printf("Recording: not enough space\n");
        show_message("Recording not started", "Not enough space", 4);
        selected = false;
        return false;
    }
    if (!buffer_take(BUFFER_RECORDING)) return false;
    file_keep(BUFFER_MAX, true);
    recording_now = true;
    log_len = log_count = log_damaged = 0;
    is_open = false;
    if (cc_now_count > 0) {                            // the text shown right now is counted from now
        is_open = true; open_start = clock_ms();
        memcpy(open_text, cc_now, sizeof open_text); open_count = cc_now_count;
    }
    if (rec_gone_us) rec_gone_us = time_us_64();      // the 30 s count from the start, if the picture is not there yet
    printf("CC recording: started at %lu ms\n", (unsigned long)clock_ms());
    return true;
}

static void log_save(void) {
    if (!recording_now) return;
    log_write_caption(clock_ms());
    recording_now = false;
    file_keep(0, true);                                // the space kept for it is used now (or not needed)
    if (log_count == 0) {
        buffer_give(BUFFER_RECORDING);
        printf("CC recording: no text came, nothing was saved\n");
        show_message("Recording stopped", "No captions received", 4);
        return;
    }
    char name[48];
    file_new_name(name, sizeof name, "cc", ".srt");          // "cc-…", not "cc-log-…" (not taken for a log)
    srt_info_t info;
    int error = srt_check(shared_buffer, log_len, &info) != 0 ? -2 : -3;
    for (int k = 0; k < 2 && error == -3; k++) {        // -3 = not enough space; then logs make room once
        int slot = file_free();
        error = slot < 0 ? -3 : file_save(slot, name, shared_buffer, log_len, &info);
        if (error == -3 && (k || !file_make_room(log_len, true, file_seq_now()))) break;
    }
    buffer_give(BUFFER_RECORDING);
    if (error) {
        printf("CC recording: could not be saved (%s)\n", error == -3 ? "not enough space" : "write error");
        show_message("Recording not saved", error == -3 ? "Not enough space" : "Flash write error", 6);
        return;
    }
    printf("CC recording: saved as %s, %lu captions, %lu bytes\n", name, (unsigned long)log_count, (unsigned long)log_len);
    if (rec_side_over) show_message("Recording saved", "The side is over", 4);
}

// Can the clock be moved d ms by the fingerprint alone? It holds only what has been played, so on a side that is new it can only be
// wrong (a scene that comes twice in the film). When nothing has happened since the picture came, the film is where it was
// or at the start of a side; another place needs the search in the file.
static bool fp_plausible(int32_t d) {
    if (!ref_ok || ref_unsure || ref_mid || (!ref_sure && (!ref_from.ok || ref_from.weak))) return true;
    if (magic == MAGIC_LOCKED && !magic_after_gap && d > -600 && d < 600) return true;
    int32_t at = ref_shift + d;
    if ((ref_from.ok && ref_from.crc != file_crc(source)) || place_likely(at, &ref_from)) return true;
    return side_by_place(clock_at_signed(time_us_64()) + d) < 0;   // on a side that is known the film has come from its start
}

void player_cc(const char row[2][128], int count, uint8_t damaged) {
    bool same = count == cc_now_count;
    for (int i = 0; same && i < count; i++) if (strcmp(row[i], cc_now[i]) != 0) same = false;
    if (same) return;
    memcpy(cc_now, row, sizeof cc_now);
    cc_now_count = count;
    if (damaged && count > 0) {                        // Why the caption counts as damaged
        char r[64];
        snprintf(r, sizeof r, "CC damaged caption (%s%s%s)", (damaged & 1u) ? "parity error" : "",
                 (damaged & 3u) == 3u ? ", " : "", (damaged & 2u) ? "lost line" : "");
        printf("%s\n", r);
    }
    if (magic != MAGIC_OFF && !magic_manual && mode == CLOCK_RUNS && count > 0) {
        uint32_t t = clock_ms();
        if (magic_live_add2(t, row, count, damaged)) {
            ref_cc(t);
            magic_heard++;
            fp_fresh();
            uint16_t chksum = damaged ? 0 : magic_checksum(row, count);
            int32_t d;
            if (magic == MAGIC_LOCKED && magic_confirmed && fp_paused) {
                // After an interruption nothing is added. Three known captions that agree with each other
                // (at most 0.3 s apart) show where the clock stands: if they deviate at least 0.3 s the clock is corrected.
                if (magic_fp_compare(t, chksum, &d)) {
                    if (verify_n == 3) { verify_d[0] = verify_d[1]; verify_d[1] = verify_d[2]; verify_n = 2; }
                    verify_d[verify_n++] = d;
                    if (verify_n == 3) {
                        int32_t a = verify_d[0], b = verify_d[1], c = verify_d[2];
                        int32_t mn = a < b ? (a < c ? a : c) : (b < c ? b : c);
                        int32_t mx = a > b ? (a > c ? a : c) : (b > c ? b : c);
                        if (mx - mn <= MAGIC_TOLERANCE_MS) {
                            int32_t m = a + b + c - mn - mx;
                            char r[64]; snprintf(r, sizeof r, "MAGI step after the gap %+ld ms (the fingerprint)", (long)m);
                            printf("Clock: %s\n", r);
                            fp_paused = false; verify_n = 0;
                            step_measurement(m);
                            if (m >= MAGIC_TOLERANCE_MS || m <= -MAGIC_TOLERANCE_MS) {
                                shift_by(m);
                                magic_live_reset(clock_ms());
                                after_prev = false; after_latest_t = 0; fp_dev_n = 0;
                                char shift_str[24]; shift_text(m, shift_str, sizeof shift_str);
                                magic_note("corrected by fingerprint after the gap", m);
                                magic_event("After the gap the clock was %s off: corrected by the fingerprint", shift_str);
                            } else magic_event("Known captions agree with the clock: fingerprint grows again");
                        }
                    }
                }
            }
            else if (magic == MAGIC_LOCKED && magic_confirmed) {
                // If the caption already existed, the deviation shows whether the clock has drifted. Three in a row
                // in the same direction (at least 0.3 s, at most 0.3 s apart) are corrected, only in Auto.
                bool known = magic_fp_add_d(t, chksum, &d);
                fp_full_check();
                if (known && settings.magic_choice == 0) {
                    if (d >= MAGIC_TOLERANCE_MS || d <= -MAGIC_TOLERANCE_MS) {
                        if (fp_dev_n == 3) { fp_dev[0] = fp_dev[1]; fp_dev[1] = fp_dev[2]; fp_dev_n = 2; }
                        fp_dev[fp_dev_n++] = d;
                        if (fp_dev_n == 3) {
                            int32_t a = fp_dev[0], b = fp_dev[1], c = fp_dev[2];
                            int32_t mn = a < b ? (a < c ? a : c) : (b < c ? b : c);
                            int32_t mx = a > b ? (a > c ? a : c) : (b > c ? b : c);
                            if (mx - mn <= MAGIC_TOLERANCE_MS && ((mn > 0) == (mx > 0)))
                                magic_correct(a + b + c - mn - mx, "corrected by the fingerprint (after-check)", "by the fingerprint");
                        }
                    } else fp_dev_n = 0;
                }
            }
            else if (magic_fp_match(t, chksum, &d, fp_plausible)) {
                // Fix 3: if the fingerprint points to the same place as the lock, it is confirmed directly. The fingerprint is based on
                // CC itself and weighs more than the score against the SRT file, which can be poor where the files differ.
                if ((magic == MAGIC_LOCKED || magic == MAGIC_DOUBT) && d > -MAGIC_FP_EQUAL_MS && d < MAGIC_FP_EQUAL_MS) {
                    shift_with_live(d);                       // The captions follow to the fingerprint
                    if (magic == MAGIC_DOUBT) drift_correct(d);
                    if (fp_paused) {                     // The fingerprint shows how the clock jumped
                        char r[64]; snprintf(r, sizeof r, "MAGI step after the gap %+ld ms (the fingerprint)", (long)d);
                        printf("Clock: %s\n", r);
                        fp_paused = false; verify_n = 0;
                        step_measurement(d);
                    }
                    magic_note("the fingerprint confirms", d);
                    magic_confirm(" by the fingerprint", "the fingerprint agrees");
                } else magic_lock(d, "fingerprint");
            }
        }
    }
    if (!recording_now || mode != CLOCK_RUNS) return;
    uint32_t now = clock_ms();
    log_write_caption(now);
    if (count > 0) {
        is_open = true; open_start = now; open_damaged = damaged;
        memcpy(open_text, row, sizeof open_text); open_count = count;
    }
}

void player_recording(bool pa) {
    selected = pa;
    printf("CC recording: %s\n", pa ? "chosen (records while the clock runs)" : "off");
    if (pa && mode != CLOCK_STOP) log_begin();
    if (!pa) log_save();
}

// ---- The clock ----
static void reset_text(void) {
    markers = (srt_markers_t){0, 0};
    shown_id = 0;
    shown_count = 0;
}

void player_stop(void) {
    if (mode == CLOCK_STOP) return;
    bool saving = recording_now;
    if (saving) log_save();                 // saved while the clock still has its time
    mode = CLOCK_STOP;
    reset_text();
    magic_save_fp();
    side_ask_to = 0;
    printf("Clock: stop\n");
    if (!saving) show_message("Subtitles stopped", NULL, 2);
}

static bool source_erased;   // the chosen file is being deleted: nothing of it is saved

// choose() clears the error flag for the new file, so a failed save of the file being left must be said before that.
// A flash error (-2) is an event (the log's report and Serial Monitor); -1 is a file too
// large to have a fingerprint, which is expected.
static void left_unsaved(void) {
    if (fp_error == -2) magic_event("What was learned about the file left could not be saved");
}

static void choose(int fresh, bool quiet) {
    if (fresh >= 0 && (!file_header(fresh) || file_is_log(fresh))) fresh = TEXT_CC;   // not a log
    if (fresh < TEXT_OFF) fresh = TEXT_CC;
    // What Magic Sync learned about the file being left is saved first, as at Stop (a change of
    // subtitles by the remote's Up/Down, the menu, the dashboard, or Off before an update). Not when the file is gone or being deleted.
    if (fresh != source && source >= 0 && !source_erased && file_header(source)) {
        magic_save_fp();
        left_unsaved();
    }
    place_leave();                                     // a change of side while another file (or none) is chosen is remembered
    // The clock keeps running: a change in the middle of a film, e.g. from CC to a Swedish SRT file,
    // shows the new file from the same time. A CC recording in progress also continues.
    source = fresh;
    reset_text();
    file_end_ms = 0; file_first_ms = 0;
    if (source >= 0) {                                 // the file's last time: the automation recognizes the end of the side
        uint32_t first, last;                          // saved with the file (no reading through it)
        if (file_srt_times(source, &first, &last)) { file_end_ms = last; file_first_ms = first; }
    }
    // Magic Sync: the file's start times and the CC fingerprint (if the file has one)
    magic_fp_reset();
    magic_saved = 0;
    t_fp_saved = 0; fp_error = 0;
    fp_seen = file_fp_version; fp_full_said = false;
    magic_counters_reset();
    if (source >= 0) {
        const uint32_t *st = NULL;
        int n = file_index(source, &st);               // where they lie in flash with the file
        magic_srt_set(st, n);
        const uint32_t *ft; const uint16_t *fs;
        int na = file_fp(source, &ft, &fs);
        if (na > 0) { magic_fp_load(ft, fs, na); magic_saved = magic_fp_count(); }   // read where it lies
        n_starts = file_fp_starts(source, starts, FILE_STARTS_MAX);
        start_known = start_changed = false;
        rate_kept_said = false;
        printf("Magic Sync: %d start times, CC fingerprint %d captions, %d side starts", n, magic_fp_count(), n_starts);
        for (int i = 0; i < n_starts; i++) printf("%s%+ld", i ? ", " : " (", (long)starts[i]);
        printf(n_starts ? " ms)\n" : "\n");
        num_nr = 0;
        if (file_fp_number(source, &num_start, &num_nr)) printf("Magic Sync: the side from %+ld ms is side %d\n", (long)num_start, num_nr);
        double file_rate = file_fp_rate(source);    // The file's saved rate (1 if none)
        if (file_rate != rate) rate_switch(file_rate, (double)clock_ms());
        if (file_rate != 1.0) { char tt[32]; rate_text(file_rate, tt, sizeof tt); printf("Magic Sync: the file's rate %.6f (%s)\n", file_rate, tt); }
        // The statistics per side (after the rate, which could otherwise reset them)
        for (int i = 0; i < FILE_STARTS_MAX; i++) sides[i] = FILE_SIDE_NONE;
        file_fp_sides(source, sides, FILE_STARTS_MAX);
        for (int i = 0; i < n_starts; i++)
            printf("Magic Sync: side %d (start %+ld ms): %lu s confirmed\n", i + 1, (long)starts[i], (unsigned long)sides[i].confirmed_s);
    } else {
        magic_srt_set(NULL, 0);                        // no file, no start times
        start_known = start_changed = false;
        n_starts = 0; num_nr = 0;
        if (rate != 1.0) rate_switch(1.0, (double)clock_ms());
    }
    rate_changed = false;
    rate_estimated = !known_rate(rate);
    side_nr = -1; sides_changed = false; confirmed_unsaved = 0; confirmed_rest_us = unproved_us = 0;
    step_waiting = false; step_now = 0;
    magic_set_mode(MAGIC_OFF);
    magic_section();
    // The choice is saved in flash (the file by name, in case the slot changes)
    settings.text_choice = (int8_t)source;
    const file_header_t *h = file_header(source);
    snprintf(settings.text_file, sizeof settings.text_file, "%s", h ? h->name : "");
    if (quiet) return;
    settings_changed = true;
    printf("Text: %s\n", source == TEXT_CC ? "CC from the disc" : source == TEXT_OFF ? "off" : source_name());
    show_message("Subtitles", source != TEXT_CC ? source_name()
                 : cc_missing() ? "No captions found" : "CC from disc", 3);
}

// The same file chosen again (another tab, a stale list) reloads it from flash, so what is learned is saved first
void player_choose(int fresh) {
    if (fresh >= 0 && fresh == source && file_header(source)) { magic_save_fp(); left_unsaved(); }
    choose(fresh, false);
}

// The box always starts with the text off. You choose a file or CC when you want text.
// The saved choice in flash is not changed by this (choose with quiet = true does not save).
static void file_moved_now(int slot);
void player_start_with_choice(void) {
    file_moved = file_moved_now;
    choose(TEXT_OFF, true);
    printf("Text at startup: off (choose a file or CC in the menu or on the web page)\n");
}

// The order when switching: CC, the files, off, and then CC again (the box's logs are skipped)
void player_next_source(void) {
    int start = source == TEXT_OFF ? FILE_SLOTS : source == TEXT_CC ? 0 : source + 1;
    if (source == TEXT_OFF) { player_choose(TEXT_CC); return; }
    for (int i = start; i < FILE_SLOTS; i++)
        if (file_header(i) && !file_is_log(i)) { player_choose(i); return; }
    player_choose(TEXT_OFF);
}

void player_prev_source(void) {
    if (source == TEXT_CC) { player_choose(TEXT_OFF); return; }
    int start = source == TEXT_OFF ? FILE_SLOTS - 1 : source - 1;
    for (int i = start; i >= 0; i--)
        if (file_header(i) && !file_is_log(i)) { player_choose(i); return; }
    player_choose(TEXT_CC);
}

// The clock shows 0 at time t_start (by hand: now; the automation: when the disc picture came).
// side_start: the side starts at t_start (the disc picture came after stop, Reset clock, restart). Then
// the clock starts at the file's saved offset at the start of the side, if there is one.
static bool start_at(uint64_t t_start, bool automatically, bool side_start) {
    if (mode != CLOCK_STOP) player_stop();
    mode = CLOCK_RUNS;
    t0 = (int64_t)t_start;
    adjustment = 0;
    auto_paused = false;
    side_end = false;
    side_ask_to = 0;
    restart_to = 0;
    restart_asked = false;
    side_decided = false;
    shift_sum = 0;
    big_shift_at = 0;
    ref_ok = false;
    unproved_us = 0;
    // At the start of the side: with a single known side start the clock starts there. With several the box does not know which side
    // it is until the fingerprint recognizes it: the clock starts at 0. The restart after OK applies to the side that was playing.
    if (side_start) {
        if (restart_now && start_known) {}
        else if (n_starts == 1) { start_ms = starts[0]; start_known = true; }
        else start_known = false;
    }
    side_nr = -1;                                     // The side being played, if the start is known
    if (side_start && start_known) for (int i = 0; i < n_starts; i++) if (starts[i] == start_ms) { side_nr = i; break; }
    step_waiting = false; step_now = 0;
    restart_now = false;
    bool from_start = side_start && start_known && source >= 0;
    if (side_start) ref_set(0);
    if (from_start) {                                 // the clock can start before 0 (shows 0 until then)
        t0 = (int64_t)t_start - us_of(start_ms);
        ref_shift = start_ms;
    }
    reset_text();
    magic_section();
    if (side_start) { cand_setup(t_start, false); }   // the known side starts and the start of the file are tried
    printf("Clock: started %s (%s)\n", automatically ? "by the disc picture" : "by hand", source < 0 ? "CC" : source_name());
    if (from_start) { note("CLOCK start at the side's saved start %s", start_ms < 0 ? 0u : (uint32_t)start_ms);
                      magic_event("Clock started at the saved side start");
                      if (start_ms < 0) printf("Clock: side start %ld ms (the file starts after the disc)\n", (long)start_ms); }
    if (selected && !log_begin()) return false;  // the error is already shown on the TV
    return true;
}

// The sign only when you start the subtitles (Play/Pause, the web page), not when the disc, Reset clock or
// Set clock starts them
void player_start(void) {
    if (start_at(time_us_64(), false, false)) show_message("Subtitles playing", recording_now ? "Recording CC" : NULL, 2);
}

void player_pause(void) {
    char t[24];
    if (mode == CLOCK_RUNS) {
        pause_ms = clock_ms();
        mode = CLOCK_PAUSE;
        auto_paused = false;                          // paused by you: the automation does not resume
        ref_ok = false;                               // the disc may have moved on meanwhile
        time_short(pause_ms, t, sizeof t);
        printf("Clock: paused at %s\n", t);
        note("CLOCK pause %s (by hand)", pause_ms);
        show_message("Subtitles paused", t, 2);
    } else if (mode == CLOCK_PAUSE) {
        t0 = (int64_t)time_us_64() - us_of(pause_ms);
        mode = CLOCK_RUNS;
        auto_paused = false;
        time_short(pause_ms, t, sizeof t);
        printf("Clock: resumes from %s\n", t);
        note("CLOCK resumes %s (by hand)", pause_ms);
        show_message("Subtitles playing", NULL, 2);   // the same kind of sign as for the pause
        step_at_resume(STEP_MIN_GAP_US);
        magic_section_gap();
    } else {
        printf("Clock: stopped, press Play/Pause to start\n");
    }
}

void player_adjust(int32_t ms) {
    if (mode == CLOCK_STOP) { printf("Clock: stopped, the adjustment is made when it runs\n"); return; }
    if (mode == CLOCK_RUNS) {
        uint64_t now = time_us_64();
        t0 -= us_of(ms);
        if (t0 > (int64_t)now) t0 = (int64_t)now;           // the clock cannot go below 0
    } else {
        int64_t p = (int64_t)pause_ms + ms;
        pause_ms = p < 0 ? 0 : (uint32_t)p;
    }
    adjustment += ms;
    ref_move(ms);
    char t[24];
    time_short(clock_ms(), t, sizeof t);
    printf("Clock: %+ld ms (total %+ld ms), now %s\n", (long)ms, (long)adjustment, t);
    reset_text();
    magic_adjusted();
}

void player_set_time(uint32_t ms, int32_t side_start) {
    uint64_t now = time_us_64();
    if (mode == CLOCK_STOP) {                       // starts: runs if the disc picture is visible, otherwise paused
        uint64_t ta; uint32_t sync_nr_now;
        bool disc = disc_picture_state(&ta, &sync_nr_now);
        start_at(now, false, false);
        if (!disc) {                                  // resumes from the set time when the disc picture appears
            mode = CLOCK_PAUSE; pause_ms = ms; auto_paused = true;
            t_gone = now; sync_nr_gone = sync_nr_now; side_end = false;
        }
    }
    if (mode == CLOCK_RUNS) t0 = (int64_t)now - us_of(ms);
    else pause_ms = ms;
    adjustment = 0;
    side_nr = -1;                                     // Decided at the next confirmation
    // The dashboard's "Go to film time" says nothing about the player's counter, so Magic Sync gets no
    // reference from it (ref_set(0) taught a two-sided film's side 2 as side 1, or a false side start at 0:00)
    if (side_start == PLAYER_SIDE_UNKNOWN || side_decided) ref_ok = false;
    else ref_set(side_start);                        // the clock set from the player's time: the disc's time is known
                                                      // (from a side's counter the offset is that side's start,
                                                      // as when the clock starts with the side)
    reset_text();
    magic_section();
    note("CLOCK set to %s", ms);
    char t[24];
    time_whole(ms, t, sizeof t);
    show_message("Clock set", t, 2);
}

void player_automatic(bool pa) {
    settings.automatic = pa;
    settings_changed = true;
    printf("Automation: %s\n", pa ? "on (the clock follows the disc picture)" : "off (the clock is controlled by hand)");
}

// The clock follows the disc picture. Called from player_tick.
static void automatic(void) {
    uint64_t ta; uint32_t sync_nr_now;
    bool disc = disc_picture_state(&ta, &sync_nr_now);
    if (disc == auto_disc) return;
    // A picture lost during or just after a flash write is the box's own pause, not the player's. Wait: if the
    // picture comes back the clock never paused; if it is still gone after the grace time, the pause is dated back to ta.
    // A picture lost later than that (a real pause soon after a flash write) is handled at once as before.
    if (!disc && flash_caused(ta)) return;
    auto_disc = disc;
    rec_gone_us = disc ? 0 : (ta ? ta : 1);
    if (!settings.automatic) { left.ok = before.ok = false; return; }
    if (!disc) {                                      // the disc picture disappeared: pause
        place_gone(ta);
        t_gone = ta;
        sync_nr_gone = sync_nr_now;
        uint32_t k = clock_at(ta);
        side_end = file_end_ms && k + SIDE_END_MS >= file_end_ms;
        if (mode == CLOCK_RUNS) {
            pause_ms = k;
            mode = CLOCK_PAUSE;
            auto_paused = true;
            note(side_end ? "CLOCK pause %s (disc picture gone, side over)" : "CLOCK pause %s (disc picture gone)", k);
            magic_save_fp();
        }
        return;
    }
    // The disc picture appeared: new start or resume
    const place_t from = before;
    before.ok = false;
    // The end of the side only counts if the picture has been gone for a while: at a side change by hand about 30 s, at a jump a few s
    bool fresh = mode == CLOCK_STOP || sync_nr_now != sync_nr_gone || ta - t_gone > NEW_START_US ||
              (side_end && ta - t_gone > SIDE_CHANGE_MIN_US);
    bool restart = restart_to && t_gone + RESTART_WAIT_US >= restart_to && t_gone < restart_to &&
                   mode == CLOCK_PAUSE && auto_paused;
    if (restart) {                                    // you answered OK to "Restart from the beginning?"
        disc_log_note("CLOCK restart from the side's start (OK)");
        restart_now = true;
        start_at(ta, true, true);
        return;
    }
    if (fresh && (mode == CLOCK_STOP || auto_paused)) {
        // A disc picture that is there as soon as Line21 starts (power on or a firmware
        // update during a film) is the middle of a side, not its start. The clock starts and Magic Sync finds the place,
        // but the confirmation learns no side start and offers no restart (ref_mid).
        bool at_boot = ta < BOOT_PICTURE_US;
        // Only the time says that it is new, and Magic Sync had not found the place: it can be a pause just as well
        bool sure = mode == CLOCK_STOP || sync_nr_now != sync_nr_gone || from.ok;
        start_at(ta, true, true);
        ref_from = from; ref_sure = sure;
        if (at_boot) {                                // an event: it is in the report of a log started later
            ref_mid = true;
            magic_event("Disc picture %lu.%lu s after Line21 started: the middle of a side, no side start",
                        (unsigned long)(ta / 1000000u), (unsigned long)(ta / 100000u % 10u));
        }
        return;
    }
    if (mode == CLOCK_PAUSE && auto_paused) {
        t0 = (int64_t)ta - us_of(pause_ms);
        mode = CLOCK_RUNS;
        auto_paused = false;
        note("CLOCK resumes %s (disc picture back)", pause_ms);
        step_at_resume(ta - t_gone);
        // After a long gap it may be a new side. No question: Magic Sync tries where the clock stood,
        // the known side starts and the start of the file. The lock is kept and checked as after a short gap
        // (seconds when the clock is right, as after most pauses), with the candidates tried at the same time.
        if (!ref_ok) unproved_us = 0;                  // the side not decided yet: side_decide tells whether the film ran on
        bool long_gap = ta - t_gone > LONG_GAP_US;
        magic_section_gap();
        if (long_gap) { ref_picture(clock_at_signed(ta), from); cand_setup(ta, true); }
        else ref_gap();
    }
}

// ---- Reset clock, Magic Sync by hand, the clock in the corner ----
void player_reset(void) {
    uint64_t ta; uint32_t sync_nr_now;
    bool disc = disc_picture_state(&ta, &sync_nr_now);
    place_leave();
    int32_t at_reset = clock_at_signed(time_us_64());
    if (mode != CLOCK_RUNS) ref_ok = false;
    if (mode != CLOCK_STOP) {
        if (recording_now) log_save();
        magic_save_fp();
        mode = CLOCK_STOP;
        reset_text();
    }
    side_ask_to = 0;
    side_nr = -1;
    printf("Clock: reset%s\n", disc ? ", runs from 0" : ", starts with the disc picture");
    if (disc && settings.automatic) {                 // in the middle of the film: a side start only if the picture came with one
        uint64_t now = time_us_64();                  // the picture that is not decided yet is kept, in the new clock's time
        bool open = ref_ok && !ref_unsure && !ref_mid, sure = ref_sure;
        int32_t at = ref_shift - at_reset;
        place_t from = ref_from;
        start_at(now, false, false);
        if (open) { ref_set(at); ref_from = from; ref_sure = sure; }
    } else magic_section();
}

bool player_side_ask(void) { return side_ask_to && time_us_64() < side_ask_to; }
bool player_side_ask_shown(void) { return player_side_ask() && message_shown() == side_ask_msg; }

void player_side_change(void) {
    if (!player_side_ask()) return;
    side_ask_to = 0;
    restart_to = time_us_64() + RESTART_WAIT_US;    // restart: the next disc picture after an interruption starts over
    disc_log_note("CLOCK restart chosen (OK), waiting for Stop and Play");
    magic_event("Restart chosen (OK): waiting for Stop and Play");
    show_message("Stop disc, then press Play", "Subtitles start from the top", 8);
}

void player_side_decline(void) {
    if (!player_side_ask()) return;
    side_ask_to = 0;
    hide_message();
    disc_log_note("CLOCK restart declined (Back)");
    magic_event("Restart declined (Back)");
}

void player_clock_as_player(void) { if (!side_decided) ref_set(0); }

bool player_side_start(int32_t *ms) {
    if (start_known) { *ms = start_ms; return true; }
    if (n_starts == 1) { *ms = starts[0]; return true; }
    return false;
}
int player_side_starts(void) { return n_starts; }

void player_magic_sync(void) {
    if (source < 0 || magic_srt_count() < 3) {
        show_message("Choose subtitle file first", NULL, 3);
        return;
    }
    if (settings.magic_choice == 2) {
        show_message("Magic Sync is off", "Turn on in menu", 4);
        return;
    }
    if (mode == CLOCK_STOP) {
        show_message("Start subtitles first", settings.button[BUTTON_PAUSE] ? "Press Play/Pause" : "Start on web page", 3);
        return;
    }
    magic_event("Started by hand");
    magic_set_mode(MAGIC_SEARCHING);
    magic_section();
    magic_begin_search();
}

const char *player_magic_mode(void) {
    if (magic_manual && magic != MAGIC_OFF) return "paused";
    if (magic == MAGIC_LOCKED && !magic_confirmed && magic_after_gap) return "after gap";
    if (magic == MAGIC_LOCKED && !magic_confirmed) return "confirming";
    static const char *name[] = { "off", "checking", "searching", "in sync", "re-checking" };
    return name[magic];
}

const char *player_magic_choice_name(int v) { return v == 2 ? "Off" : "Auto"; }

void player_magic_choice(int v) {
    if (v != 2) v = 0;                                  // only Auto and Off
    if (settings.magic_choice == v) return;
    settings.magic_choice = (uint8_t)v;
    settings_changed = true;
    magic_event("Setting: Magic Sync %s", player_magic_choice_name(v));
    if (v == 2) magic_set_mode(MAGIC_OFF);
    else if (v == 0 && magic == MAGIC_OFF && mode == CLOCK_RUNS) magic_section();   // Auto: quiet check from now
}

void player_magic_get(player_magic_info_t *m) {
    memset(m, 0, sizeof *m);
    m->needed = MAGIC_CHECK_N;
    m->n = magic_live_count();
    m->score = magic_latest_score;
    m->score_valid = magic_score_valid && magic != MAGIC_OFF;
    m->seconds = (uint32_t)((time_us_64() - magic_t_mode) / 1000000u);
    m->rate = rate;
    rate_text(rate, m->rate_text, sizeof m->rate_text);
    static const char *how[] = { "search", "fingerprint", "check", "quiet check" };
    m->lock_how = how[lock_how < 4 ? lock_how : 0];     // How the lock came about
}

uint32_t player_magic_event_nr(void) { return magic_event_n; }

int player_magic_event(int i, uint32_t *secs, char *text, size_t max) {
    uint32_t n = magic_event_n;
    int count = n < MAGIC_EVENTS ? (int)n : MAGIC_EVENTS;
    if (i < 0 || i >= count) return count;
    const magic_event_t *h = &magic_events[(n - (uint32_t)count + (uint32_t)i) % MAGIC_EVENTS];
    *secs = h->secs;
    snprintf(text, max, "%s", h->text);
    return count;
}

int player_corner_text(char *dst, size_t max) { return player_clock_text(dst, max); }

int player_fp_count(void) { fp_fresh(); return magic_fp_count(); }

bool player_corner_temporary(void) { return corner_to && time_us_64() < corner_to; }
void player_corner_hide(void) { corner_to = 0; }
void player_corner_show(uint32_t ms) {
    uint64_t t = time_us_64() + (uint64_t)ms * 1000u;
    if (t > corner_to) corner_to = t;
}

// A file's post has moved (Rename, the start times added, replaced or deleted): Magic Sync reads the chosen file's
// start times where they lie now, before anything else can be written over the old place
static void file_moved_now(int slot) {
    if (slot != source || source < 0) return;
    const uint32_t *st = NULL;
    int n = file_index(source, &st);
    magic_srt_set(st, n);
}

void player_file_changed(int slot, bool erased) {
    if (slot != source) return;
    if (erased) { source_erased = true; player_choose(TEXT_CC); source_erased = false; }
    else { player_stop(); choose(source, true); }
}

// You paused the subtitles (Play/Pause on the remote or the web page), not the automation at a pause in the film
bool player_paused_by_you(void) { return mode == CLOCK_PAUSE && !auto_paused; }

// The subtitles are hidden while the disc picture is gone (pause, stop, the player's own picture).
// Only once a disc picture has been seen since the sync came, so that a disc whose picture the box does not recognize
// still gets its subtitles. A picture lost to the box's own flash pause does not count (see flash_caused).
// Whether the flash caused it is decided once, when the picture disappears (flash_caused only means something then);
// such a loss is ignored until the grace after the flash write has passed.
bool player_subtitles_hidden(void) {
    static bool seen = false, by_flash = false;
    static uint32_t seen_nr = 0;
    static uint64_t t_gone_seen = 0;
    uint64_t t; uint32_t nr;
    bool disc = disc_picture_state(&t, &nr);
    if (nr != seen_nr) { seen_nr = nr; seen = false; }
    if (disc) { seen = true; return false; }
    if (t != t_gone_seen) { t_gone_seen = t; by_flash = flash_caused(t); }
    if (by_flash && !flash_caused(t)) by_flash = false;   // the grace has passed: the picture is really gone
    return seen && !by_flash;
}

bool player_tick(void) {
    automatic();
    magic_tick();
    // A CC recording is one side. When the side is over (no disc picture for 30 s, about the
    // time it takes to turn a disc) it is saved by itself and not continued on the next side.
    if (recording_now && rec_gone_us && time_us_64() - rec_gone_us > REC_SIDE_END_US) {
        printf("CC recording: no disc picture for %u s, the side is over\n", (unsigned)(REC_SIDE_END_US / 1000000u));
        rec_side_over = true;                          // log_save tells it on TV when the file is saved
        player_recording(false);
        rec_side_over = false;
    }
    if (source < 0 || mode == CLOCK_STOP) return false;      // CC or off: no file to follow
    uint64_t now = time_us_64();
    {   // Confirmed playback on the side (Auto, the lock confirmed, not after an unchecked interruption)
        uint64_t dt = now - t_confirmed;
        t_confirmed = now;
        if (dt > 1000000u) dt = 1000000u;
        bool automatic_sync = !magic_manual && settings.magic_choice == 0;
        bool proved = magic == MAGIC_LOCKED && magic_confirmed;
        uint32_t earlier = proved ? unproved_us : 0;
        if (proved || !automatic_sync) unproved_us = 0;
        else if (mode == CLOCK_RUNS && unproved_us < UNPROVED_MAX_US) unproved_us += (uint32_t)dt;
        if (side_nr >= 0 && side_nr < n_starts && mode == CLOCK_RUNS && proved && automatic_sync &&
            // past the kept end of a done side the film is on a side that is not known: nothing is added to the done one
            !(sides[side_nr].end_ms >= 0 && (int64_t)clock_ms() > sides[side_nr].end_ms)) {
            confirmed_rest_us += (uint32_t)dt + earlier;
            uint32_t whole_s = confirmed_rest_us / 1000000u;
            confirmed_rest_us %= 1000000u; sides[side_nr].confirmed_s += whole_s; confirmed_unsaved += whole_s;
            int32_t k = (int32_t)clock_ms();
            if (k > sides[side_nr].max_ms) {
                // The side has been followed to its end (where the package needs it): saved at the next stop,
                // which otherwise only saves after 120 confirmed seconds or new captions (an extra save once per side)
                int64_t end = file_end_ms;
                for (int i = 0; i < n_starts; i++) if (starts[i] > starts[side_nr] && starts[i] < end) end = starts[i];
                if (sides[side_nr].end_ms >= 0 && sides[side_nr].end_ms < end) end = sides[side_nr].end_ms;
                if ((int64_t)sides[side_nr].max_ms < end - FILM_END_MARGIN_MS && (int64_t)k >= end - FILM_END_MARGIN_MS)
                    sides_changed = true;
                sides[side_nr].max_ms = k;
            }
        }
    }
    if (now - t_tick < 20000) return false;                // every 20 ms is enough
    t_tick = now;
    const file_header_t *h = file_header(source);
    if (!h) { player_choose(-1); return true; }
    // Paused (disc picture gone or paused by hand): the subtitle is turned off. Menus and signs are still shown.
    if (mode == CLOCK_PAUSE) {
        if (shown_count == 0 && shown_id == 0) return false;
        shown_id = 0; shown_count = 0;
        printf("SRT: (off, paused)\n");
        return true;
    }
    char row[2][128];
    int count;
    uint32_t t = clock_ms();
    uint32_t id = srt_caption_at(file_data(source), h->length, (srt_encoding_t)h->encoding, t, &markers, row, &count);
    if (id == shown_id) return false;
    shown_id = id;
    shown_count = count;
    memcpy(shown, row, sizeof shown);
    char tt[24];
    time_short(t, tt, sizeof tt);
    if (count == 0) printf("SRT %s: (empty)\n", tt);
    for (int i = 0; i < count; i++) printf("SRT %s: %s\n", tt, shown[i]);
    return true;
}

int player_text(char row[2][128]) {
    if (source == TEXT_OFF) return TEXT_OFF;
    if (source < 0) return -1;
    if (mode == CLOCK_STOP) return 0;
    memcpy(row, shown, sizeof shown);
    return shown_count;
}

void player_get_info(player_info_t *info) {
    memset(info, 0, sizeof *info);
    info->source = source;
    info->mode = mode;
    info->clock_ms = clock_ms();
    info->adjust_ms = adjustment;
    info->recording = selected;
    info->recording_now = recording_now;
    info->recorded = log_count;
    info->recorded_damaged = log_damaged;
    info->recorded_bytes = log_len;
    uint64_t ta; uint32_t sync_nr_now;
    info->disc_picture = disc_picture_state(&ta, &sync_nr_now);
    info->automatic = settings.automatic;
    if (source >= 0 && mode != CLOCK_STOP) {
        memcpy(info->text, shown, sizeof info->text);
        info->text_count = shown_count;
    } else {
        memcpy(info->text, cc_now, sizeof info->text);
        info->text_count = source == TEXT_CC ? cc_now_count : 0;
    }
}

// ---- the fingerprint on the web page ----
int player_clear_fp(int slot) {
    // Whether the disc plays is read before the erase, whose flash pause can make Line21 lose the picture itself
    uint64_t ta; uint32_t sync_nr_now;
    bool not_playing = !disc_picture_state(&ta, &sync_nr_now) && mode == CLOCK_PAUSE && settings.automatic && !recording_now;
    int r = file_fp_erase(slot);
    if (r != 0) return r;
    if (slot == source) {                             // the chosen file: the fingerprint in memory and the side starts too
        magic_fp_reset();
        fp_seen = file_fp_version; fp_full_said = false;
        magic_pending_reset();
        magic_counters_reset();
        magic_saved = 0; t_fp_saved = 0; fp_error = 0;
        n_starts = 0; num_nr = 0;
        start_known = start_changed = false;
        for (int i = 0; i < FILE_STARTS_MAX; i++) sides[i] = FILE_SIDE_NONE;
        side_nr = -1; sides_changed = false; confirmed_unsaved = 0; unproved_us = 0;
        if (rate != 1.0) rate_switch(1.0, (double)clock_ms());   // The rate is cleared too
        rate_changed = false;
        // A confirmed lock stays: new captions build a new fingerprint from now on
    }
    printf("CC fingerprint cleared for slot %d\n", slot);
    magic_event("Fingerprint cleared");
    // Reset while the disc is not playing also sets the clock to 0:00:00, as Reset
    // to 0:00:00 does. Otherwise the clock would go on from where it stood when Play is pressed at the start of a side,
    // and that side start would never be learned. While the disc plays the clock is kept: Magic Sync finds the place again.
    // Only when the automation paused the clock (it starts it again with the picture): not with Automation off, not for
    // a clock that runs without a recognized picture, not during a CC recording (it would be split).
    if (slot == source && not_playing) player_reset();
    return 0;
}

// Magic Sync decides a side start by itself, so the user must be able to undo one guess:
// the side's start and statistics are forgotten, the captions learned stay (they belong to the film, not to the side).
// The side is learned again when it is played from its start. Not the side in use now: the clock is placed from it.
static int side_remove(int32_t *st, file_side_t *sd, int n, int32_t start) {
    for (int k = 0; k < n; k++) {
        if (st[k] != start) continue;
        memmove(st + k, st + k + 1, (size_t)(n - k - 1) * sizeof st[0]);
        memmove(sd + k, sd + k + 1, (size_t)(n - k - 1) * sizeof sd[0]);
        sd[n - 1] = FILE_SIDE_NONE;
        return k;
    }
    return -1;
}

// A done side stays done when a side next to it is forgotten. It ends where the next side starts, so that end
// is kept with the side before the next one is removed (n sides in sd, at the starts in st; forgotten: the start to remove).
static void sides_keep_ends(int slot, const int32_t *st, file_side_t *sd, int n, int32_t forgotten) {
    player_sides_t a;                                // about 0.4 kB on core 1's stack
    if (sides_fill(slot, &a, false, NULL) != n) return;
    for (int i = 0; i < a.n; i++) {
        const player_side_t *x = &a.s[i];
        if (x->index < 0 || x->index >= n || st[x->index] == forgotten || x->end_of_file || !side_done_at(&a, i)) continue;
        sd[x->index].end_ms = (int32_t)x->end;
    }
}

// Another file's block saved again with changed side starts or side number. The times and checksums are read
// straight from the old post, which is kept until the new one is whole (no copy in the shared buffer).
static int fp_rewrite(int slot, const int32_t *st, const file_side_t *sd, int n, int32_t n_start, int n_nr) {
    file_fp_arrays_t a = { NULL, NULL };
    int count = file_fp(slot, &a.t, &a.chksum);
    if (count < 0) count = 0;
    int r = file_fp_save(slot, file_fp_arrays, &a, count, n, st, file_fp_rate(slot), sd, n_start, n_nr);
    return r == 0 ? 0 : -2;
}

// A file's saved sides (another file than the chosen one): starts, statistics and side number
static int fp_sides_read(int slot, int32_t *st, file_side_t *sd, int32_t *n_start, int *n_nr) {
    int n = file_fp_starts(slot, st, FILE_STARTS_MAX);
    for (int i = 0; i < FILE_STARTS_MAX; i++) sd[i] = FILE_SIDE_NONE;
    file_fp_sides(slot, sd, FILE_STARTS_MAX);
    *n_nr = 0;
    if (!file_fp_number(slot, n_start, n_nr)) *n_nr = 0;
    return n;
}

int player_forget_side(int slot, int32_t start) {
    if (!file_header(slot) || file_is_log(slot)) return -1;
    char t[24];
    time_short(start < 0 ? 0u : (uint32_t)start, t, sizeof t);
    if (slot == source) {
        int k = -1;
        for (int i = 0; i < n_starts; i++) if (starts[i] == start) { k = i; break; }
        if (k < 0) return -4;
        if (mode != CLOCK_STOP && (side_nr == k || (start_known && start_ms == start))) return -5;
        // If the save fails, memory goes back as it was, so the answer "not
        // forgotten" is true (before, the side stayed forgotten in memory and was saved later anyway)
        int32_t old_starts[FILE_STARTS_MAX]; file_side_t old_sides[FILE_STARTS_MAX];
        memcpy(old_starts, starts, sizeof starts); memcpy(old_sides, sides, sizeof sides);
        int old_n = n_starts, old_nr = num_nr, old_side_nr = side_nr;
        bool old_known = start_known;
        sides_keep_ends(slot, starts, sides, n_starts, start);
        side_remove(starts, sides, n_starts, start);
        n_starts--;
        if (num_nr && num_start == start) num_nr = 0;   // the number went with that side
        if (side_nr == k) side_nr = -1; else if (side_nr > k) side_nr--;
        if (start_known && start_ms == start) start_known = false;
        start_changed = sides_changed = true;
        magic_save_fp();
        if (fp_error) {
            memcpy(starts, old_starts, sizeof starts); memcpy(sides, old_sides, sizeof sides);
            n_starts = old_n; num_nr = old_nr; side_nr = old_side_nr; start_known = old_known;
            // the block in flash may be erased or half written: the next save (Stop, a change of subtitles) writes it again
            start_changed = sides_changed = true;
            printf("Magic Sync: side from %s could not be forgotten in slot %d (not saved)\n", t, slot);
            return -2;
        }
    } else {
        int32_t st[FILE_STARTS_MAX]; file_side_t sd[FILE_STARTS_MAX]; int32_t ns; int nn;
        int n = fp_sides_read(slot, st, sd, &ns, &nn);
        sides_keep_ends(slot, st, sd, n, start);
        if (side_remove(st, sd, n, start) < 0) return -4;
        // the side number goes with the side it was given to (file_fp_save drops it if that side is forgotten)
        int r = fp_rewrite(slot, st, sd, n - 1, ns, nn);
        if (r != 0) { printf("Magic Sync: side from %s could not be forgotten in slot %d\n", t, slot); return -2; }
    }
    printf("Magic Sync: side from %s forgotten in slot %d (the captions stay)\n", t, slot);
    if (slot == source) magic_event("Side forgotten: %s", t);
    return 0;
}

// "Edit side": the user gives one side its number; the other sides are numbered in the
// film's order from it. Only numbers that keep every known side within 1..FILE_STARTS_MAX. Changes no start or sync.
// Returns 0, -1 no file, -4 no such side, -7 the number does not fit the other sides, -6 busy, -2 not saved.
int player_set_side_number(int slot, int32_t start, int nr) {
    if (!file_header(slot) || file_is_log(slot)) return -1;
    if (nr < 1 || nr > FILE_STARTS_MAX) return -7;
    int32_t st[FILE_STARTS_MAX]; file_side_t sd[FILE_STARTS_MAX]; int32_t ns; int nn;
    int n = slot == source ? n_starts : fp_sides_read(slot, st, sd, &ns, &nn);
    const int32_t *s = slot == source ? starts : st;
    int k = -1, before = 0;
    for (int i = 0; i < n; i++) { if (s[i] == start) k = i; else if (s[i] < start) before++; }
    if (k < 0) return -4;
    if (nr - before < 1 || nr + (n - 1 - before) > FILE_STARTS_MAX) return -7;
    char t[24];
    time_short(start < 0 ? 0u : (uint32_t)start, t, sizeof t);
    if (slot == source) {
        int32_t old_start = num_start; int old_nr = num_nr;
        num_start = start; num_nr = nr;
        start_changed = true;                        // magic_save_fp saves the block with the number
        // While the film plays the number is saved at the next pause or stop, as everything Magic Sync learns: a flash
        // write now would pause core 0 (sync and CC). The dashboard shows it at once from memory.
        if (mode != CLOCK_RUNS) {
            magic_save_fp();
            if (fp_error) { num_start = old_start; num_nr = old_nr; return -2; }
        }
        magic_event("Side from %s numbered: side %d", t, nr);
    } else {
        int r = fp_rewrite(slot, st, sd, n, start, nr);
        if (r != 0) return r;
    }
    printf("Magic Sync: side from %s is side %d in slot %d\n", t, nr, slot);
    return 0;
}

void player_fp_get(player_fp_info_t *a) {
    memset(a, 0, sizeof *a);
    a->file = source >= 0;
    if (!a->file) return;
    a->possible = file_fp_possible(source);
    fp_fresh();
    a->in_memory = magic_fp_count();
    a->saved = magic_saved;
    a->max = MAGIC_FP_MAX;
    a->waiting = (magic == MAGIC_LOCKED && magic_confirmed) || magic == MAGIC_OFF ? 0 : magic_pending_count() + magic_live_count();
    a->confirmed = magic == MAGIC_LOCKED && magic_confirmed;
    a->seconds_since_saved = t_fp_saved ? (int32_t)((time_us_64() - t_fp_saved) / 1000000u) : -1;
    a->save_error = fp_error;
    a->n_starts = n_starts;
    for (int i = 0; i < n_starts && i < FILE_STARTS_MAX; i++) a->starts[i] = starts[i];
    magic_counters_get(&a->r);
    a->step_ok = settings.pause_step_ok == 1;             // The player's step after a pause
    a->step_ms = settings.pause_step_ms;
    a->step_measurements = step_n;
}

// ---- the sides' status and export ----
// The file's side starts, statistics, rate and last time: from memory for the chosen file (with what is not yet saved),
// otherwise from flash
// flash: what is saved (also for the chosen file); first: the file's first time, or NULL
static int sides_for(int slot, int32_t *st, file_side_t *sd, double *tk, uint32_t *end, bool flash, uint32_t *first,
                     int32_t *n_start, int *n_nr) {
    *n_nr = 0;
    if (slot == source && slot >= 0 && !flash) {
        memcpy(st, starts, sizeof starts); memcpy(sd, sides, sizeof sides);
        *n_start = num_start; *n_nr = num_nr;
        *tk = rate; *end = file_end_ms;
        if (first) *first = file_first_ms;
        return n_starts;
    }
    const file_header_t *h = file_header(slot);
    if (!h) return -1;
    int n = fp_sides_read(slot, st, sd, n_start, n_nr);
    *tk = file_fp_rate(slot);
    if (slot == source) {                         // the chosen file's times are known: no reading through the file
        *end = file_end_ms;                         // (the page asks every 5 s while a film plays)
        if (first) *first = file_first_ms;
        return n;
    }
    uint32_t f0 = 0, f1 = 0;                       // saved with the file
    bool ok = file_srt_times(slot, &f0, &f1);
    *end = ok ? f1 : 0;
    if (first) *first = ok ? f0 : 0;
    return n;
}

static int sides_fill(int slot, player_sides_t *dst, bool flash, uint32_t *first) {
    memset(dst, 0, sizeof *dst);
    int32_t st[FILE_STARTS_MAX]; file_side_t sd[FILE_STARTS_MAX];
    int32_t ns = 0; int nn = 0;
    int n = sides_for(slot, st, sd, &dst->rate, &dst->file_end, flash, &dst->file_first, &ns, &nn);
    if (n < 0) return -1;
    if (first) *first = dst->file_first;
    rate_text(dst->rate, dst->rate_text, sizeof dst->rate_text);
    dst->selected = slot == source;
    dst->playing_unknown = dst->selected && mode != CLOCK_STOP && side_nr < 0;
    // The sides in the film's order (sorted by start)
    int ord[FILE_STARTS_MAX];
    for (int i = 0; i < n; i++) ord[i] = i;
    for (int i = 1; i < n; i++) for (int j = i; j > 0 && st[ord[j]] < st[ord[j - 1]]; j--) { int t = ord[j]; ord[j] = ord[j - 1]; ord[j - 1] = t; }
    // The numbers. The user's number, counted from its side; otherwise 1, 2, ... when the first known side starts
    // within 5 min of the file's start (as the web page did before); otherwise none (0: "Side from h:mm:ss")
    int base = 0;
    bool by_user = false;                            // base can be 0 or less: a side learned before the user's side 1
    for (int i = 0; nn && i < n; i++) if (st[ord[i]] == ns) { base = nn - i; by_user = true; }
    dst->numbered = by_user;
    if (!by_user && n > 0 && st[ord[0]] < 300000) base = 1;
    for (int i = 0; i < n; i++) {
        player_side_t *x = &dst->s[i];
        int k = ord[i];
        x->index = k;
        x->label = (by_user || base) && base + i >= 1 && base + i <= FILE_STARTS_MAX ? (int8_t)(base + i) : 0;
        x->start = st[k];
        x->end_of_file = i == n - 1;                  // the last known start: the side ends where the file ends
        x->end = x->end_of_file ? (int64_t)dst->file_end + 1 : (int64_t)st[ord[i + 1]];
        if (sd[k].end_ms >= 0 && sd[k].end_ms > st[k] && (int64_t)sd[k].end_ms < x->end) {   // a done side whose next side was forgotten (a start can be below 0)
            x->end = sd[k].end_ms;
            x->end_of_file = false;
            x->end_kept = true;
        }
        x->confirmed_s = sd[k].confirmed_s;
        x->max_ms = sd[k].max_ms;
        double length_s = ((double)x->end - (double)x->start) / dst->rate / 1000.0;
        double required = length_s * SIDE_REQ_PART;
        x->required_s = required > 0 && required < SIDE_REQ_S ? (uint32_t)required : SIDE_REQ_S;
        x->green = x->confirmed_s >= x->required_s;
        x->playing = dst->selected && mode != CLOCK_STOP && side_nr == k;
    }
    dst->n = n;
    return n;
}

// The file's name without .srt, with the suffix (e.g. "_side2_synced.srt")
static void export_name(int slot, const char *added_n, char *name, size_t max) {
    const file_header_t *h = file_header(slot);
    char base[64];
    snprintf(base, sizeof base, "%s", h ? h->name : "subtitles");
    size_t l = strlen(base);
    if (l > 4 && (strcmp(base + l - 4, ".srt") == 0 || strcmp(base + l - 4, ".SRT") == 0)) base[l - 4] = 0;
    snprintf(name, max, "%.48s%s", base, added_n);
}

int player_sides(int slot, player_sides_t *dst) { return sides_fill(slot, dst, false, NULL); }

// The Magic Sync package is for the whole film, so it can only be downloaded when the film
// is done: the box cannot know how many sides a film has, so "done" is that the saved sides cover the whole file. The
// first side starts before the file's first caption (or within a minute after it), every side is green, and every side has been followed to
// where the next one starts (the last one to the file's last caption). A side missing in the middle leaves a gap.
// From what is saved in flash, because that is what the package holds (the chosen file's memory can be ahead of it).
// A side is done: green and followed to its end (the next side's start, the last one the file's last caption)
static bool side_done_at(const player_sides_t *sd, int i) {
    const player_side_t *x = &sd->s[i];
    int64_t end = x->end_of_file ? (int64_t)sd->file_end : x->end;
    return sd->file_end != 0 && x->green && (int64_t)x->max_ms >= end - FILM_END_MARGIN_MS;
}

bool player_sides_done(const player_sides_t *sd) {
    int n = sd->n;
    if (n <= 0 || sd->file_end == 0) return false;
    if ((int64_t)sd->s[0].start > (int64_t)sd->file_first + FILM_END_MARGIN_MS) return false;   // a credit line may come before the disc
    for (int i = 0; i < n; i++) {
        if (!side_done_at(sd, i)) return false;
        // a side that was forgotten leaves a gap after the done side before it
        int64_t next = i + 1 < n ? (int64_t)sd->s[i + 1].start : (int64_t)sd->file_end;
        if (sd->s[i].end_kept && sd->s[i].end < next - FILM_END_MARGIN_MS) return false;
    }
    return true;
}
bool player_film_done(int slot) {
    if (file_is_log(slot)) return false;
    player_sides_t sd;                              // about 0.4 kB on core 1's stack (as in menu.c)
    if (sides_fill(slot, &sd, true, NULL) < 0) return false;
    return player_sides_done(&sd);
}

static player_sides_t sd_export;                    // for the export and the web page (large: not on the stack)
const player_sides_t *player_sides_read(int slot) { return player_sides(slot, &sd_export) < 0 ? NULL : &sd_export; }

// How many captions the fingerprint holds for side i. A side that is being learned: as far as it has been followed, so
// that the number grows with the place (the captions stay when a side is forgotten, and a side whose next side is not known
// reaches to the end of the film). The chosen file: what is saved and what is new, otherwise what is saved.
int player_side_captions(int slot, const player_sides_t *sd, int i) {
    const player_side_t *x = &sd->s[i];
    int64_t start = x->start, end = x->end_of_file ? INT64_MAX : x->end;
    if (!side_done_at(sd, i) && (int64_t)x->max_ms + 1 < end) end = (int64_t)x->max_ms + 1;   // max_ms -1: not followed yet
    if (slot == source) { fp_fresh(); return magic_fp_between(start, end); }
    const uint32_t *t; const uint16_t *s;
    int na = file_fp(slot, &t, &s), n = 0;
    for (int k = 0; k < na; k++)
        if ((int64_t)t[k] >= start && (int64_t)t[k] < end) n++;
    return n;
}

long player_export_part(player_export_t *e, uint8_t *dst, size_t max) {
    const file_header_t *h = file_header(e->slot);
    if (!h) return PLAYER_EXPORT_CHANGED;
    if (file_version != e->file_ver) {                 // some file has changed: is it this one?
        if (h->length != e->file_length || h->captions != e->file_captions) return PLAYER_EXPORT_CHANGED;
        e->file_ver = file_version;
    }
    long n = srt_export_part(file_data(e->slot), h->length, (srt_encoding_t)h->encoding, e->start, e->end, e->rate,
                               &e->pos, &e->count, dst, max);
    return n < 0 ? PLAYER_EXPORT_TOO_BIG : n;
}

long player_export_begin(player_export_t *e, int slot, int nr, char *name, size_t name_max, uint32_t *count) {
    memset(e, 0, sizeof *e);
    *count = 0;
    player_sides_t *sd = &sd_export;
    if (player_sides(slot, sd) < 0) return PLAYER_EXPORT_NO_FILE;
    if (nr < 1 || nr > sd->n) return PLAYER_EXPORT_NO_SIDE;
    const player_side_t *x = &sd->s[nr - 1];
    if (!x->green) return PLAYER_EXPORT_NOT_GREEN;
    const file_header_t *h = file_header(slot);
    e->slot = (int8_t)slot; e->nr = (int8_t)nr;
    e->start = x->start; e->end = x->end; e->rate = sd->rate;
    snprintf(e->rate_text, sizeof e->rate_text, "%.31s", sd->rate_text);   // rate_text is 32 bytes
    e->file_ver = file_version; e->file_length = h->length; e->file_captions = h->captions;
    // The length and the number: a pass without writing (the same code that sends)
    uint32_t pos = 0;
    long length = srt_export_part(file_data(slot), h->length, (srt_encoding_t)h->encoding, e->start, e->end, e->rate,
                                  &pos, count, NULL, 0);
    char tl[40];
    snprintf(tl, sizeof tl, "_side%d_synced.srt", x->label ? x->label : nr);   // the side's number
    export_name(slot, tl, name, name_max);
    printf("Export: %s, side %d (start %+ld ms, end %lld ms, rate %.6f), %lu captions, %ld bytes\n", name, x->label ? x->label : nr, (long)x->start,
               (long long)x->end, sd->rate, (unsigned long)*count, length);
    return length;
}

