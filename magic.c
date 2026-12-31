// Magic Sync. See magic.h.
// The method is the same as in tools/magic_sync_sim.py: for each SRT caption in the section the
// distance to the nearest CC start is measured, and the distance is compared with what chance would give at the
// density CC has right there (likelihood ratio). The candidates are taken from a histogram over all pairs.
#include <string.h>
#include <math.h>
#include "magic.h"

// The start times lie in flash with the file (an index written when it was saved)
static const uint32_t *srt_t;
static int srt_n;

static uint32_t live_t[MAGIC_LIVE_MAX];
static uint16_t live_s[MAGIC_LIVE_MAX];              // the checksum for each live caption (for the fingerprint)
static int live_n;
static uint32_t live_start;

// Captions from the section before the lock, in SRT time; put in the fingerprint when the lock is confirmed
static uint32_t wait_t[MAGIC_LIVE_MAX];
static uint16_t wait_s[MAGIC_LIVE_MAX];
static int wait_n;

// The saved fingerprint (where it lies, normally flash) and the new captions (RAM), both sorted by time
static const uint32_t *base_t;
static const uint16_t *base_s;
static int base_n;
static uint32_t fp_t[MAGIC_FP_NEW];
static uint16_t fp_s[MAGIC_FP_NEW];
static int fp_n;
static struct { int k, i, j; } cur;              // magic_fp_item's place in the merge (k = i + j)
static void cur_reset(void) { cur.k = cur.i = cur.j = 0; }

// ---- The SRT file ----
static int has_arrow(const uint8_t *p, const uint8_t *end) {   // the line contains "-->"
    for (; p + 2 < end; p++) if (p[0] == '-' && p[1] == '-' && p[2] == '>') return 1;
    return 0;
}

static int digits(const uint8_t *p, const uint8_t *end, int n, uint32_t *v) {
    uint32_t x = 0;
    for (int i = 0; i < n; i++) {
        if (p + i >= end || p[i] < '0' || p[i] > '9') return 0;
        x = x * 10u + (uint32_t)(p[i] - '0');
    }
    *v = x;
    return 1;
}

// "HH:MM:SS,mmm" (the hour can have one or two digits, the decimal separator , or .)
static int read_time(const uint8_t *p, const uint8_t *end, uint32_t *ms) {
    uint32_t h, m, s, f;
    int hn = (p + 1 < end && p[1] == ':') ? 1 : 2;
    if (!digits(p, end, hn, &h)) return 0;
    p += hn;
    if (p >= end || *p++ != ':' || !digits(p, end, 2, &m)) return 0;
    p += 2;
    if (p >= end || *p++ != ':' || !digits(p, end, 2, &s)) return 0;
    p += 2;
    if (p >= end || (*p != ',' && *p != '.')) return 0;
    p++;
    if (!digits(p, end, 3, &f)) return 0;
    *ms = ((h * 60u + m) * 60u + s) * 1000u + f;
    return 1;
}

// The start times are read in one pass, oldest first, as the file is written to flash (no copy in RAM). A file is
// normally in time order; a caption out of order is put in place within the last MAGIC_SRT_WIN, which gives the same list
// as sorting the whole file. One that comes later than that is left out (counted in late).
void magic_times_begin(magic_times_t *g, const uint8_t *data, size_t length) {
    memset(g, 0, sizeof *g);
    g->p = data; g->end = data + length;
}

static bool next_row(magic_times_t *g, uint32_t *t) {     // the next timing line's start, false at the end
    while (g->p < g->end) {
        const uint8_t *row = g->p;
        const uint8_t *nl = memchr(row, '\n', (size_t)(g->end - row));
        const uint8_t *row_end = nl ? nl : g->end;
        g->p = row_end + 1;
        if (!nl) g->p = g->end;
        const uint8_t *p = row;
        while (p < row_end && (*p == ' ' || *p == 0xEF || *p == 0xBB || *p == 0xBF)) p++;   // space, BOM
        if (row_end - p > 16 && has_arrow(p, row_end) && read_time(p, row_end, t)) return true;
    }
    return false;
}

bool magic_times_next(magic_times_t *g, uint32_t *t) {
    while (g->out < MAGIC_SRT_MAX) {
        if (g->wn == MAGIC_SRT_WIN || (g->done && g->wn > 0)) {
            uint32_t v = g->win[0];                        // the earliest waiting
            memmove(g->win, g->win + 1, (size_t)(--g->wn) * sizeof g->win[0]);
            g->popped = v; g->any_popped = true;
            if (g->out > 0 && v - g->kept <= 300) continue; // captions closer than 0.3 s count as one
            g->kept = v; g->out++;
            *t = v;
            return true;
        }
        if (g->done) return false;
        uint32_t v;
        if (!next_row(g, &v)) { g->done = true; continue; }
        if (g->any_popped && v < g->popped) { g->late++; continue; }
        int i = g->wn++;                                   // insert in order (usually at the end)
        while (i > 0 && g->win[i - 1] > v) { g->win[i] = g->win[i - 1]; i--; }
        g->win[i] = v;
    }
    return false;
}

void magic_srt_set(const uint32_t *t, int n) {
    srt_t = t; srt_n = t && n > 0 ? n : 0;
}

int magic_load_srt_into(const uint8_t *data, size_t length, uint32_t *dst, int max) {
    magic_times_t g;
    magic_times_begin(&g, data, length);
    int n = 0;
    uint32_t t;
    while (n < max && magic_times_next(&g, &t)) dst[n++] = t;
    magic_srt_set(dst, n);
    return n;
}

int magic_srt_count(void) { return srt_n; }

// ---- Live ----
static int first_ge(const uint32_t *a, int n, int64_t x) {    // first index with a[i] >= x
    int lo = 0, hi = n;
    while (lo < hi) { int m = (lo + hi) / 2; if ((int64_t)a[m] < x) lo = m + 1; else hi = m; }
    return lo;
}

// The SRT captions that start in [a, b) in the file's time; *first = the first of them (when there is one)
int magic_srt_between(uint32_t a, uint32_t b, uint32_t *first) {
    int i = first_ge(srt_t, srt_n, a), j = first_ge(srt_t, srt_n, b);
    if (j <= i) return 0;
    if (first) *first = srt_t[i];
    return j - i;
}

static int is_sound(const char row[2][128], int count) {
    for (int i = 0; i < count; i++) {
        const char *r = row[i];
        while (*r == ' ') r++;
        if (i == 0 && *r == '[') return 1;
        if (strstr(r, "\xE2\x99\xAA")) return 1;     // ♪
    }
    return 0;
}

// Counters for the web page's fingerprint box; reset when a file is chosen or the fingerprint is cleared
static magic_counters_t R;
void magic_counters_reset(void) { memset(&R, 0, sizeof R); }
void magic_counters_get(magic_counters_t *dst) { *dst = R; }
int magic_pending_count(void) { return wait_n; }

static struct { int32_t d; int idx; } votes[24];
static int votes_n, votes_pos;
static bool search_active;

void magic_live_reset(uint32_t t_start) {
    live_n = 0;
    live_start = t_start;
    votes_n = votes_pos = 0;
    search_active = false;                                // a search in progress applies to the old section
}

// The clock was moved or got a new rate. The section's times are converted to the new clock:
// a caption at the old time t (when the clock showed k_old) gets the time k_new + (t - k_old) * q.
// A search in progress applies to the old times and is aborted.
void magic_live_if(double k_old, double k_new, double q) {
    double s = (double)k_new + ((double)live_start - (double)k_old) * q;
    live_start = s < 0 ? 0u : (uint32_t)(s + 0.5);
    for (int i = 0; i < live_n; i++) {
        double t = (double)k_new + ((double)live_t[i] - (double)k_old) * q;
        live_t[i] = t < 0 ? 0u : (uint32_t)(t + 0.5);
    }
    votes_n = votes_pos = 0;
    search_active = false;
}

uint32_t magic_live_begin(void) { return live_start; }


// Damaged = the CC decoding lost something while the caption was built. It counts for the time but gets
// no checksum, so that it is neither put in the fingerprint nor compared with it.
bool magic_live_add2(uint32_t t, const char row[2][128], int count, bool damaged) {
    if (count <= 0) return false;
    if (is_sound(row, count)) { R.sound++; return false; }
    if (live_n > 0 && t < live_t[live_n - 1] + 300) { R.dense++; return false; }
    if (live_n == MAGIC_LIVE_MAX) {                    // oldest out
        memmove(live_t, live_t + 1, (MAGIC_LIVE_MAX - 1) * sizeof live_t[0]);
        memmove(live_s, live_s + 1, (MAGIC_LIVE_MAX - 1) * sizeof live_s[0]);
        live_n--;
        live_start = live_t[0];
    }
    live_s[live_n] = damaged ? 0 : magic_checksum(row, count);
    if (damaged) R.damaged++;
    else if (!live_s[live_n]) R.too_short++;
    R.heard++;
    live_t[live_n++] = t;
    return true;
}

void magic_pending_save(int32_t d) {
    wait_n = 0;
    for (int i = 0; i < live_n; i++) {
        int64_t t = (int64_t)live_t[i] + d;
        if (t < 0 || !live_s[i]) continue;
        wait_t[wait_n] = (uint32_t)t; wait_s[wait_n] = live_s[i]; wait_n++;
    }
}

void magic_pending_reset(void) { wait_n = 0; }

// Adds (instead of replacing) the section's captions with the offset d, e.g. at
// an interruption before the lock is confirmed, so that what has already been heard does not disappear.
void magic_pending_add(int32_t d) {
    for (int i = 0; i < live_n; i++) {
        int64_t t = (int64_t)live_t[i] + d;
        if (t < 0 || !live_s[i]) continue;
        if (wait_n == MAGIC_LIVE_MAX) {               // oldest out
            memmove(wait_t, wait_t + 1, (MAGIC_LIVE_MAX - 1) * sizeof wait_t[0]);
            memmove(wait_s, wait_s + 1, (MAGIC_LIVE_MAX - 1) * sizeof wait_s[0]);
            wait_n--;
        }
        wait_t[wait_n] = (uint32_t)t; wait_s[wait_n] = live_s[i]; wait_n++;
    }
}

int magic_live_latest(uint32_t *dst, int max) {
    int n = live_n < max ? live_n : max;
    memcpy(dst, live_t + live_n - n, (size_t)n * sizeof dst[0]);
    return n;
}

// With_live = false: only the captions that were waiting (before an interruption), not the section's own
int magic_pending_to_fp2(bool with_live) {
    int before = fp_n;
    for (int i = 0; i < wait_n; i++) magic_fp_add(wait_t[i], wait_s[i]);
    for (int i = 0; with_live && i < live_n; i++) magic_fp_add(live_t[i], live_s[i]);
    wait_n = 0;
    return fp_n - before;
}

int magic_live_count(void) { return live_n; }

// ---- Score ----
// Distance classes (ms) and how the distances are distributed at the right offset (measured on two films)
static const int32_t CLASS_MS[7] = { 0, 150, 300, 500, 1000, 2000, 2000000000 };
static const float G[6] = { 0.33f, 0.20f, 0.19f, 0.21f, 0.05f, 0.02f };
#define Q 0.7f
#define DENSITY_MAX 40
static float table[DENSITY_MAX + 1][6];
static int table_done;

static void build_table(void) {
    for (int n = 0; n <= DENSITY_MAX; n++) {
        float lam = (n < 1 ? 0.5f : (float)n) / 10.0f;   // CC captions per second around the place
        for (int k = 0; k < 6; k++) {
            float a = (float)CLASS_MS[k] / 1000.0f, b = k == 5 ? 1e9f : (float)CLASS_MS[k + 1] / 1000.0f;
            float p0 = expf(-2.0f * lam * a) - expf(-2.0f * lam * b);
            if (p0 < 1e-4f) p0 = 1e-4f;
            if (p0 > 1.0f) p0 = 1.0f;
            float p1 = Q * G[k] + (1.0f - Q) * p0;
            table[n][k] = logf(p1 / p0);
        }
    }
    table_done = 1;
}

// The score for the caption list lt (the clock's time, sorted) from start to t_now, with the offset d
static float score_against(const uint32_t *lt, int ln, uint32_t start, int32_t d, uint32_t t_now) {
    if (!table_done) build_table();
    if (ln < 2) return 0.0f;
    float chksum = 0.0f;
    int i = first_ge(srt_t, srt_n, (int64_t)start + d);
    for (; i < srt_n && (int64_t)srt_t[i] <= (int64_t)t_now + d; i++) {
        int64_t m = (int64_t)srt_t[i] - d;               // the SRT caption in the clock's time
        int j = first_ge(lt, ln, m);
        int64_t dist = 2000000000;
        if (j < ln) dist = (int64_t)lt[j] - m;
        if (j > 0 && m - (int64_t)lt[j - 1] < dist) dist = m - (int64_t)lt[j - 1];
        int n = first_ge(lt, ln, m + 5000) - first_ge(lt, ln, m - 5000);
        if (n > DENSITY_MAX) n = DENSITY_MAX;
        int k = 0;
        while (k < 5 && dist >= CLASS_MS[k + 1]) k++;
        chksum += table[n][k];
    }
    return chksum;
}

float magic_score(int32_t d, uint32_t t_now) { return score_against(live_t, live_n, live_start, d, t_now); }

float magic_score_list(const uint32_t *t, int n, int32_t d) {
    if (n < 2) return 0.0f;
    return score_against(t, n, t[0], d, t[n - 1] + 2000u);
}

// The median of the distance from each CC caption to the nearest SRT caption (SRT time - clock time),
// only distances within max_ms count. Returns the number counted; spread = the median of |deviation - median|.
static void sort_by(int32_t *a, int n) {
    for (int i = 1; i < n; i++) { int32_t v = a[i]; int j = i - 1; while (j >= 0 && a[j] > v) { a[j + 1] = a[j]; j--; } a[j + 1] = v; }
}
int magic_median_deviation(const uint32_t *t, int n, int32_t max_ms, int32_t *median, int32_t *spread) {
    int32_t a[64]; int k = 0;
    if (n > 64) { t += n - 64; n = 64; }
    for (int i = 0; i < n; i++) {
        int j = first_ge(srt_t, srt_n, (int64_t)t[i]);
        int64_t b = 2000000000;
        if (j < srt_n) b = (int64_t)srt_t[j] - t[i];
        if (j > 0 && (int64_t)t[i] - srt_t[j - 1] < (b < 0 ? -b : b)) b = (int64_t)srt_t[j - 1] - t[i];
        if (b <= max_ms && b >= -max_ms) a[k++] = (int32_t)b;
    }
    *median = 0; *spread = 0;
    if (k == 0) return 0;
    sort_by(a, k);
    int32_t m = a[k / 2];
    for (int i = 0; i < k; i++) a[i] = a[i] > m ? a[i] - m : m - a[i];
    sort_by(a, k);
    *median = m; *spread = a[k / 2];
    return k;
}

// ---- Search ----
#define HIST_MAX   6000
#define TOP_N       150
#ifndef MAGIC_FP_VOTES
#define MAGIC_FP_VOTES 3   // three captions pointing to the same offset
#endif
static uint8_t hist[HIST_MAX];

// The search is done in small steps: a whole search at once can take more than 0.2 s on
// core 1, and the drawing and the remote would stand still. Each step is at most about 1 ms of work.
// The search works on a copy of the live list, so that new captions during the search do not
// disturb it, and so that the times can be scaled when the box tries whether the file has another rate (PAL).
static uint32_t search_t[MAGIC_LIVE_MAX];
static int search_n;
static uint32_t search_start;

static struct {
    int phase;                       // 0 histogram, 1 the best bins, 2 score per bin, 3 done
    int64_t lo, hi;
    int32_t bin_w;
    int nb, i, tn, k;
    uint32_t t_now;
    float best; int32_t bd;
    int step;
    magic_answer_t answer;
} S;
static int top[TOP_N];
static int32_t slot_d[TOP_N];
static float slot_p[TOP_N];

bool magic_search_begin(int32_t d_min, int32_t d_max, uint32_t t_now) { return magic_search_begin_scale(d_min, d_max, t_now, 1.0f); }

// scale: the CC times are converted around the start of the section, t = start + (t - start) * scale. 1 = ordinary search.
bool magic_search_begin_scale(int32_t d_min, int32_t d_max, uint32_t t_now, float scale) {
    search_active = false;
    memset(&S, 0, sizeof S);
    S.answer = (magic_answer_t){ false, 0, 0.0f, -99.0f, live_n };
    if (live_n < 3 || srt_n < 3) return false;
    search_n = live_n; search_start = live_start;
    for (int i = 0; i < live_n; i++) {
        double t = (double)live_start + ((double)live_t[i] - (double)live_start) * (double)scale;
        search_t[i] = t < 0 ? 0u : (uint32_t)t;
    }
    {
        double t = (double)live_start + ((double)t_now - (double)live_start) * (double)scale;
        t_now = t < 0 ? 0u : (uint32_t)t;
    }
    // Offsets that can give pairs at all
    int64_t lo = (int64_t)srt_t[0] - search_t[search_n - 1], hi = (int64_t)srt_t[srt_n - 1] - search_t[0];
    if (lo < d_min) lo = d_min;
    if (hi > d_max) hi = d_max;
    if (lo > hi) return false;
    int32_t bin_w = 2000;
    while ((hi - lo) / bin_w + 1 > HIST_MAX) bin_w *= 2;
    S.lo = lo; S.hi = hi; S.bin_w = bin_w;
    S.nb = (int)((hi - lo) / bin_w) + 1;
    S.t_now = t_now;
    S.best = -1e9f;
    memset(hist, 0, (size_t)S.nb);
    search_active = true;
    return true;
}

bool magic_search_running(void) { return search_active; }

bool magic_search_step(void) {
    if (!search_active) return true;
    S.step++;
    if (S.phase == 0) {                                 // histogram over all pairs, a few live captions per step
        // A file can have up to 5000 start times: fewer live captions per step then, so that
        // a step stays short (the result is the same; only the steps are smaller)
        int stop_at = S.i + (srt_n > 2000 ? 2 : 4);
        if (stop_at > search_n) stop_at = search_n;
        for (; S.i < stop_at; S.i++) {
            int j = first_ge(srt_t, srt_n, (int64_t)search_t[S.i] + S.lo);
            for (; j < srt_n && (int64_t)srt_t[j] - search_t[S.i] <= S.hi; j++) {
                int b = (int)(((int64_t)srt_t[j] - search_t[S.i] - S.lo) / S.bin_w);
                if (b >= 0 && b < S.nb && hist[b] < 255) hist[b]++;
            }
        }
        if (S.i >= search_n) { S.phase = 1; S.i = 0; }
        return false;
    }
    if (S.phase == 1) {                                 // the most visited bins, 300 bins per step
        int stop_at = S.i + 300;
        if (stop_at > S.nb) stop_at = S.nb;
        for (int b = S.i; b < stop_at; b++) {
            if (hist[b] == 0) continue;
            if (S.tn < TOP_N) { top[S.tn++] = b; continue; }
            int min = 0;
            for (int k = 1; k < TOP_N; k++) if (hist[top[k]] < hist[top[min]]) min = k;
            if (hist[b] <= hist[top[min]]) continue;
            top[min] = b;
        }
        S.i = stop_at;
        if (S.i >= S.nb) { S.phase = 2; S.k = 0; }
        return false;
    }
    if (S.phase == 2) {                                 // score in steps of 0.2 s in and around one bin per step
        if (S.k < S.tn) {
            int k = S.k++;
            int64_t a = S.lo + (int64_t)top[k] * S.bin_w - 400, b = a + S.bin_w + 800;
            slot_p[k] = -1e9f; slot_d[k] = (int32_t)a;
            for (int64_t d = a; d <= b; d += 200) {
                float p = score_against(search_t, search_n, search_start, (int32_t)d, S.t_now);
                if (p > slot_p[k]) { slot_p[k] = p; slot_d[k] = (int32_t)d; }
            }
            if (slot_p[k] > S.best) { S.best = slot_p[k]; S.bd = slot_d[k]; }
            return false;
        }
        // Finer around the best, and the best offset more than 3 s from it
        for (int32_t d = S.bd - 150; d <= S.bd + 150; d += 50) {
            float p = score_against(search_t, search_n, search_start, d, S.t_now);
            if (p > S.best) { S.best = p; S.bd = d; }
        }
        float second = -99.0f;
        for (int k = 0; k < S.tn; k++)
            if ((slot_d[k] > S.bd ? slot_d[k] - S.bd : S.bd - slot_d[k]) > 3000 && slot_p[k] > second) second = slot_p[k];
        S.answer.d = S.bd; S.answer.best = S.tn ? S.best : 0.0f; S.answer.second = second; S.answer.captions = search_n;
        S.answer.locked = S.tn && S.best >= MAGIC_A && S.best - second >= MAGIC_B;
        S.phase = 3;
        search_active = false;
    }
    return true;
}

magic_answer_t magic_search_answer(void) { return S.answer; }

magic_answer_t magic_search(int32_t d_min, int32_t d_max, uint32_t t_now) {
    if (!magic_search_begin(d_min, d_max, t_now)) return S.answer;
    while (!magic_search_step()) {}
    return S.answer;
}

// ---- The CC fingerprint ----
uint16_t magic_checksum(const char row[2][128], int count) {
    uint32_t h = 2166136261u;
    int n = 0;
    for (int i = 0; i < count; i++)
        for (const unsigned char *p = (const unsigned char *)row[i]; *p; p++) {
            unsigned char c = *p;
            if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');   // upper case or not does not matter
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 0x80)) continue;
            h = (h ^ c) * 16777619u;
            n++;
        }
    if (n < 6) return 0;                              // "Yeah." and the like say too little
    uint16_t s = (uint16_t)(h ^ (h >> 16));
    return s ? s : 1;
}

void magic_fp_reset(void) { base_n = 0; fp_n = 0; cur_reset(); }
int magic_fp_count(void) { return base_n + fp_n; }
int magic_fp_new_count(void) { return fp_n; }
int magic_fp_room(void) {
    int a = MAGIC_FP_NEW - fp_n, b = MAGIC_FP_MAX - base_n - fp_n;
    return a < b ? (a > 0 ? a : 0) : (b > 0 ? b : 0);
}

static bool known_in(const uint32_t *a, const uint16_t *s, int n, uint32_t t_srt, uint16_t chksum, int32_t *d);

int magic_fp_rebase(const uint32_t *t, const uint16_t *chksum, int count) {
    if (count < 0) count = 0;
    if (count > MAGIC_FP_MAX) count = MAGIC_FP_MAX;
    base_t = t; base_s = chksum; base_n = count;
    cur_reset();
    int n = 0, was = fp_n;
    for (int i = 0; i < fp_n; i++) {                   // keep the order: the list stays sorted
        int32_t d;
        if (known_in(base_t, base_s, base_n, fp_t[i], fp_s[i], &d)) continue;
        fp_t[n] = fp_t[i]; fp_s[n] = fp_s[i]; n++;
    }
    if (n > MAGIC_FP_MAX - base_n) n = MAGIC_FP_MAX - base_n;
    fp_n = n;
    return was - fp_n;
}

void magic_fp_load(const uint32_t *t, const uint16_t *chksum, int count) {
    fp_n = 0;
    magic_fp_rebase(t, chksum, count);
}

// The merge: the smaller time first, the saved one first when they are equal
void magic_fp_item(int k, uint32_t *t, uint16_t *chksum) {
    if (k < cur.k) cur_reset();
    for (;;) {
        bool from_base = cur.i < base_n && (cur.j >= fp_n || base_t[cur.i] <= fp_t[cur.j]);
        if (cur.i >= base_n && cur.j >= fp_n) { *t = 0; *chksum = 0; return; }   // past the end: never asked for
        if (cur.k == k) {
            *t = from_base ? base_t[cur.i] : fp_t[cur.j];
            *chksum = from_base ? base_s[cur.i] : fp_s[cur.j];
            return;
        }
        if (from_base) cur.i++; else cur.j++;
        cur.k++;
    }
}

int magic_fp_between(int64_t from, int64_t to) {
    if (to <= from) return 0;
    return first_ge(base_t, base_n, to) - first_ge(base_t, base_n, from) + first_ge(fp_t, fp_n, to) - first_ge(fp_t, fp_n, from);
}

void magic_fp_add(uint32_t t_srt, uint16_t chksum) { int32_t d; magic_fp_add_d(t_srt, chksum, &d); }

// Is the caption (same checksum within 1.5 s) in the sorted list a? d = its time - t_srt
static bool known_in(const uint32_t *a, const uint16_t *s, int n, uint32_t t_srt, uint16_t chksum, int32_t *d) {
    int i = first_ge(a, n, (int64_t)t_srt - 1500);
    for (int k = i; k < n && a[k] <= t_srt + 1500; k++)
        if (s[k] == chksum) { *d = (int32_t)((int64_t)a[k] - t_srt); return true; }
    return false;
}

// Like magic_fp_add, but gives true and the deviation d (the fingerprint's time minus t_srt) when the caption
// already existed. After the confirmation d shows whether the clock has drifted.
bool magic_fp_add_d(uint32_t t_srt, uint16_t chksum, int32_t *d) {
    if (!chksum) return false;
    if (known_in(base_t, base_s, base_n, t_srt, chksum, d) || known_in(fp_t, fp_s, fp_n, t_srt, chksum, d)) {
        R.known_hits++;                                // it already exists (the film is watched again)
        return true;
    }
    if (magic_fp_room() == 0) { R.full++; return false; }
    R.added++;
    int i = first_ge(fp_t, fp_n, t_srt);
    memmove(fp_t + i + 1, fp_t + i, (size_t)(fp_n - i) * sizeof fp_t[0]);
    memmove(fp_s + i + 1, fp_s + i, (size_t)(fp_n - i) * sizeof fp_s[0]);
    fp_t[i] = t_srt; fp_s[i] = chksum; fp_n++;
    cur_reset();
    return false;
}

// Like magic_fp_add_d but never adds (after an interruption, before the clock is checked)
bool magic_fp_compare(uint32_t t_srt, uint16_t chksum, int32_t *d) {
    if (!chksum) return false;
    if (known_in(base_t, base_s, base_n, t_srt, chksum, d) || known_in(fp_t, fp_s, fp_n, t_srt, chksum, d)) {
        R.known_hits++;
        return true;
    }
    return false;
}

// One caption of the fingerprint with the same checksum as the live one: does it make MAGIC_FP_VOTES with the others?
static bool fp_vote(int32_t d, int idx, int32_t *d_out) {
    int hit = 0, prev = -1;                    // other captions pointing to the same offset
    int32_t equal[25]; int nl = 0;
    equal[nl++] = d;
    for (int v = 0; v < votes_n; v++) {
        int32_t e = votes[v].d - d;
        if (votes[v].idx != idx && votes[v].idx != prev && e >= -600 && e <= 600) {
            hit++; prev = votes[v].idx; equal[nl++] = votes[v].d;
        }
    }
    if (hit >= MAGIC_FP_VOTES - 1) {
        // The median of the captions pointing to the same offset, not just
        // the last one (a single caption can be a few tenths off)
        for (int i = 1; i < nl; i++) for (int j = i; j > 0 && equal[j] < equal[j - 1]; j--) { int32_t x = equal[j]; equal[j] = equal[j - 1]; equal[j - 1] = x; }
        *d_out = equal[nl / 2];
        return true;
    }
    votes[votes_pos].d = d; votes[votes_pos].idx = idx;
    votes_pos = (votes_pos + 1) % 24;
    if (votes_n < 24) votes_n++;
    return false;
}

// The saved list lies in flash (up to 5000 captions, 30 kB), so only the checksums are read for every caption
// (10 kB), and the times only for the few with the same checksum. Those are then taken in time order, as one list.
#define MATCH_MAX 32
bool magic_fp_match(uint32_t t, uint16_t chksum, int32_t *d_out, bool (*can_be)(int32_t d)) {
    if (!chksum || base_n + fp_n == 0) return false;
    static int idx;
    idx++;
    uint16_t bi[MATCH_MAX], fi[MATCH_MAX];       // indexes (at most 5000 and 1200): small on core 1's stack
    int nb = 0, nf = 0;
    for (int k = 0; k < base_n && nb < MATCH_MAX; k++) if (base_s[k] == chksum) bi[nb++] = (uint16_t)k;
    for (int k = 0; k < fp_n && nf < MATCH_MAX; k++) if (fp_s[k] == chksum) fi[nf++] = (uint16_t)k;
    if (nb + nf) R.hits++;
    for (int i = 0, j = 0; i < nb || j < nf; ) {
        bool from_base = i < nb && (j >= nf || base_t[bi[i]] <= fp_t[fi[j]]);
        uint32_t ft = from_base ? base_t[bi[i++]] : fp_t[fi[j++]];
        int32_t d = (int32_t)((int64_t)ft - t);
        if (can_be && !can_be(d)) continue;
        if (fp_vote(d, idx, d_out)) return true;
    }
    return false;
}
