// Magic Sync: the box finds the right place in the SRT file by comparing when
// the CC captions start with when the SRT captions start. No Pico code here, so it can be tested on a computer.
//
// Times in milliseconds. Live captions are stored in the clock's time; the offset d means
// SRT time = clock time + d. When the clock runs right against the file, d = 0.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// The start times lie in flash with the file, so they cost no RAM. Even a 256 kB file has
// fewer (about 70 bytes per caption).
#define MAGIC_SRT_MAX     5000   // start times in an SRT file
#define MAGIC_SRT_WIN     64     // how far out of time order a caption may be and still be put in place
#define MAGIC_LIVE_MAX    200    // CC captions in the current section
// The fingerprint saved in flash is read where it lies, and only the captions new in this
// showing are kept in RAM until they are merged into a new post at the next pause or stop
#define MAGIC_FP_MAX 5000   // the CC fingerprint: captions per file (saved and new together; enough for 4 h films)
#define MAGIC_FP_NEW 1200   // new captions in RAM between two saves (one side of 60 min has at most about 1180)

// Lock rule: best score at least A and at least B above the best offset
// that lies more than 3 s away
#define MAGIC_A 8.0f
#define MAGIC_B 4.0f

// ---- The SRT file ----
// The start times (sorted; captions closer than 0.3 s count as one) are made once, when the file is saved, by reading it
// through with magic_times_begin and magic_times_next. The list is kept where it lies (in flash with the file), so it must
// stay there until the next magic_srt_set.
typedef struct {
    const uint8_t *p, *end;
    uint32_t win[MAGIC_SRT_WIN]; int wn;     // read but not given yet, in order
    uint32_t popped, kept; bool any_popped, done;
    int out, late;                           // given; left out because they came too late (out of order)
} magic_times_t;
void magic_times_begin(magic_times_t *g, const uint8_t *data, size_t length);
bool magic_times_next(magic_times_t *g, uint32_t *t);    // false: no more (or MAGIC_SRT_MAX given)
void magic_srt_set(const uint32_t *t, int n);
// For the tests on a computer: makes the list into dst (at most max) and sets it. Returns the number.
int magic_load_srt_into(const uint8_t *data, size_t length, uint32_t *dst, int max);
int magic_srt_count(void);
int magic_srt_between(uint32_t a, uint32_t b, uint32_t *first);   // captions starting in [a, b)

// ---- Live CC in the current section ----
// A section starts when the clock starts, is set or the disc picture comes back.
void magic_live_reset(uint32_t t_start);
// A new CC caption at clock time t. Captions with ♪ or starting with [ are not counted (music and sound),
// nor a caption within 0.3 s of the previous one. Returns true if the caption was counted.
// Damaged = the decoding lost something in the caption; counts for the time but never in the fingerprint
bool magic_live_add2(uint32_t t, const char row[2][128], int count, bool damaged);
int magic_live_count(void);
// The clock was moved or got a new rate: the time t becomes k_new + (t - k_old) * q
void magic_live_if(double k_old, double k_new, double q);
uint32_t magic_live_begin(void);    // start of the section (the clock's time)
// The latest (at most max) live times, oldest first. Returns the number.
int magic_live_latest(uint32_t *dst, int max);

typedef struct {
    bool    locked;      // the lock rule is met
    int32_t d;         // the best offset (ms)
    float   best;      // score for the best
    float   second;      // best score more than 3 s from the best
    int     captions;  // live captions that were compared
} magic_answer_t;

// Searches for the best offset between d_min and d_max. t_now = the clock time now (the end of the section).
// magic_search does everything at once (the test programs on the computer). In the box the steps are used:
// magic_search_begin, then magic_search_step until it returns true (about 1 ms of work per step), then magic_search_answer.
// A new section (magic_live_reset) aborts a search in progress.
magic_answer_t magic_search(int32_t d_min, int32_t d_max, uint32_t t_now);
bool magic_search_begin(int32_t d_min, int32_t d_max, uint32_t t_now);   // false: too few captions
// The same search with the CC times scaled around the start of the section (e.g. 0.959 for a file at PAL rate)
bool magic_search_begin_scale(int32_t d_min, int32_t d_max, uint32_t t_now, float scale);
bool magic_search_step(void);                                            // true: done (or no search)
bool magic_search_running(void);
magic_answer_t magic_search_answer(void);
// The score for an offset (likelihood ratio, positive = matches)
float magic_score(int32_t d, uint32_t t_now);
// The score for a list of CC times of your own (the clock's time, sorted), e.g. the captions before an interruption
float magic_score_list(const uint32_t *t, int n, int32_t d);
// The median of the distance to the nearest SRT caption (within max_ms) for a list of CC times.
// Returns the number of captions counted; spread = the median of the deviation from the median.
int magic_median_deviation(const uint32_t *t, int n, int32_t max_ms, int32_t *median, int32_t *spread);

// ---- The CC fingerprint: time and checksum per caption ----
// Two sorted lists: the saved one (read where it lies, normally in flash: magic_fp_load keeps the pointers, so the data must
// stay there until the next load, rebase or reset) and the new captions in RAM. A caption is new only if neither has it.
uint16_t magic_checksum(const char row[2][128], int count);   // 0 = text too short, not used
void magic_fp_reset(void);
void magic_fp_add(uint32_t t_srt, uint16_t chksum);           // t in SRT time (when the clock is locked)
// True and d = the fingerprint's time - t_srt when the caption already existed (within 1.5 s)
bool magic_fp_add_d(uint32_t t_srt, uint16_t chksum, int32_t *d);
int  magic_fp_count(void);       // saved + new
int  magic_fp_new_count(void);   // new since the last load
int  magic_fp_room(void);        // how many more can be added before the next save (0 = full: they are counted as full)
// The saved list (sorted); the new ones are dropped
void magic_fp_load(const uint32_t *t, const uint16_t *chksum, int count);
// The saved list has moved (rewritten by something else with the same content, e.g. a .l21 package for another file with
// it): the new ones stay, except those the saved list has now (no doubles) and those that no longer fit (the latest go).
// Returns how many new ones were dropped.
int  magic_fp_rebase(const uint32_t *t, const uint16_t *chksum, int count);
// Item k (0 to magic_fp_count() - 1) of both lists merged in time order: what a save writes. Fast when k counts up.
void magic_fp_item(int k, uint32_t *t, uint16_t *chksum);
// How many captions lie in [from, to) (both lists)
int  magic_fp_between(int64_t from, int64_t to);
// Compares a new live caption with the fingerprint. Gives true and d when two different captions point to the same
// offset (within 0.6 s). The voting is reset with magic_live_reset.
// can_be (or NULL): says whether an offset is possible at all; the others are not counted.
bool magic_fp_match(uint32_t t, uint16_t chksum, int32_t *d, bool (*can_be)(int32_t d));

// Counters for the web page's fingerprint box, since the file was chosen or the fingerprint was cleared
typedef struct {
    uint32_t heard;      // CC captions that were counted (after the drop-outs below)
    uint32_t sound;      // drop-out: ♪ or [sound]
    uint32_t dense;       // drop-out: less than 0.3 s after the previous caption
    uint32_t too_short;      // counts for the time but gives no checksum (fewer than 6 letters)
    uint32_t hits;   // was in the fingerprint when the box searched
    uint32_t added;       // was added to the fingerprint
    uint32_t known_hits;     // already existed (same sum within 1.5 s), was not added again
    uint32_t full;     // did not make it: the fingerprint was full
    uint32_t damaged;    // The decoding lost something, counts only for the time
} magic_counters_t;
void magic_counters_reset(void);
void magic_counters_get(magic_counters_t *dst);
int  magic_pending_count(void);      // captions waiting for the lock to be confirmed

// The fingerprint from the start of the section. At the lock the section's captions are saved
// moved by d (SRT time); when the lock is confirmed they, and the section's new captions, are put in the fingerprint.
void magic_pending_save(int32_t d);
void magic_pending_reset(void);
// Adds the section's captions (with the offset d) without removing those already waiting
void magic_pending_add(int32_t d);
int  magic_pending_to_fp2(bool with_live);   // the number of new ones in the fingerprint. false = only those that were waiting, not the section's
// True and d when the caption is in the fingerprint (within 1.5 s); never adds
bool magic_fp_compare(uint32_t t_srt, uint16_t chksum, int32_t *d);
