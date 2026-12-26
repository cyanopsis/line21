// Power loss and flash errors in the store (files.c, format B), with the flash simulator.
// For each operation the power is cut at every flash step in turn (and in a second pass each step is made to fail
// instead). After a cut Line21 starts again (files_init) and every file must be what was there before or what was
// being written, never something that looks valid but is wrong, and never two versions. A version that lost must not
// come back later either: the test deletes the winner and starts again.
// Then the store's other promises: a damaged post is not shown, the old format (SRT1 slots) is not read, a fingerprint
// follows the file's content, and space is kept so that saving a fingerprint never fails for lack of space.
// The fingerprint holds up to 5000 captions, and Magic Sync's save merges the saved ones (read in flash
// where they lie) with the new ones in RAM while the new post is written (magic.c, linked in for that).
// KNOWN: a fault that is known and not fixed yet; it does not fail the run, but if it no longer happens the run fails,
// so that the list is kept true. Format B emptied the list.
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include "pico/stdlib.h"
#include "files.h"
#include "magic.h"
#include <stddef.h>
#include <stdio.h>

static int failures, known_left;
static uint8_t before[SIM_FLASH_SIZE];

static void check(const char *name, int bad, int total, const char *known) {
    if (!known) {
        printf("%-5s %s (%d of %d steps wrong)\n", bad ? "FAIL" : "PASS", name, bad, total);
        if (bad) failures++;
    } else if (bad) {
        printf("KNOWN %s: %d of %d steps wrong. %s\n", name, bad, total, known);
        known_left++;
    } else {
        printf("FAIL  %s: listed as a known fault but it no longer happens: move it to the checked list\n", name);
        failures++;
    }
}

static void expect(const char *name, bool ok) {
    printf("%-5s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) failures++;
}

// A restart: the store is read again (what files_init prints is not part of the test)
static void restart(void) {
    fflush(stdout);
    int keep = dup(1), null = open("/dev/null", O_WRONLY);
    dup2(null, 1);
    files_init();
    fflush(stdout);
    dup2(keep, 1); close(keep); close(null);
}

static uint8_t data_a[130000], data_b[130000];
static const srt_info_t info = { 100, SRT_UTF8, 0, 0, "" };

static void make(uint8_t *d, size_t n, uint32_t seed) {
    sim_seed(seed);
    for (size_t i = 0; i < n; i++) d[i] = (uint8_t)('a' + sim_rand() % 26);
}

static int named(const char *name) { return file_find(name); }
static bool file_is(const char *name, const uint8_t *d, uint32_t n) {
    int slot = named(name);
    const file_header_t *h = file_header(slot);
    return h && h->length == n && memcmp(file_data(slot), d, n) == 0;
}

// Runs op with the power cut at step k (or step k failing). Returns 1 if the power was cut, 0 if op ran to its end.
static int (*op_fn)(void);
static int op_ret;
static int run(long k, bool fail) {
    memcpy(sim_flash, before, SIM_FLASH_SIZE);
    restart();
    sim_reset_counts();
    sim_cut_at = fail ? -1 : k;
    sim_fail_at = fail ? k : -1;
    if (setjmp(sim_power)) { sim_cut_at = -1; return 1; }
    op_ret = op_fn();
    sim_cut_at = sim_fail_at = -1;
    return 0;
}

// ---- the operations (the store holds a.srt, and z.srt that is never touched) ----
static int op_save_new(void) { int s = file_free(); return file_save(s, "b.srt", data_b, 20000, &info); }
static int op_replace(void) { return file_save(named("a.srt"), "a.srt", data_b, 30000, &info); }
static int op_rename(void) { return file_rename(named("a.srt"), "renamed.srt"); }
static int op_delete(void) { return file_erase(named("a.srt")); }

#define FPN FILE_FP_MAX
#define FPA_N 3800                     // a.srt's fingerprint before: with 1200 new ones it becomes a full one (5000)
#define FP_NEW MAGIC_FP_NEW
static uint32_t fp_t_a[FPN], fp_t_b[FPN], fp_t_new[FP_NEW], fp_t_m[FPN];
static uint16_t fp_s_a[FPN], fp_s_b[FPN], fp_s_new[FP_NEW], fp_s_m[FPN];
static const int32_t starts_a[1] = { 0 }, starts_b[2] = { 0, 3240000 };
static int fp_save(int slot, const uint32_t *t, const uint16_t *s, int n, int ns, const int32_t *st) {
    file_fp_arrays_t a = { t, s };
    return file_fp_save(slot, file_fp_arrays, &a, n, ns, st, 1.0, NULL, 0, 0);
}
static int op_fp_save(void) { return fp_save(named("a.srt"), fp_t_b, fp_s_b, 900, 2, starts_b); }
// The same with statistics per side: side 1 is done and keeps its end (the "L21D" record), with and without a side number
static const file_side_t sides_b[2] = { { 1300, 3239000, 3240000 }, { 40, 3300000, -1 } };
static int op_fp_ends(void) {
    file_fp_arrays_t a = { fp_t_b, fp_s_b };
    return file_fp_save(named("a.srt"), file_fp_arrays, &a, 900, 2, starts_b, 1.0, sides_b, 0, 0);
}
static bool ends_are(int slot, const file_side_t *want, int nr) {
    file_side_t s[8]; int32_t st = -1; int n = 0;
    bool num = file_fp_number(slot, &st, &n);
    return file_fp_sides(slot, s, 8) == 2 && !memcmp(s, want, 2 * sizeof s[0]) && (nr ? num && n == nr && st == starts_b[0] : !num);
}
// As Magic Sync saves at a pause: the saved fingerprint where it lies in flash, 1200 new ones in RAM, merged
static void fp_item(void *ctx, int k, uint32_t *t, uint16_t *chksum) { (void)ctx; magic_fp_item(k, t, chksum); }
static int op_fp_merge(void) {
    int slot = named("a.srt");
    const uint32_t *t; const uint16_t *s;
    int n = file_fp(slot, &t, &s);
    magic_fp_load(t, s, n);
    for (int i = 0; i < FP_NEW; i++) magic_fp_add(fp_t_new[i], fp_s_new[i]);
    if (magic_fp_count() != FPA_N + FP_NEW || magic_fp_room() != 0) return -9;
    return file_fp_save(slot, fp_item, NULL, magic_fp_count(), 2, starts_b, 1.0, NULL, 0, 0);
}
static uint8_t block_b[FILE_FP_SLOT]; static uint32_t block_b_n;
static int op_fp_erase(void) { return file_fp_erase(named("a.srt")); }

// the fingerprint of a.srt is the old one (1) in full, the new one (2) in full, or none (0); -1 = wrong
static int fp_state(void) {
    int slot = named("a.srt");
    if (slot < 0) return 0;
    const uint32_t *t; const uint16_t *s;
    int n = file_fp(slot, &t, &s);
    int32_t st[8]; int ns = file_fp_starts(slot, st, 8);
    if (n <= 0 && ns <= 0) return 0;
    if (n == FPA_N && ns == 1 && !memcmp(t, fp_t_a, FPA_N * 4) && !memcmp(s, fp_s_a, FPA_N * 2)) return 1;
    if (n == 900 && ns == 2 && st[1] == starts_b[1] && !memcmp(t, fp_t_b, 900 * 4) && !memcmp(s, fp_s_b, 900 * 2)) return 2;
    if (n == FPN && ns == 2 && st[1] == starts_b[1] && !memcmp(t, fp_t_m, FPN * 4) && !memcmp(s, fp_s_m, FPN * 2)) return 3;
    return -1;
}

static bool z_ok(void) { return file_is("z.srt", data_b + 5000, 40000) && file_count() <= 3; }
static bool a_old(void) { return file_is("a.srt", data_a, 25000); }

typedef bool (*state_ok_t)(void);
static bool ok_save_new(void) { return z_ok() && a_old() && (named("b.srt") < 0 || file_is("b.srt", data_b, 20000)); }
static bool ok_replace(void) { return z_ok() && (a_old() || file_is("a.srt", data_b, 30000)) && file_count() == 2; }
static bool ok_rename(void) { return z_ok() && file_count() == 2 && ((a_old() && named("renamed.srt") < 0) ||
                                                   (named("a.srt") < 0 && file_is("renamed.srt", data_a, 25000))); }
static bool ok_delete(void) { return z_ok() && (named("a.srt") < 0 || (a_old() && fp_state() == 1)); }
static bool ok_fp(void) { return z_ok() && a_old() && fp_state() >= 0; }
static bool ok_fp_erase(void) { return z_ok() && a_old() && (fp_state() == 0 || fp_state() == 1); }

// After a step that failed (no power loss): an operation that says it succeeded must have done it all
static bool done_save_new(void) { return file_is("b.srt", data_b, 20000); }
static bool done_replace(void) { return file_is("a.srt", data_b, 30000); }
static bool done_rename(void) { return file_is("renamed.srt", data_a, 25000) && named("a.srt") < 0; }
static bool done_delete(void) { return named("a.srt") < 0; }
static bool done_fp(void) { return fp_state() == 2; }
static bool done_fp_ends(void) { return done_fp() && ends_are(named("a.srt"), sides_b, 0); }
static bool ok_fp_merge(void) { return z_ok() && a_old() && (fp_state() == 1 || fp_state() == 3); }
static bool done_fp_merge(void) { return fp_state() == 3; }
static bool done_fp_erase(void) { return fp_state() == 0; }

// No version that lost may come back: every file is deleted, Line21 starts again, and the store must be empty
static bool nothing_returns(void) {
    for (int i = 0; i < FILE_SLOTS; i++) if (file_header(i)) file_erase(i);
    restart();
    return file_count() == 0;
}

// ---- Uploads straight into flash, and an SRT file's start times saved with it ----
// Made-up SRT text: captions about 3.5 s apart, about 70 bytes each (as measured on real files). disorder: every 10th
// caption is written after the next one (a file slightly out of time order).
static uint8_t srt_a[FILE_MAX + 4096], srt_b[FILE_MAX + 4096], srt_big[FILE_MAX + 4096];
static uint32_t srt_a_n, srt_b_n, srt_big_n;
static uint32_t make_srt(uint8_t *d, uint32_t max, int captions, uint32_t seed, bool disorder) {
    uint32_t n = 0;
    for (int k = 0; k < captions; k++) {
        int i = disorder && k % 10 == 0 && k + 1 < captions ? k + 1 : disorder && k % 10 == 1 ? k - 1 : k;
        uint32_t s = 1000u + (uint32_t)i * 3500u + seed % 7u * 13u, e = s + 2000u;
        char row[200];
        int m = snprintf(row, sizeof row, "%d\r\n%02u:%02u:%02u,%03u --> %02u:%02u:%02u,%03u\r\nLine %d, seed %u.\r\n\r\n", k + 1,
                         s / 3600000u, s / 60000u % 60u, s / 1000u % 60u, s % 1000u, e / 3600000u, e / 60000u % 60u,
                         e / 1000u % 60u, e % 1000u, i, seed);
        if (n + (uint32_t)m > max) break;
        memcpy(d + n, row, (size_t)m);
        n += (uint32_t)m;
    }
    return n;
}

// The start times as Magic Sync made them before 0.13.93 (the whole file sorted in RAM, then closer than 0.3 s merged)
static int ref_times(const uint8_t *d, uint32_t n, uint32_t *out, int max) {
    int k = 0;
    const uint8_t *p = d, *end = d + n;
    while (p < end && k < max) {
        const uint8_t *nl = memchr(p, '\n', (size_t)(end - p)), *re = nl ? nl : end;
        const char *a = memchr(p, '>', (size_t)(re - p));
        unsigned h, m, s, f;
        if (a && sscanf((const char *)p, "%u:%u:%u,%u", &h, &m, &s, &f) == 4) {
            uint32_t t = ((h * 60u + m) * 60u + s) * 1000u + f;
            int i = k++;
            while (i > 0 && out[i - 1] > t) { out[i] = out[i - 1]; i--; }
            out[i] = t;
        }
        p = re + 1;
    }
    int j = 0;
    for (int i = 0; i < k; i++) if (j == 0 || out[i] - out[j - 1] > 300) out[j++] = out[i];
    return j;
}

static uint32_t ref_t[MAGIC_SRT_MAX + 100];
static bool index_is(int slot, const uint8_t *d, uint32_t n) {    // the file's start times are those of its text
    const uint32_t *t;
    int k = file_index(slot, &t), r = ref_times(d, n, ref_t, MAGIC_SRT_MAX + 100);
    if (r > MAGIC_SRT_MAX) r = MAGIC_SRT_MAX;
    return k == r && k > 0 && !memcmp(t, ref_t, (size_t)k * 4u);
}
static bool srt_is(const char *name, const uint8_t *d, uint32_t n) { return file_is(name, d, n) && index_is(named(name), d, n); }

static srt_info_t info_of(const uint8_t *d, uint32_t n) { srt_info_t i; srt_check(d, n, &i); return i; }

// An upload as web.c does it: pieces of 1460 bytes (one network packet)
static int upload(const char *name, const uint8_t *d, uint32_t n, bool replace) {
    int r = file_upload_begin(n, name);
    if (r) return r;
    for (uint32_t o = 0; o < n; o += 1460) {
        uint32_t k = n - o < 1460 ? n - o : 1460;
        if (file_upload_put(d + o, k)) { file_upload_cancel(); return -2; }
    }
    srt_info_t i; int slot;
    return file_upload_end(name, replace, &i, &slot);
}
// A package's fingerprint block after its file, as web.c streams it
static int import_stream(int slot, const uint8_t *d, uint32_t n) {
    int r = file_fp_import_begin(slot, n);
    if (r) return r;
    for (uint32_t o = 0; o < n; o += 1460) {
        uint32_t k = n - o < 1460 ? n - o : 1460;
        if (file_fp_import_put(d + o, k)) { file_upload_cancel(); return -2; }
    }
    return file_fp_import_end();
}

static int op_up_new(void) { return upload("b.srt", srt_b, srt_b_n, false); }
static int op_up_replace(void) { return upload("a.srt", srt_b, srt_b_n, true); }
static int op_up_rename(void) { return file_rename(named("a.srt"), "renamed.srt"); }
static int op_up_import(void) { return import_stream(named("a.srt"), block_b, block_b_n); }
static int op_upgrade(void) {                       // as core 1 does it, one file at a time, until none is left
    for (int k = 0; k < 10 && files_upgrade_step(); k++) {}
    const uint32_t *t;
    return file_index(named("a.srt"), &t) > 0 ? 0 : -1;
}
static bool sa_old(void) { return srt_is("a.srt", srt_a, srt_a_n); }
static bool ok_up_new(void) { return z_ok() && sa_old() && (named("b.srt") < 0 || srt_is("b.srt", srt_b, srt_b_n)); }
static bool done_up_new(void) { return srt_is("b.srt", srt_b, srt_b_n); }
static bool ok_up_replace(void) { return z_ok() && file_count() == 2 && (sa_old() ? fp_state() == 1 : srt_is("a.srt", srt_b, srt_b_n) && fp_state() == 0); }
static bool done_up_replace(void) { return srt_is("a.srt", srt_b, srt_b_n) && fp_state() == 0; }
static bool ok_up_rename(void) { return z_ok() && file_count() == 2 && ((sa_old() && named("renamed.srt") < 0) ||
                                       (named("a.srt") < 0 && srt_is("renamed.srt", srt_a, srt_a_n))); }
static bool done_up_rename(void) { return srt_is("renamed.srt", srt_a, srt_a_n) && named("a.srt") < 0; }
static bool ok_up_import(void) { return z_ok() && sa_old() && fp_state() >= 0; }
// a.srt from before 0.13.93: its text the same, without start times or with the right ones, its fingerprint kept
static bool ok_upgrade(void) {
    const uint32_t *t;
    return z_ok() && file_is("a.srt", srt_a, srt_a_n) && fp_state() == 1 && (file_index(named("a.srt"), &t) == 0 || index_is(named("a.srt"), srt_a, srt_a_n));
}
static bool done_upgrade(void) { return sa_old() && fp_state() == 1; }

// a.srt (SRT text) with a fingerprint, z.srt that is never touched
static void setup_srt(bool with_fp) {
    memset(sim_flash, 0xFF, SIM_FLASH_SIZE);
    restart();
    srt_info_t ia = info_of(srt_a, srt_a_n);
    if (file_save(file_free(), "z.srt", data_b + 5000, 40000, &info) || file_save(file_free(), "a.srt", srt_a, srt_a_n, &ia) ||
        (with_fp && fp_save(named("a.srt"), fp_t_a, fp_s_a, FPA_N, 1, starts_a))) {
        printf("FAIL  setup srt\n"); exit(1);
    }
    memcpy(before, sim_flash, SIM_FLASH_SIZE);
}

// A post as 0.13.91-0.13.92 wrote it (no extra header fields, no start times), at the store's sector sec
static void old_post(uint32_t sec, const char *name, const uint8_t *d, uint32_t n, uint32_t seq) {
    struct { file_header_t f; uint32_t type, seq, replaces, sectors, data_crc, id_crc, id_length, head_crc; } h;
    uint8_t page[256];
    memset(page, 0xFF, sizeof page);
    memset(&h, 0, sizeof h);
    h.f.magic = 0x5331324Cu; h.f.length = n; h.f.captions = info_of(d, n).captions;
    strncpy(h.f.name, name, FILE_NAME_MAX);
    h.type = 1; h.seq = seq; h.sectors = (256u + n + 4095u) / 4096u;
    h.data_crc = h.id_crc = file_crc32(0, d, n); h.id_length = n;
    h.head_crc = file_crc32(0, (const uint8_t *)&h, offsetof(__typeof__(h), head_crc));
    memcpy(page, &h, sizeof h);
    uint8_t *at = sim_flash + STORE_START + sec * 4096u;
    memset(at, 0xFF, h.sectors * 4096u);
    memcpy(at, page, 256);
    memcpy(at + 256, d, n);
}

static void scenario(const char *name, int (*op)(void), state_ok_t ok, state_ok_t done, const char *known_cut) {
    op_fn = op;
    int bad = 0, total = 0, back = 0;
    for (long k = 0; run(k, false); k++) {
        total++;
        restart();
        if (!ok()) bad++;
        else if (!nothing_returns()) back++;
    }
    char n[96];
    snprintf(n, sizeof n, "%s, power cut", name);
    check(n, bad, total, known_cut);
    snprintf(n, sizeof n, "%s, power cut, then all deleted: nothing comes back", name);
    check(n, back, total, NULL);
    // the same steps failing instead: the answer must tell the truth, and nothing half-written may look valid
    int fbad = 0, ftotal = 0, next_bad = 0;
    for (long k = 0; k < total; k++) {
        run(k, true); ftotal++;
        bool said_done = op_ret == 0;
        // the next writes in the same run (without a restart) must not harm anything either
        bool next = file_save(file_free(), "c.srt", data_b + 999, 33000, &info) == 0 && file_is("c.srt", data_b + 999, 33000);
        restart();
        next = next && file_is("c.srt", data_b + 999, 33000);
        int c = named("c.srt");
        if (c >= 0) file_erase(c);
        restart();
        if (said_done ? !done() : !ok()) fbad++;
        else if (!next || !nothing_returns()) next_bad++;
    }
    snprintf(n, sizeof n, "%s, flash step fails", name);
    check(n, fbad, ftotal, known_cut);
    snprintf(n, sizeof n, "%s, flash step fails, then more writes and all deleted", name);
    check(n, next_bad, ftotal, NULL);
}

static void setup_a(bool with_fp) {
    memset(sim_flash, 0xFF, SIM_FLASH_SIZE);
    restart();
    if (file_save(file_free(), "z.srt", data_b + 5000, 40000, &info) || file_save(file_free(), "a.srt", data_a, 25000, &info) ||
        (with_fp && fp_save(named("a.srt"), fp_t_a, fp_s_a, FPA_N, 1, starts_a))) {
        printf("FAIL  setup\n"); exit(1);
    }
    memcpy(before, sim_flash, SIM_FLASH_SIZE);
}

int main(void) {
    make(data_a, sizeof data_a, 11); make(data_b, sizeof data_b, 22);
    for (int i = 0; i < FPN; i++) { fp_t_a[i] = 1000u * (uint32_t)i + 7; fp_s_a[i] = (uint16_t)(i * 31); fp_t_b[i] = 1500u * (uint32_t)i + 3; fp_s_b[i] = (uint16_t)(i * 17 + 5); }
    // the new captions lie between the saved ones (0.5 s after each of the first 1200, another checksum), so the merge
    // takes from both lists in turn; the expected result is merged here by hand
    for (int i = 0; i < FP_NEW; i++) { fp_t_new[i] = 1000u * (uint32_t)i + 507; fp_s_new[i] = (uint16_t)(i * 31 + 7); }
    for (int i = 0, a = 0, b = 0; i < FPN; i++) {
        bool from_a = a < FPA_N && (b >= FP_NEW || fp_t_a[a] <= fp_t_new[b]);
        fp_t_m[i] = from_a ? fp_t_a[a] : fp_t_new[b]; fp_s_m[i] = from_a ? fp_s_a[a++] : fp_s_new[b++];
    }
    files_allow_writes();

    // ---- power cuts ----
    setup_a(false);
    scenario("file_save, a new file", op_save_new, ok_save_new, done_save_new, NULL);
    scenario("file_save over a file", op_replace, ok_replace, done_replace, NULL);
    scenario("file_rename", op_rename, ok_rename, done_rename, NULL);
    setup_a(true);
    if (fp_state() != 1) { printf("FAIL  setup fp state\n"); return 1; }
    scenario("file_erase (Delete)", op_delete, ok_delete, done_delete, NULL);
    scenario("file_fp_save over a fingerprint", op_fp_save, ok_fp, done_fp, NULL);
    scenario("file_fp_save with the end of a done side", op_fp_ends, ok_fp, done_fp_ends, NULL);
    scenario("Magic Sync's save: 3800 saved + 1200 new merged into 5000", op_fp_merge, ok_fp_merge, done_fp_merge, NULL);
    scenario("file_fp_erase (Clear)", op_fp_erase, ok_fp_erase, done_fp_erase, NULL);
    // file_fp_import (a whole block at once) is gone; the package's block as it arrives is tested below

    // ---- The saved fingerprint replaced by something else (a package for another file with the same content):
    //      Magic Sync's new captions that the new post already holds are dropped, so nothing is saved twice ----
    setup_a(true);
    {
        int slot = named("a.srt");
        const uint32_t *t; const uint16_t *s;
        int n = file_fp(slot, &t, &s);
        magic_fp_load(t, s, n);
        for (int i = 0; i < 10; i++) magic_fp_add(fp_t_new[i], fp_s_new[i]);
        static uint32_t t2[FPA_N + 5]; static uint16_t s2[FPA_N + 5];   // the old list and the first 5 new ones, merged
        for (int i = 0, a = 0, b = 0; i < FPA_N + 5; i++) {
            bool from_a = a < FPA_N && (b >= 5 || fp_t_a[a] <= fp_t_new[b]);
            t2[i] = from_a ? fp_t_a[a] : fp_t_new[b]; s2[i] = from_a ? fp_s_a[a++] : fp_s_new[b++];
        }
        bool saved = fp_save(slot, t2, s2, FPA_N + 5, 1, starts_a) == 0;   // the old post is erased now
        n = file_fp(slot, &t, &s);
        int dropped = magic_fp_rebase(t, s, n);
        int k5 = 0; uint32_t kt; uint16_t ks;
        for (int k = 0; k < magic_fp_count(); k++) { magic_fp_item(k, &kt, &ks); if (kt % 1000u == 507u) k5++; }
        expect("A replaced saved fingerprint: new captions it already has are dropped, the rest stay", saved && dropped == 5 &&
               magic_fp_new_count() == 5 && magic_fp_count() == FPA_N + 10 && k5 == 10);
    }

    // ---- the ends of done sides: after the block, or after the side number; not in a package ----
    setup_a(true);
    {
        int slot = named("a.srt");
        file_fp_arrays_t a = { fp_t_a, fp_s_a };
        const uint8_t *p;
        static const file_side_t none[2] = { { 1300, 3239000, -1 }, { 40, 3300000, -1 } };
        bool ok = true; uint32_t length[2];
        for (int nr = 0; nr <= 2; nr += 2) {         // the largest fingerprint: both records fit
            ok = ok && file_fp_save(slot, file_fp_arrays, &a, FPN, 2, starts_b, 1.0, none, starts_b[0], nr) == 0 && ends_are(slot, none, nr);
            length[0] = file_fp_block(slot, &p);
            ok = ok && file_fp_save(slot, file_fp_arrays, &a, FPN, 2, starts_b, 1.0, sides_b, starts_b[0], nr) == 0 && ends_are(slot, sides_b, nr);
            length[1] = file_fp_block(slot, &p);
            ok = ok && length[0] == length[1];
            restart();
            ok = ok && ends_are(slot, sides_b, nr);
        }
        expect("The end of a done side is saved, with and without a side number, and is not in the package's block", ok);
    }

    // ---- a damaged post is not shown ----
    setup_a(true);
    {   // flip one byte in the middle of a.srt's text: after a restart a.srt is gone, z.srt is still there
        const uint8_t *p = file_data(named("a.srt")) + 12345;
        sim_flash[p - sim_flash] ^= 0x20;
        restart();
        expect("A damaged file is not listed after a restart", named("a.srt") < 0 && z_ok());
    }

    // ---- the format before B is not read ----
    memset(sim_flash, 0xFF, SIM_FLASH_SIZE);
    {   // an SRT1 slot header and text at the old slot 0 (0x300000)
        uint32_t h[3] = { 0x31545253u, 1000, 10 };
        memcpy(sim_flash + 0x300000, h, sizeof h);
        memcpy(sim_flash + 0x300000 + 256, data_a, 1000);
        restart();
        expect("Files in the format before B are not read", file_count() == 0 && file_used() == 0);
    }

    // ---- the fingerprint follows the file's content ----
    setup_a(true);
    file_rename(named("a.srt"), "b.srt"); file_rename(named("b.srt"), "a.srt");
    restart();
    bool kept_rename = fp_state() == 1;
    file_save(named("a.srt"), "a.srt", data_a, 25000, &info);      // the same content again
    restart();
    bool kept_same = fp_state() == 1;
    file_save(file_free(), "copy.srt", data_a, 25000, &info);      // a second file with the same content
    file_erase(named("copy.srt"));  // deleting it keeps a.srt's fingerprint
    restart();
    bool kept_copy = fp_state() == 1;
    file_save(named("a.srt"), "a.srt", data_b, 25000, &info);      // other content: the fingerprint goes
    restart();
    bool gone_other = fp_state() == 0;
    file_save(named("a.srt"), "a.srt", data_a, 25000, &info);      // and does not come back with the old content
    restart();
    bool not_back = fp_state() == 0;
    expect("Fingerprint kept by Rename, by the same file again, and when a copy is deleted", kept_rename && kept_same && kept_copy);
    expect("Fingerprint gone when the file gets other content, and it does not come back", gone_other && not_back);

    // ---- space is kept for the fingerprints ----
    memset(sim_flash, 0xFF, SIM_FLASH_SIZE);
    restart();
    int n = 0, refused = 0;
    char name[32];
    for (int i = 0; i < FILE_SLOTS; i++) {             // SRT files of 90-120 kB and logs until the store is full
        uint32_t len = 90000u + (uint32_t)(i * 7919) % 30000u;
        snprintf(name, sizeof name, i % 4 == 3 ? "log-%d.txt" : "film-%d.srt", i);
        int r = file_save(file_free(), name, data_a + i * 7, len, &info);
        if (r == -3) { refused++; if (refused > 3) break; continue; }
        if (r) { printf("FAIL  space: write error %d\n", r); failures++; break; }
        n++;
        if (i % 5 == 4) { file_erase(named(name)); n--; }   // holes between the files
    }
    // then small logs until not even 1 kB fits: only the kept space is left
    static const uint32_t small[] = { 60000, 30000, 15000, 8000, 4000, 1000 };
    for (int k = 0, m = 0; k < 6; k++)
        while (file_free() >= 0) {
            snprintf(name, sizeof name, "small-%d.txt", m++);
            if (file_save(file_free(), name, data_b, small[k], &info)) break;
        }
    int fp_bad = 0;
    // a log with a fingerprint (a package whose .srt was cut from a long name) must not take the spare
    for (int i = 0; i < FILE_SLOTS; i++)
        if (file_header(i) && file_is_log(i)) { fp_save(i, fp_t_a, fp_s_a, FPN, 1, starts_a); break; }
    for (int i = 0; i < FILE_SLOTS; i++)
        if (file_header(i) && !file_is_log(i) && fp_save(i, fp_t_a, fp_s_a, FPN, 1, starts_a)) fp_bad++;
    for (int i = 0; i < FILE_SLOTS; i++)               // and every one saved once more (beside the old one)
        if (file_header(i) && !file_is_log(i) && fp_save(i, fp_t_b, fp_s_b, FPN, 2, starts_b)) fp_bad++;
    printf("      (space: %d files, %lu of %lu kB used, %lu kB free; refused %d)\n", n, (unsigned long)(file_used() / 1024),
           (unsigned long)(file_total() / 1024), (unsigned long)(file_free_bytes() / 1024), refused);
    expect("A full store still has space for every file's 5000-caption fingerprint, also beside the old one", refused > 0 && fp_bad == 0);
    restart();
    int whole = 0;
    for (int i = 0; i < FILE_SLOTS; i++) if (file_header(i) && !file_is_log(i)) {
        const uint32_t *t; const uint16_t *s;
        if (file_fp(i, &t, &s) == FPN && !memcmp(t, fp_t_b, FPN * 4) && !memcmp(s, fp_s_b, FPN * 2)) whole++;
    }
    int srt = 0; for (int i = 0; i < FILE_SLOTS; i++) if (file_header(i) && !file_is_log(i)) srt++;
    expect("After a restart every file has its newest fingerprint", whole == srt && srt > 0);

    // ---- Uploads straight into flash, and the start times saved with an SRT file ----
    srt_a_n = make_srt(srt_a, sizeof srt_a, 400, 3, false);
    srt_b_n = make_srt(srt_b, sizeof srt_b, 300, 5, true);          // slightly out of time order
    setup_srt(true);
    if (!sa_old() || fp_state() != 1) { printf("FAIL  setup srt state\n"); failures++; }
    scenario("Upload of a new file (straight into flash)", op_up_new, ok_up_new, done_up_new, NULL);
    scenario("Upload over a file with a fingerprint", op_up_replace, ok_up_replace, done_up_replace, NULL);
    scenario("Rename of an SRT file (its start times made anew)", op_up_rename, ok_up_rename, done_up_rename, NULL);
    // a package's fingerprint block as it arrives, for a.srt
    memcpy(sim_flash, before, SIM_FLASH_SIZE); restart();
    op_fp_save();
    { const uint8_t *blk; block_b_n = file_fp_block(named("a.srt"), &blk); memcpy(block_b, blk, block_b_n); }
    setup_srt(true);
    scenario("A package's Magic Sync data as it arrives (.l21)", op_up_import, ok_up_import, done_fp, NULL);
    {   // a block for another version of the file, and a damaged one: refused, the fingerprint as it was
        setup_srt(true);
        int r5 = import_stream(named("z.srt"), block_b, block_b_n);
        block_b[0] ^= 1;
        int r4 = import_stream(named("a.srt"), block_b, block_b_n);
        block_b[0] ^= 1;
        restart();
        expect("A package's Magic Sync data for another file or damaged is refused, nothing changes", r5 == -5 && r4 == -4 && fp_state() == 1 && sa_old());
    }
    // a file from 0.13.91-0.13.92 gets its start times, its fingerprint kept
    memset(sim_flash, 0xFF, SIM_FLASH_SIZE); restart();
    old_post(0, "z.srt", data_b + 5000, 40000, 1);
    old_post(20, "a.srt", srt_a, srt_a_n, 2);
    restart();
    {
        const uint32_t *t; uint32_t f0 = 0, f1 = 0;
        srt_info_t ia = info_of(srt_a, srt_a_n);
        bool read = file_is("a.srt", srt_a, srt_a_n) && file_index(named("a.srt"), &t) == 0 &&
                    file_srt_times(named("a.srt"), &f0, &f1) && f0 == ia.first_ms && f1 == ia.last_ms && z_ok();
        expect("A file saved before 0.13.93 is read (without start times)", read);
    }
    fp_save(named("a.srt"), fp_t_a, fp_s_a, FPA_N, 1, starts_a);
    memcpy(before, sim_flash, SIM_FLASH_SIZE);
    scenario("A file from before 0.13.93 gets its start times", op_upgrade, ok_upgrade, done_upgrade, NULL);
    memcpy(sim_flash, before, SIM_FLASH_SIZE); restart();
    {
        int steps = 0;
        while (files_upgrade_step()) steps++;
        uint32_t f0 = 0, f1 = 0;
        srt_info_t ia = info_of(srt_a, srt_a_n);
        restart();
        bool z_same = file_is("z.srt", data_b + 5000, 40000);           // made-up text: no start times, but rewritten
        expect("Every file from before 0.13.93 is done once, then nothing more", steps == 2 && !files_upgrade_step() && sa_old() &&
               fp_state() == 1 && file_srt_times(named("a.srt"), &f0, &f1) && f0 == ia.first_ms && f1 == ia.last_ms && z_same);
    }

    {   // a broken-off upload leaves nothing, and gives its space back; other writes go on beside an upload
        setup_srt(true);
        uint32_t free0 = file_free_bytes();
        int r = file_upload_begin(srt_b_n, "b.srt");
        file_upload_put(srt_b, 9000);
        bool held = file_free_bytes() < free0;
        file_upload_cancel();
        restart();
        bool gone = named("b.srt") < 0 && file_free_bytes() == free0 && file_count() == 2;
        expect("A broken-off upload leaves nothing and gives its space back", r == 0 && held && gone);
        // while an upload arrives: a log is saved, a fingerprint saved, a file renamed and one deleted
        r = file_upload_begin(srt_b_n, "b.srt");
        file_upload_put(srt_b, 30000 < srt_b_n ? 30000 : srt_b_n / 2);
        int w1 = file_save(file_free(), "log.txt", data_a, 60000, &info);
        int w2 = fp_save(named("a.srt"), fp_t_b, fp_s_b, 900, 2, starts_b);
        int w3 = file_rename(named("z.srt"), "y.srt");
        uint32_t o = 30000 < srt_b_n ? 30000 : srt_b_n / 2;
        for (; o < srt_b_n; o += 1000) file_upload_put(srt_b + o, srt_b_n - o < 1000 ? srt_b_n - o : 1000);
        srt_info_t ib; int slot;
        int r2 = file_upload_end("b.srt", false, &ib, &slot);
        int w4 = file_erase(named("log.txt"));
        restart();
        expect("Saving, renaming and deleting while an upload arrives: all of it whole", r == 0 && !w1 && !w2 && !w3 && !r2 && !w4 &&
               srt_is("b.srt", srt_b, srt_b_n) && sa_old() && fp_state() == 2 && file_is("y.srt", data_b + 5000, 40000) &&
               named("log.txt") < 0 && file_count() == 3);
        // only one upload at a time; an empty or too large one is refused before anything is written
        int busy = (file_upload_begin(1000, "c.srt"), file_upload_begin(1000, "d.srt"));
        file_upload_cancel();
        expect("One upload at a time; empty or over 256 kB refused", busy == -6 && file_upload_begin(0, "e.srt") == -4 &&
               file_upload_begin(FILE_MAX + 1, "e.srt") == -4 && !file_upload_open());
        // not an SRT file, and a name that exists: nothing saved
        int not_srt = upload("x.srt", data_a, 5000, false), exists = upload("a.srt", srt_b, srt_b_n, false);
        restart();
        expect("An upload that is not an SRT file, or whose name exists, saves nothing", not_srt == -1 && exists == -4 &&
               named("x.srt") < 0 && sa_old() && file_count() == 3);
    }
    {   // a 256 kB film (about 3700 captions): saved whole with all its start times; the store full: refused
        memset(sim_flash, 0xFF, SIM_FLASH_SIZE); restart();
        srt_big_n = make_srt(srt_big, FILE_MAX, 5000, 9, false);
        int r = upload("big.srt", srt_big, srt_big_n, false);
        restart();
        const uint32_t *t;
        int n = file_index(named("big.srt"), &t);
        uint32_t f0, f1;
        srt_info_t ib = info_of(srt_big, srt_big_n);
        printf("      (256 kB file: %lu bytes, %lu captions, %d start times)\n", (unsigned long)srt_big_n, (unsigned long)ib.captions, n);
        expect("A 256 kB SRT file is uploaded whole with all its start times", r == 0 && srt_is("big.srt", srt_big, srt_big_n) &&
               srt_big_n > FILE_MAX - 100 && n == (int)ib.captions && file_srt_times(named("big.srt"), &f0, &f1) && f1 == ib.last_ms);
        int k = 0, full = 0;
        char name[32];
        while (k < 40) {
            snprintf(name, sizeof name, "f%d.srt", k++);
            int u = upload(name, srt_big, srt_big_n, false);
            if (u == -3) { full = 1; break; }
            if (u) break;
        }
        int fits = 0;
        for (int i = 0; i < FILE_SLOTS; i++) if (file_header(i) && !file_is_log(i) && !fp_save(i, fp_t_a, fp_s_a, FPN, 1, starts_a)) fits++;
        expect("A full store refuses an upload before writing, and every file still gets its fingerprint",
               full && fits == file_count() && file_count() == k);
    }
    {   // Rename when only the runs kept for fingerprints and the spare are left beside the file's new copy (
        // the renamed file's own content must not count as new, or Rename is refused in a store that has room for it)
        memset(sim_flash, 0xFF, SIM_FLASH_SIZE); restart();
        int r0 = upload("a.srt", srt_a, srt_a_n, false);
        uint32_t keep = 2u * 8u;                           // a.srt's fingerprint run and the spare, in sectors
        uint32_t a_sec = 384u - (file_free_bytes() / 4096u + keep);
        uint32_t fill = 384u - a_sec - (a_sec + keep), k = 0;
        int rl = 0;
        char name[32];
        while (fill && !rl) {                              // logs (no fingerprint) up to the space left
            uint32_t n = fill > 64u ? 64u : fill;
            snprintf(name, sizeof name, "log%lu.txt", (unsigned long)k++);
            rl = file_save(file_free(), name, srt_big, n * 4096u - FILE_HEADER, &info);
            fill -= n;
        }
        bool exact = file_free_bytes() == a_sec * 4096u;
        int rr = file_rename(named("a.srt"), "renamed.srt");
        restart();
        expect("Rename works when the free space is just the file's size beside the kept runs",
               r0 == 0 && rl == 0 && exact && rr == 0 && srt_is("renamed.srt", srt_a, srt_a_n) && named("a.srt") < 0);
    }
    // ---- Logs make room by deleting the oldest logs; a running log or recording keeps its space ----
    {   // the oldest logs go first, only as many as needed; the log's own parts, SRT files and fingerprints never
        memset(sim_flash, 0xFF, SIM_FLASH_SIZE); restart();
        int r0 = upload("keep.srt", srt_a, srt_a_n, false);
        char name[32];
        int logs = 0;
        while (logs < 20 && file_room(BUFFER_MAX, false)) {
            snprintf(name, sizeof name, "line21-log-%02d.txt", logs++);
            if (file_save(file_free(), name, srt_big, 120000, &info)) break;
        }
        uint32_t before = file_seq_now();
        int rm = file_save(file_free(), "mine.txt", srt_big, 120000, &info);   // a part of the running log: kept
        bool full = !file_room(BUFFER_MAX, false);
        bool made = file_make_room(BUFFER_MAX, false, before);
        restart();
        int gone = 0;
        for (int i = 0; i < logs; i++) { snprintf(name, sizeof name, "line21-log-%02d.txt", i); if (named(name) < 0) gone++; }
        bool oldest_first = true;
        for (int i = 0; i < gone; i++) { snprintf(name, sizeof name, "line21-log-%02d.txt", i); if (named(name) >= 0) oldest_first = false; }
        expect("Make room: the oldest logs are deleted, only as many as needed, and the log's own part, SRT files and fingerprints stay",
               r0 == 0 && rm == 0 && logs >= 3 && full && made && gone >= 1 && gone <= 2 && oldest_first && file_room(BUFFER_MAX, false) &&
               file_is("mine.txt", srt_big, 120000) && srt_is("keep.srt", srt_a, srt_a_n));
        // nothing that may be deleted: false, and nothing is deleted
        while (file_room(60000, false)) {
            snprintf(name, sizeof name, "late%02d.txt", logs++);
            if (file_save(file_free(), name, srt_big, 60000, &info)) break;
        }
        int count = file_count();
        bool none = !file_room(BUFFER_MAX, false) && !file_make_room(BUFFER_MAX, false, 1);   // every log is "its own" here
        expect("Make room refuses when only the log's own parts, SRT files and fingerprints are left, and deletes nothing",
               none && file_count() == count);
    }
    {   // logs that would not make enough room are kept; a renamed file (not line21-log-….txt) is never a candidate
        memset(sim_flash, 0xFF, SIM_FLASH_SIZE); restart();
        char name[32];
        int k = 0;
        int r1 = file_save(file_free(), "line21-log-small.txt", srt_big, 8000, &info);
        int r2 = file_save(file_free(), "my notes.txt", srt_big, 120000, &info);
        while (k < 40) {                               // SRT files until a log no longer fits
            snprintf(name, sizeof name, "s%d.srt", k++);
            if (!file_room(BUFFER_MAX, false)) break;
            if (upload(name, srt_big, 90000, false)) break;
        }
        int count = file_count();
        bool kept = !file_make_room(BUFFER_MAX, false, file_seq_now()) && file_count() == count &&
                    file_is("line21-log-small.txt", srt_big, 8000) && file_is("my notes.txt", srt_big, 120000);
        expect("Make room deletes nothing when the logs it may delete are not enough, and never a renamed file", r1 == 0 && r2 == 0 && kept);
    }
    for (int rec = 0; rec < 2; rec++) {   // a running log (rec 0) or recording (rec 1): uploads leave its space, so it is saved
        memset(sim_flash, 0xFF, SIM_FLASH_SIZE); restart();
        int r0 = upload("a.srt", srt_a, srt_a_n, false);
        uint32_t free0 = file_free_bytes();
        file_keep(BUFFER_MAX, rec == 1);
        uint32_t free1 = file_free_bytes();
        char name[32];
        int k = 0, refused = 0;
        while (k < 40) {
            snprintf(name, sizeof name, "u%d.srt", k++);
            int u = upload(name, srt_big, 90000, false);
            if (u == -3) { refused = 1; break; }
            if (u) break;
        }
        file_keep(0, rec == 1);
        uint32_t n = rec ? make_srt(srt_b, BUFFER_MAX, 5000, 5, false) : BUFFER_MAX;
        srt_info_t ri = info_of(srt_b, n);
        int saved = file_save(file_free(), rec ? "cc-rec.srt" : "log.txt", rec ? srt_b : srt_big, n, rec ? &ri : &info);
        int fits = 0;
        for (int i = 0; i < FILE_SLOTS; i++) if (file_header(i) && !file_is_log(i) && !fp_save(i, fp_t_a, fp_s_a, FPN, 1, starts_a)) fits++;
        restart();
        expect(rec ? "A recording keeps its space while uploads fill the store: it is saved, and every file still gets its fingerprint"
                   : "A log keeps its space while uploads fill the store: its part is saved, and every file still gets its fingerprint",
               r0 == 0 && refused && saved == 0 && fits == file_count() - (rec ? 0 : 1) && free1 < free0 &&
               (rec ? srt_is("cc-rec.srt", srt_b, n) : file_is("log.txt", srt_big, BUFFER_MAX)));
    }
    {   // the shared buffer has one user at a time; an upload needs none, but a firmware update waits for both
        memset(sim_flash, 0xFF, SIM_FLASH_SIZE); restart();
        bool log = buffer_take(BUFFER_DISC_LOG), rec = buffer_take(BUFFER_RECORDING), fw = buffer_take(BUFFER_FIRMWARE);
        bool busy = file_writing();
        int up = file_upload_begin(5000, "x.srt");
        file_upload_cancel();
        buffer_give(BUFFER_RECORDING);
        bool still = buffer_owner == BUFFER_DISC_LOG;
        buffer_give(BUFFER_DISC_LOG);
        bool free_now = !file_writing();
        int up2 = file_upload_begin(5000, "x.srt");
        bool up_busy = file_writing();
        file_upload_cancel();
        bool fw2 = !file_writing() && buffer_take(BUFFER_FIRMWARE), log2 = buffer_take(BUFFER_DISC_LOG);
        buffer_give(BUFFER_FIRMWARE);
        expect("Conflicts: the first user gets the buffer, an upload runs beside a log, a firmware update waits for both",
               log && !rec && !fw && busy && up == 0 && still && free_now && up2 == 0 && up_busy && fw2 && !log2 &&
               buffer_owner == BUFFER_FREE);
    }
    {   // the start times are the same as before 0.13.93; a caption out of time order by more than MAGIC_SRT_WIN is left out
        static uint8_t d[20000], e[20000];
        uint32_t n = make_srt(d, sizeof d, 200, 1, true);
        uint32_t t[300];
        int got = magic_load_srt_into(d, n, t, 300), ref = ref_times(d, n, ref_t, 300);
        bool same = got == ref && !memcmp(t, ref_t, (size_t)got * 4u);
        const uint8_t *second = (const uint8_t *)strstr((const char *)d, "\r\n\r\n2\r\n") + 4;   // the first caption moved to the end
        uint32_t first_n = (uint32_t)(second - d);
        memcpy(e, second, n - first_n); memcpy(e + n - first_n, d, first_n);
        magic_times_t g; magic_times_begin(&g, e, n);
        int k = 0; uint32_t v; while (magic_times_next(&g, &v)) k++;
        expect("Magic Sync's start times as before 0.13.93; one far out of order is left out and counted", same && k == ref - 1 && g.late == 1);
    }
    // ---- an old post that could not be erased is not written over ----
    setup_a(false);
    restart();
    sim_reset_counts();
    file_save(named("a.srt"), "a.srt", data_b, 30000, &info);       // count its flash steps: the last erases the old a
    long steps = sim_runs;
    memcpy(sim_flash, before, SIM_FLASH_SIZE); restart();
    sim_reset_counts(); sim_fail_at = steps - 1;
    int r1 = file_save(named("a.srt"), "a.srt", data_b, 30000, &info);   // the new a is saved, the old one stays (left over)
    sim_reset_counts(); sim_fail_at = 0;
    int r2 = file_save(file_free(), "b.srt", data_b + 77, 20000, &info);  // erasing the left-over fails too: refused
    sim_fail_at = -1;
    r2 = r2 == 0 ? -1 : file_save(file_free(), "b.srt", data_b + 77, 20000, &info);   // and the next try works
    int r3 = file_save(file_free(), "c.srt", data_b + 55, 20000, &info);
    restart();
    expect("While a left-over post cannot be erased nothing is written; then all is well", !r1 && !r2 && !r3 &&
           file_is("a.srt", data_b, 30000) && file_is("b.srt", data_b + 77, 20000) && file_is("c.srt", data_b + 55, 20000) &&
           file_is("z.srt", data_b + 5000, 40000) && file_count() == 4);

    printf("%s: %d failed, %d known faults still there\n", failures ? "FAILED" : "OK", failures, known_left);
    return failures != 0;
}
