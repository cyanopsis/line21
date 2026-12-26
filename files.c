// File slots in flash. See files.h.
#include <string.h>
#include <strings.h>
#include <time.h>
#include <stdio.h>
#include <stddef.h>
#include "pico/stdlib.h"
#include "pico/flash.h"
#include "hardware/flash.h"
#include "hardware/structs/qmi.h"
#include "files.h"
#include "magic.h"

#define STORE_MAGIC 0x5331324Cu  // "L21S": a post in the store
#define FP_MAGIC 0x4732314Cu  // "L21G" (with the offset at the start of the side; "L21F" no longer applies)
#define FP_MAGIC_H 0x4832314Cu // "L21H": like L21G, with the file's rate (millionths) right after the header
#define FP_MAGIC_I 0x4932314Cu // "L21I": like L21H, with statistics per side start after the rate
#define FP_MAGIC_N 0x4E32314Cu // "L21N": the side number, a record of its own right after the block (see fp_num_t)
#define FP_MAGIC_D 0x4432314Cu // "L21D": the ends of done sides, a record after the block and the side number (see fp_ends_t)

uint8_t shared_buffer[BUFFER_MAX] __attribute__((aligned(4)));   // also the bootrom's work area for the buy
int buffer_owner = BUFFER_FREE;
volatile uint32_t file_version = 1;
volatile uint32_t file_fp_version = 1;    // counts up when a fingerprint post is written, dropped or erased

_Static_assert(SETTINGS_COPY_A == 0x27E000u && STORE_START == 0x280000u && STORE_SECTORS == 384u, "the flash layout moved");
_Static_assert(FLASH_SECTOR_SIZE == 0x1000u && FLASH_PAGE_SIZE == FILE_HEADER, "a post's header is one page");

uint32_t file_crc32(uint32_t crc, const uint8_t *p, uint32_t n) {
    static const uint32_t t[16] = {    // four bits at a time: 64 bytes of table instead of 1 kB
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C };
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ t[crc & 15];
        crc = (crc >> 4) ^ t[crc & 15];
    }
    return ~crc;
}

// ---- The store ----
// A post: its header in the first page of its first sector, its data right after (from FILE_HEADER on), in sequence.
enum { POST_FILE = 1, POST_FP = 2 };
#define FP_SECTORS 8u          // a fingerprint post always takes 8 sectors (32 kB), the space kept for it (see room)
#define FP_BLOCK_MAX FILE_FP_SLOT
_Static_assert(FILE_FP_SLOT == FP_SECTORS * 0x1000u - FILE_HEADER, "a fingerprint block fills its post at most");
typedef struct {
    file_header_t f;           // magic STORE_MAGIC; length = the data's length; a fingerprint has no name
    uint32_t type;             // POST_FILE or POST_FP
    uint32_t seq;              // counts up with every post written: the higher one wins
    uint32_t replaces;         // the seq of the post this one replaces (0 = none): that one is erased at the next start
    uint32_t sectors;          // the run's length
    uint32_t data_crc;         // CRC-32 of the data
    uint32_t id_crc, id_length;// the file's identity: a file's own data_crc and length; a fingerprint's file
    uint32_t head_crc;         // CRC-32 of everything before it
} post_t;
_Static_assert(sizeof(post_t) <= FILE_HEADER, "a post's header must fit in a page");
// More header fields right after post_t, with a CRC of their own, so that posts
// without them (0xFF there) can be read too. An SRT file's start times for Magic Sync lie after its data, from the next
// page on: written when the file is saved, read where they lie (no copy in RAM).
#define EXT_MAGIC 0x5831324Cu  // "L21X"
typedef struct {
    uint32_t magic;            // EXT_MAGIC; none (0xFFFFFFFF) in a post without these fields
    uint32_t index_n;          // start times after the data (0 = none: not an SRT file)
    uint32_t index_crc;        // CRC-32 of the start times
    uint32_t first_ms, last_ms;// the first caption's start and the last one's end (srt_check), so that nothing reads the file for them
    uint32_t ext_crc;          // CRC-32 of the fields before it
} post_ext_t;
typedef struct { post_t p; post_ext_t x; } head_t;
_Static_assert(sizeof(head_t) <= FILE_HEADER && offsetof(head_t, x) == sizeof(post_t), "the header's fields must fit in a page");

// Where the posts are: (first sector << 16) | sectors, 0 = none. One 32-bit word, so that core 0 never sees half of it.
static volatile uint32_t file_loc[FILE_SLOTS];
static uint32_t fp_loc[FILE_SLOTS];        // the fingerprint posts (at most one per file content)
static uint32_t dead[32];                  // posts that are replaced or left over: erased before the next write, and
static int n_dead;                         // their sectors count as used until then
static bool dead_lost;                     // more than fit in dead[]: no writing until the next start finds them again
static uint32_t next_seq = 1;
static uint32_t keep_n, keep_runs;          // kept for a running log or recording (see place)
static bool writable;

// A post being written keeps its run of sectors (see wr_open)
typedef struct {
    bool open, failed;
    uint32_t sec, n;           // the run kept for it
    uint32_t off;              // bytes given so far, after the header page
    uint32_t erased;           // sectors erased from sec on
    uint8_t page[FLASH_PAGE_SIZE];   // the page on its way to flash (flash_range_program reads it from RAM)
} writer_t;
static writer_t w_sync, w_up;
static struct { uint32_t length, got, crc; bool srt; } up;   // the upload in w_up
static uint8_t upgrade_failed[(FILE_SLOTS + 7) / 8];   // files_upgrade_step: tried and failed, tried again after a restart

static inline uint32_t loc_sec(uint32_t loc) { return loc >> 16; }
static inline uint32_t loc_n(uint32_t loc) { return loc & 0xFFFFu; }
static inline uint32_t sec_offset(uint32_t sec) { return STORE_START + sec * FLASH_SECTOR_SIZE; }
static const post_t *post_of(uint32_t loc) { return (const post_t *)(FLASH_DATA_BASE + sec_offset(loc_sec(loc))); }
static uint32_t sectors_for(uint32_t length) { return (FILE_HEADER + length + FLASH_SECTOR_SIZE - 1) / FLASH_SECTOR_SIZE; }
static uint32_t page_up(uint32_t n) { return (n + FLASH_PAGE_SIZE - 1) / FLASH_PAGE_SIZE * FLASH_PAGE_SIZE; }
static const post_ext_t *ext_of(const post_t *p) {          // NULL for a post without the extra fields
    const post_ext_t *x = &((const head_t *)p)->x;
    return x->magic == EXT_MAGIC ? x : NULL;
}
// The bytes after the header: the data and, for an SRT file, its start times from the next page on
static uint32_t span_of(const post_t *p) {
    const post_ext_t *x = ext_of(p);
    return x && x->index_n ? page_up(p->f.length) + 4u * x->index_n : p->f.length;
}
// The most start times an SRT file of this length can need (a caption takes at least 30 bytes: number, time line, text)
static uint32_t index_room(uint32_t length) { uint32_t n = length / 30u + 1u; return n < MAGIC_SRT_MAX ? n : MAGIC_SRT_MAX; }
static bool name_is_srt(const char *name) {
    size_t n = strnlen(name, FILE_NAME_MAX + 1);
    return n >= 4 && !strncasecmp(name + n - 4, ".srt", 4);
}

static int clean(void);
// More left-over posts than dead[] holds (only after very many interrupted writes): erased a list at a time, the
// store read again after each, until they all fit. Only while no one uses the shared buffer (files_init borrows it).
void files_allow_writes(void) {
    writable = true;
    for (int round = 0; dead_lost && round < 20 && buffer_owner == BUFFER_FREE; round++) {
        if (clean()) break;
        files_init();
    }
}
bool files_writable(void) { return writable; }

const file_header_t *file_header(int slot) {
    if (slot < 0 || slot >= FILE_SLOTS) return NULL;
    uint32_t loc = file_loc[slot];
    return loc ? &post_of(loc)->f : NULL;
}

const uint8_t *file_data(int slot) {
    uint32_t loc = slot >= 0 && slot < FILE_SLOTS ? file_loc[slot] : 0;
    return loc ? (const uint8_t *)post_of(loc) + FILE_HEADER : (const uint8_t *)shared_buffer;   // never read when empty
}

int file_find(const char *name) {
    for (int i = 0; i < FILE_SLOTS; i++) {
        const file_header_t *h = file_header(i);
        if (h && strncmp(h->name, name, sizeof h->name) == 0) return i;
    }
    return -1;
}

int file_free(void) {
    for (int i = 0; i < FILE_SLOTS; i++) if (!file_loc[i]) return i;
    return -1;
}

void flash_map_data(void) {
    // ATRANS1 = the virtual window 4-8 MB: base 0, size 4 MB (in 4 kB units) = the whole flash as it is stored. Nothing
    // has read this window before, so the cache (virtually addressed) holds nothing from it.
    qmi_hw->atrans[1] = (uint32_t)(PICO_FLASH_SIZE_BYTES / 4096u) << QMI_ATRANS1_SIZE_LSB;
}

int file_count(void) {
    int n = 0;
    for (int i = 0; i < FILE_SLOTS; i++) if (file_loc[i]) n++;
    return n;
}

// The flash operations run via flash_safe_execute, which pauses core 0 meanwhile.
// flash_run notes when the last operation ended. After a pause core 0 needs a few hundred ms to see the disc
// picture again (0.4 s measured after replacing a 110 kB file), so the clock ignores a lost picture for FLASH_GRACE_US.
#define FLASH_GRACE_US 1500000u
#define FLASH_CAUSE_US  300000u              // core 0 notes the lost picture when it resumes, right after the pause
static volatile uint64_t flash_last_us;

int flash_run(void (*cb)(void *), void *arg) {
    flash_last_us = time_us_64();
    int r = flash_safe_execute(cb, arg, 1000);
    flash_last_us = time_us_64();
    return r;
}

bool flash_caused(uint64_t t_changed) {
    uint64_t t = flash_last_us;
    return t != 0 && time_us_64() - t < FLASH_GRACE_US && (int64_t)(t_changed - t) <= (int64_t)FLASH_CAUSE_US;
}

typedef struct { uint32_t offset; const uint8_t *data; uint32_t length; } flash_job_t;

static void erase_cb(void *p) {
    flash_job_t *j = p;
    flash_range_erase(j->offset, j->length);
}

static void write_cb(void *p) {
    flash_job_t *j = p;
    flash_range_program(j->offset, j->data, j->length);
}

static int erase_area(uint32_t offset, uint32_t length) {
    // One sector (4 kB) at a time, so that core 0 is only paused for a short while at a time
    for (uint32_t o = 0; o < length; o += FLASH_SECTOR_SIZE) {
        flash_job_t j = { offset + o, NULL, FLASH_SECTOR_SIZE };
        if (flash_run(erase_cb, &j) != PICO_OK) return -2;
    }
    return 0;
}

static uint8_t page[FLASH_PAGE_SIZE];       // one page on its way to flash (flash_range_program reads it from RAM)

static int write_area(uint32_t offset, const uint8_t *data, uint32_t length) {
    for (uint32_t o = 0; o < length; o += FLASH_PAGE_SIZE) {
        uint32_t n = length - o < FLASH_PAGE_SIZE ? length - o : FLASH_PAGE_SIZE;
        memset(page, 0xFF, sizeof page);
        memcpy(page, data + o, n);
        flash_job_t j = { offset + o, page, FLASH_PAGE_SIZE };
        if (flash_run(write_cb, &j) != PICO_OK) return -2;
    }
    return 0;
}

// Only the firmware halves (OTA) use these: anything outside them is refused
static bool in_halves(uint32_t offset, uint32_t length) {
    return offset >= FW_PART_A_START && length <= 2u * FW_PART_SIZE && offset - FW_PART_A_START <= 2u * FW_PART_SIZE - length;
}

int flash_area_erase(uint32_t offset, uint32_t length) {
    length = (length + FLASH_SECTOR_SIZE - 1) / FLASH_SECTOR_SIZE * FLASH_SECTOR_SIZE;
    if (offset % FLASH_SECTOR_SIZE || !in_halves(offset, length)) return -2;
    return erase_area(offset, length);
}

int flash_area_write(uint32_t offset, const uint8_t *data, uint32_t length) {
    if (!in_halves(offset, length)) return -2;
    return write_area(offset, data, length);
}

// ---- Reading the store at startup ----
static bool head_ok(const post_t *p, uint32_t sec) {
    if (p->f.magic != STORE_MAGIC || file_crc32(0, (const uint8_t *)p, offsetof(post_t, head_crc)) != p->head_crc) return false;
    const post_ext_t *x = &((const head_t *)p)->x;
    if (x->magic == EXT_MAGIC) {
        if (file_crc32(0, (const uint8_t *)x, offsetof(post_ext_t, ext_crc)) != x->ext_crc) return false;
        if (x->index_n > MAGIC_SRT_MAX || (x->index_n && p->type != POST_FILE)) return false;
    } else if (x->magic != 0xFFFFFFFFu) return false;   // begun but not whole (a power cut while it was written)
    if (p->type == POST_FILE) { if (p->f.length > FILE_MAX || p->sectors != sectors_for(span_of(p))) return false; }
    else if (p->type == POST_FP) { if (p->f.length > FP_BLOCK_MAX || p->sectors != FP_SECTORS) return false; }
    else return false;
    if (p->type == POST_FILE && (p->id_crc != p->data_crc || p->id_length != p->f.length)) return false;
    return sec + p->sectors <= STORE_SECTORS;
}

// The data's CRC, and the start times' if there are any (d = the data, which follows the header in flash)
static bool data_ok_at(const post_t *p, const uint8_t *d) {
    if (file_crc32(0, d, p->f.length) != p->data_crc) return false;
    const post_ext_t *x = ext_of(p);
    return !x || !x->index_n || file_crc32(0, d + page_up(p->f.length), 4u * x->index_n) == x->index_crc;
}
static bool data_ok(const post_t *p) { return data_ok_at(p, (const uint8_t *)p + FILE_HEADER); }

static void dead_add(uint32_t loc) {
    if (n_dead < (int)(sizeof dead / sizeof dead[0])) { dead[n_dead++] = loc; return; }
    dead_lost = true;                          // its sectors would look free: a write could cover it partly
    printf("Storage: too many left-over posts to remember: no writing until they are erased\n");
}

static int fp_index(uint32_t id_crc, uint32_t id_length) {
    for (int i = 0; i < FILE_SLOTS; i++) {
        uint32_t l = fp_loc[i];
        if (l && post_of(l)->id_crc == id_crc && post_of(l)->id_length == id_length) return i;
    }
    return -1;
}

static bool id_used(uint32_t id_crc, uint32_t id_length, int except) {   // does a file (other than slot except) have it?
    for (int i = 0; i < FILE_SLOTS; i++) {
        uint32_t l = file_loc[i];
        if (i != except && l && post_of(l)->data_crc == id_crc && post_of(l)->f.length == id_length) return true;
    }
    return false;
}

// Is a the loser against b (both valid and about the same thing)? The one with the higher seq wins.
static bool older(uint32_t a, uint32_t b) { return (int32_t)(post_of(a)->seq - post_of(b)->seq) < 0; }

void files_init(void) {
    uint64_t t0 = time_us_64();
    memset((void *)file_loc, 0, sizeof file_loc);
    memset(fp_loc, 0, sizeof fp_loc);
    n_dead = 0;
    dead_lost = false;
    w_sync.open = w_up.open = false;               // nothing is being written (the tests start again this way)
    keep_n = keep_runs = 0;                        // no log or recording runs after a start
    memset(upgrade_failed, 0, sizeof upgrade_failed);
    file_fp_version++;
    // 1. Every post whose header and data are whole (the shared buffer is free at startup: the list of what was found)
    uint32_t *found = (uint32_t *)shared_buffer;
    int n = 0, bad = 0;
    uint32_t bytes = 0, top = 0;
    for (uint32_t s = 0; s < STORE_SECTORS; ) {
        const post_t *p = (const post_t *)(FLASH_DATA_BASE + sec_offset(s));
        if (head_ok(p, s)) {
            if (data_ok(p)) {
                found[n++] = s << 16 | p->sectors;
                bytes += p->f.length;
                if (!top || (int32_t)(p->seq - top) > 0) top = p->seq;
                s += p->sectors;
                continue;
            }
            bad++;                                     // a header whose data is not whole: a damaged post, ignored
        }
        s++;
    }
    next_seq = top + 1;
    if (!next_seq) next_seq = 1;
    // 2. What another post replaces is left over. So is the older of two files with the same name, or of two
    //    fingerprints for the same content.
    for (int i = 0; i < n; i++) {
        if (!found[i]) continue;
        const post_t *p = post_of(found[i]);
        for (int k = 0; k < n; k++) {
            if (k == i || !found[k]) continue;
            const post_t *q = post_of(found[k]);
            bool same = q->type == p->type && (p->type == POST_FILE ? strncmp(p->f.name, q->f.name, sizeof p->f.name) == 0
                                                                    : p->id_crc == q->id_crc && p->id_length == q->id_length);
            if ((p->replaces && q->seq == p->replaces) || (same && older(found[k], found[i]))) {
                dead_add(found[k]);
                found[k] = 0;
            }
        }
    }
    // 3. The lists. A fingerprint without its file is left over.
    int files = 0, fps = 0;
    for (int i = 0; i < n; i++) {
        if (!found[i] || post_of(found[i])->type != POST_FILE) continue;
        if (files < FILE_SLOTS) file_loc[files++] = found[i];
        else printf("Storage: more than %d files, %s is not listed\n", FILE_SLOTS, post_of(found[i])->f.name);
    }
    for (int i = 0; i < n; i++) {
        if (!found[i] || post_of(found[i])->type != POST_FP) continue;
        const post_t *p = post_of(found[i]);
        if (id_used(p->id_crc, p->id_length, -1) && fps < FILE_SLOTS) fp_loc[fps++] = found[i];
        else dead_add(found[i]);
    }
    printf("Storage: %d files, %d fingerprints, %lu kB, %d left over, %d damaged; read in %lu ms\n", files, fps,
           (unsigned long)(bytes / 1024u), n_dead, bad, (unsigned long)((time_us_64() - t0) / 1000u));
}

// ---- Space ----
// The store keeps space so that Line21 never runs out of it when it saves a fingerprint by itself:
// every SRT file without a fingerprint has a free run of FP_SECTORS kept for it, and one more run is kept as the spare
// where a new fingerprint is written beside the old one. "Runs" are counted as floor(length / FP_SECTORS) of each free
// stretch, so a fingerprint post (always FP_SECTORS long) uses exactly one and frees exactly one.
typedef struct { uint8_t bit[(STORE_SECTORS + 7) / 8]; } map_t;
static void map_mark(map_t *m, uint32_t loc, bool used) {
    for (uint32_t s = loc_sec(loc); s < loc_sec(loc) + loc_n(loc) && s < STORE_SECTORS; s++) {
        if (used) m->bit[s / 8] |= (uint8_t)(1u << (s % 8));
        else m->bit[s / 8] &= (uint8_t)~(1u << (s % 8));
    }
}
static bool map_used(const map_t *m, uint32_t s) { return m->bit[s / 8] & (1u << (s % 8)); }
static void map_build(map_t *m) {
    memset(m, 0, sizeof *m);
    for (int i = 0; i < FILE_SLOTS; i++) { if (file_loc[i]) map_mark(m, file_loc[i], true); if (fp_loc[i]) map_mark(m, fp_loc[i], true); }
    for (int i = 0; i < n_dead; i++) map_mark(m, dead[i], true);   // used until its header is erased for sure
    if (w_sync.open) map_mark(m, w_sync.sec << 16 | w_sync.n, true);   // being written
    if (w_up.open) map_mark(m, w_up.sec << 16 | w_up.n, true);
}
static uint32_t map_runs(const map_t *m, uint32_t *free_sectors) {
    uint32_t runs = 0, len = 0, total = 0;
    for (uint32_t s = 0; s <= STORE_SECTORS; s++) {
        if (s < STORE_SECTORS && !map_used(m, s)) { len++; continue; }
        runs += len / FP_SECTORS; total += len; len = 0;
    }
    if (free_sectors) *free_sectors = total;
    return runs;
}

// SRT files (not logs) whose content has no fingerprint yet, each content once. add: a new file's content (not known
// yet: counted as new); skip: a content that is getting its fingerprint now.
static uint32_t kept_for(bool add, bool skip, uint32_t skip_crc, uint32_t skip_len) {
    uint32_t n = (add ? 1 : 0) + (w_up.open && up.srt ? 1 : 0);   // an SRT file on its way counts as new
    for (int i = 0; i < FILE_SLOTS; i++) {
        if (!file_loc[i] || file_is_log(i)) continue;
        const post_t *p = post_of(file_loc[i]);
        if (fp_index(p->data_crc, p->f.length) >= 0 || (skip && p->data_crc == skip_crc && p->f.length == skip_len)) continue;
        bool before = false;
        for (int k = 0; k < i && !before; k++) {
            if (!file_loc[k] || file_is_log(k)) continue;
            const post_t *q = post_of(file_loc[k]);
            before = q->data_crc == p->data_crc && q->f.length == p->f.length;
        }
        if (!before) n++;
    }
    return n;
}

// The space a running Line21 log or CC recording keeps for its next save (its own budget): sectors in one
// stretch and runs (a recording is a new SRT file: one run for its fingerprint). 0 when none runs. (keep_n, keep_runs)

// The first place for a run of n sectors that leaves at least runs_after runs free (and then_n, if not 0, a place for a
// stretch of then_n sectors that still leaves runs_after + then_runs), or -1
static int place_in(map_t *m, uint32_t n, uint32_t runs_after, uint32_t then_n, uint32_t then_runs) {
    if (then_n) {                                      // The quick no first (a full store, 64 files)
        uint32_t free_s;
        map_runs(m, &free_s);
        if (free_s < n + then_n || place_in(m, then_n, 0, 0, 0) < 0) return -1;
    }
    for (uint32_t s = 0; s < STORE_SECTORS; ) {
        if (map_used(m, s)) { s++; continue; }
        uint32_t e = s;
        while (e < STORE_SECTORS && !map_used(m, e)) e++;
        if (e - s >= n) {
            uint32_t at[2] = { s, e - n };             // at the start of the free stretch, or at its end
            for (int k = 0; k < 2; k++) {
                uint32_t loc = at[k] << 16 | n;
                map_mark(m, loc, true);
                bool ok = then_n ? place_in(m, then_n, runs_after + then_runs, 0, 0) >= 0 : map_runs(m, NULL) >= runs_after;
                map_mark(m, loc, false);
                if (ok) return (int)at[k];
            }
        }
        s = e;
    }
    return -1;
}
// keep: also leave the space kept for a running log or recording (all but a fingerprint, which comes first)
static int place(uint32_t n, uint32_t runs_after, bool keep) {
    map_t m;
    map_build(&m);
    return place_in(&m, n, runs_after, keep ? keep_n : 0, keep_runs);
}

bool file_room(uint32_t length, bool srt) {
    uint32_t room = srt ? page_up(length) + 4u * index_room(length) : length;   // with its start times
    return length <= FILE_MAX && place(sectors_for(room), kept_for(srt, false, 0, 0) + 1, true) >= 0;
}

uint32_t file_used(void) {
    map_t m;
    map_build(&m);
    uint32_t free_s;
    map_runs(&m, &free_s);
    return (STORE_SECTORS - free_s + (kept_for(false, false, 0, 0) + keep_runs) * FP_SECTORS + keep_n) * FLASH_SECTOR_SIZE;
}

uint32_t file_total(void) { return STORE_SECTORS * FLASH_SECTOR_SIZE; }

uint32_t file_free_bytes(void) {               // what is free, less the space kept for fingerprints and the spare
    map_t m;
    map_build(&m);
    uint32_t free_s, keep = (kept_for(false, false, 0, 0) + 1 + keep_runs) * FP_SECTORS + keep_n;
    map_runs(&m, &free_s);
    return free_s > keep ? (free_s - keep) * FLASH_SECTOR_SIZE : 0;
}

// What a running log or recording keeps for its next save (length 0: nothing)
void file_keep(uint32_t length, bool srt) {
    uint32_t room = srt ? page_up(length) + 4u * index_room(length) : length;
    keep_n = length ? sectors_for(room) : 0;
    keep_runs = length && srt ? 1 : 0;
}

uint32_t file_seq_now(void) { return next_seq; }

// Makes space for a log or recording by deleting the oldest Line21 logs (written before seq before), one at
// a time, until a new file of length fits. SRT files and fingerprints are never deleted. false if it still does not fit.
// Only Line21's own logs (line21-log-….txt; a renamed one is the user's) are candidates, and none is deleted unless
// deleting all of them would make enough room.
static bool may_delete(int i, uint32_t before) {
    if (!file_loc[i] || !file_is_log(i) || (int32_t)(post_of(file_loc[i])->seq - before) >= 0) return false;
    const char *n = post_of(file_loc[i])->f.name;
    size_t k = strnlen(n, FILE_NAME_MAX);
    return k > 14 && !strncmp(n, "line21-log", 10) && !strncasecmp(n + k - 4, ".txt", 4);
}
bool file_make_room(uint32_t length, bool srt, uint32_t before) {
    if (file_free() >= 0 && file_room(length, srt)) return true;
    map_t m;
    map_build(&m);
    int n = 0;
    for (int i = 0; i < FILE_SLOTS; i++) if (may_delete(i, before)) { map_mark(&m, file_loc[i], false); n++; }
    uint32_t room = srt ? page_up(length) + 4u * index_room(length) : length;
    if (!n || length > FILE_MAX || place_in(&m, sectors_for(room), kept_for(srt, false, 0, 0) + 1, keep_n, keep_runs) < 0) return false;
    while (file_free() < 0 || !file_room(length, srt)) {
        int oldest = -1;
        for (int i = 0; i < FILE_SLOTS; i++) {
            if (!may_delete(i, before)) continue;
            if (oldest < 0 || older(file_loc[i], file_loc[oldest])) oldest = i;
        }
        if (oldest < 0) return false;
        char name[FILE_NAME_MAX + 1];
        snprintf(name, sizeof name, "%s", post_of(file_loc[oldest])->f.name);
        if (file_erase(oldest)) return false;
        printf("Storage: deleted the oldest log %s to make room\n", name);
    }
    return true;
}

// One user of the shared buffer at a time; the first one gets it
bool buffer_take(int who) {
    if (buffer_owner != BUFFER_FREE) return false;
    buffer_owner = who;
    return true;
}
void buffer_give(int who) { if (buffer_owner == who) buffer_owner = BUFFER_FREE; }

// A firmware update restarts Line21, so it must not start while a file is being written (the buffer or an upload)
bool file_writing(void) { return buffer_owner != BUFFER_FREE || w_up.open; }

// ---- Writing a post ----
// Erases the left-over posts' first sectors (their headers), so that none can come back when the post that replaced
// it is deleted later
// it is replaced or gone. -2 if one could not be erased: then nothing is written or deleted (deleting
// the post that replaced it would let it come back at the next start).
static int clean(void) {
    while (n_dead > 0) {
        uint32_t loc = dead[n_dead - 1];
        if (erase_area(sec_offset(loc_sec(loc)), FLASH_SECTOR_SIZE)) return -2;   // tried again before the next write
        n_dead--;
    }
    return 0;
}

static int drop(uint32_t loc) {               // erases a post's header: the post is gone, its sectors are free
    if (erase_area(sec_offset(loc_sec(loc)), FLASH_SECTOR_SIZE) == 0) return 0;
    dead_add(loc);                             // the header may still be there: erased before the next write
    return -2;
}

typedef void (*fill_t)(void *ctx, uint32_t offset, uint8_t *dst, uint32_t n);
static void fill_copy(void *ctx, uint32_t offset, uint8_t *dst, uint32_t n) { memcpy(dst, (const uint8_t *)ctx + offset, n); }

// A post is written through a writer that keeps its run of sectors while it is open, so
// that an upload can arrive a piece at a time, straight into flash, while Line21 saves other things beside it. Each
// sector is erased just before its first page is written. Nothing counts until the header is written last (wr_close).
// Two writers: w_sync for the writes that are done in one call, w_up for an upload (with a package's fingerprint after it).
static int wr_page(writer_t *w, uint32_t start) {   // programs the page at data offset start from w->page
    uint32_t at = FILE_HEADER + start, s = at / FLASH_SECTOR_SIZE;
    if (s >= w->n) return -2;
    while (w->erased <= s) {
        if (erase_area(sec_offset(w->sec + w->erased), FLASH_SECTOR_SIZE)) return -2;
        w->erased++;
    }
    flash_job_t j = { sec_offset(w->sec) + at, w->page, FLASH_PAGE_SIZE };
    if (flash_run(write_cb, &j) != PICO_OK) return -2;
    memset(w->page, 0xFF, sizeof w->page);
    return 0;
}

// Keeps a run of n sectors that leaves runs_after runs free (see place). 0, -2 (writing not allowed now), -3 no space.
static int wr_open(writer_t *w, uint32_t n, uint32_t runs_after, bool keep) {
    if (w->open || !writable || dead_lost || clean()) return -2;
    int at = place(n, runs_after, keep);
    if (at < 0) return -3;
    w->sec = (uint32_t)at; w->n = n; w->off = 0; w->erased = 0; w->failed = false;
    memset(w->page, 0xFF, sizeof w->page);
    w->open = true;
    return 0;
}

static int wr_put(writer_t *w, const uint8_t *d, uint32_t n) {
    if (!w->open || w->failed) return -2;
    while (n) {
        uint32_t o = w->off % FLASH_PAGE_SIZE, k = FLASH_PAGE_SIZE - o;
        if (k > n) k = n;
        memcpy(w->page + o, d, k);
        w->off += k; d += k; n -= k;
        if (w->off % FLASH_PAGE_SIZE == 0 && wr_page(w, w->off - FLASH_PAGE_SIZE)) { w->failed = true; return -2; }
    }
    return 0;
}

static int wr_pad(writer_t *w) {                  // the last page out (the rest 0xFF): what follows starts on a new page
    if (!w->open || w->failed) return -2;
    if (w->off % FLASH_PAGE_SIZE == 0) return 0;
    w->off = page_up(w->off);
    if (wr_page(w, w->off - FLASH_PAGE_SIZE)) { w->failed = true; return -2; }
    return 0;
}

static const uint8_t *wr_data(const writer_t *w) { return (const uint8_t *)(FLASH_DATA_BASE + sec_offset(w->sec) + FILE_HEADER); }

// Data from fill (page by page, from the start of the data), its CRC in *crc
static int wr_fill(writer_t *w, fill_t fill, void *ctx, uint32_t length, uint32_t *crc) {
    if (!w->open || w->failed || w->off) return -2;
    for (uint32_t o = 0; o < length; o += FLASH_PAGE_SIZE) {
        uint32_t k = length - o < FLASH_PAGE_SIZE ? length - o : FLASH_PAGE_SIZE;
        fill(ctx, o, w->page, k);
        *crc = file_crc32(*crc, w->page, k);
        w->off += k;
        if (k == FLASH_PAGE_SIZE && wr_page(w, o)) { w->failed = true; return -2; }   // a last part page waits for wr_pad
    }
    return 0;
}

// An SRT file's start times, read from its data where it now lies in flash, written from the next page on
static int wr_index(writer_t *w, head_t *h) {
    if (wr_pad(w)) return -2;
    static magic_times_t times;                    // static: not on core 1's stack (one writer at a time gets here)
    magic_times_t *g = &times;
    magic_times_begin(g, wr_data(w), h->p.f.length);
    uint32_t t, crc = 0, room = index_room(h->p.f.length);
    while ((uint32_t)g->out < room && magic_times_next(g, &t)) {
        crc = file_crc32(crc, (const uint8_t *)&t, 4);
        if (wr_put(w, (const uint8_t *)&t, 4)) return -2;
    }
    h->x.index_n = (uint32_t)g->out;
    h->x.index_crc = crc;
    if (g->late) printf("Storage: %s: %d start times out of time order were left out for Magic Sync\n", h->p.f.name, g->late);
    return 0;
}

// Checks what was written (read back from flash) and writes the header last. h holds the fields (the CRCs too); seq,
// sectors and the header's own CRCs are set here. *loc = where the post is. Closes the writer whatever happens.
static int wr_close(writer_t *w, head_t *h, uint32_t *loc) {
    int r = wr_pad(w);
    if (!r && w->erased == 0 && erase_area(sec_offset(w->sec), FLASH_SECTOR_SIZE)) r = -2;   // no data: the header's sector
    if (!r && !w->erased) w->erased = 1;
    h->p.f.magic = STORE_MAGIC;
    h->x.magic = EXT_MAGIC;
    h->p.sectors = h->p.type == POST_FP ? FP_SECTORS : sectors_for(span_of(&h->p));
    if (!r && (h->p.sectors > w->n || !data_ok_at(&h->p, wr_data(w)))) r = -2;   // read back
    if (r) { w->open = false; return r; }
    h->p.seq = next_seq++;
    if (!next_seq) next_seq = 1;
    h->x.ext_crc = file_crc32(0, (const uint8_t *)&h->x, offsetof(post_ext_t, ext_crc));
    h->p.head_crc = file_crc32(0, (const uint8_t *)&h->p, offsetof(post_t, head_crc));
    memset(w->page, 0xFF, sizeof w->page);
    memcpy(w->page, h, sizeof *h);
    flash_job_t j = { sec_offset(w->sec), w->page, FLASH_PAGE_SIZE };
    w->open = false;
    if (flash_run(write_cb, &j) != PICO_OK) return -2;
    if (!head_ok((const post_t *)(FLASH_DATA_BASE + sec_offset(w->sec)), w->sec)) return -2;
    *loc = w->sec << 16 | h->p.sectors;
    return 0;
}

// After a file's content changed or the file is gone: its old fingerprint goes too, unless another file has that content
static void fp_follow(uint32_t old_crc, uint32_t old_length, int slot) {
    int k = fp_index(old_crc, old_length);
    if (k < 0 || id_used(old_crc, old_length, slot)) return;
    uint32_t loc = fp_loc[k];
    fp_loc[k] = 0;
    file_fp_version++;
    drop(loc);
}

void (*file_moved)(int slot);

// The new post loc takes the slot's place (one word); the old one, and its fingerprint if the content changed, go
static void file_commit(int slot, uint32_t loc) {
    uint32_t old = file_loc[slot];
    uint32_t old_crc = old ? post_of(old)->data_crc : 0, old_length = old ? post_of(old)->f.length : 0;
    file_loc[slot] = loc;
    file_version++;
    if (file_moved) file_moved(slot);                 // Magic Sync reads the start times where they lie now
    if (old) {
        drop(old);
        if (old_crc != post_of(loc)->data_crc || old_length != post_of(loc)->f.length) fp_follow(old_crc, old_length, -1);
    }
}

// The fields of a new file's header. times = the first and last caption's times, NULL: read from the data (srt_check)
static void file_head(head_t *h, int slot, const file_header_t *f) {
    memset(h, 0, sizeof *h);
    h->p.f = *f;
    h->p.type = POST_FILE;
    uint32_t old = file_loc[slot];
    h->p.replaces = old ? post_of(old)->seq : 0;
}

static void file_times(head_t *h, const uint8_t *data, const uint32_t *times) {
    if (times) { h->x.first_ms = times[0]; h->x.last_ms = times[1]; return; }
    srt_info_t info;
    if (srt_check(data, h->p.f.length, &info) == 0) { h->x.first_ms = info.first_ms; h->x.last_ms = info.last_ms; }
}

// Writes a file in one call (a log, a recording, Rename, the tests): the data from fill, then its start times if it is
// an SRT file. 0, -2 on a write error, -3 no space.
// same: the content is the slot's own (Rename), so it is no new content that needs a run kept for its fingerprint
static int file_write(int slot, const file_header_t *f, fill_t fill, void *ctx, const uint32_t *times, bool same) {
    if (slot < 0 || slot >= FILE_SLOTS || f->length > FILE_MAX) return -2;
    bool srt = name_is_srt(f->name);
    writer_t *w = &w_sync;
    uint32_t room = srt ? page_up(f->length) + 4u * index_room(f->length) : f->length;
    int r = wr_open(w, sectors_for(room), kept_for(srt && !(same && !file_is_log(slot)), false, 0, 0) + 1, true);
    if (r) return r;
    head_t h;
    file_head(&h, slot, f);
    uint32_t crc = 0, loc;
    r = wr_fill(w, fill, ctx, f->length, &crc);
    h.p.data_crc = h.p.id_crc = crc;
    h.p.id_length = f->length;
    if (!r && srt) r = wr_pad(w);                      // the data whole in flash, then read from there
    if (!r && srt) { file_times(&h, wr_data(w), times); r = wr_index(w, &h); }
    if (!r) r = wr_close(w, &h, &loc);
    w->open = false;
    if (r) return r;
    file_commit(slot, loc);
    return 0;
}

int file_save(int slot, const char *name, const uint8_t *data, uint32_t length, const srt_info_t *info) {
    file_header_t h;
    memset(&h, 0, sizeof h);
    h.length = length;
    h.captions = info->captions;
    h.encoding = (uint8_t)info->encoding;
    strncpy(h.name, name, FILE_NAME_MAX);
    uint32_t times[2] = { info->first_ms, info->last_ms };
    return file_write(slot, &h, fill_copy, (void *)data, times, false);
}

// The data is copied from the old post (through a page in RAM) into the new one; the start times are made anew from it
int file_rename(int slot, const char *name) {
    const file_header_t *h = file_header(slot);
    if (!h) return -2;
    file_header_t f = *h;
    memset(f.name, 0, sizeof f.name);
    strncpy(f.name, name, FILE_NAME_MAX);
    const post_ext_t *x = ext_of(post_of(file_loc[slot]));
    uint32_t times[2] = { x ? x->first_ms : 0, x ? x->last_ms : 0 };
    return file_write(slot, &f, fill_copy, (void *)file_data(slot), x ? times : NULL, true);
}

int file_erase(int slot) {
    if (slot < 0 || slot >= FILE_SLOTS || !file_loc[slot]) return -2;
    if (!writable || dead_lost || clean()) return -2;
    uint32_t loc = file_loc[slot];
    uint32_t crc = post_of(loc)->data_crc, length = post_of(loc)->f.length;
    file_version++;
    file_loc[slot] = 0;
    if (erase_area(sec_offset(loc_sec(loc)), FLASH_SECTOR_SIZE)) {   // not erased (or not for sure): the file stays
        file_loc[slot] = loc;
        file_version++;
        return -2;
    }
    if (file_moved) file_moved(slot);
    fp_follow(crc, length, -1);
    file_version++;
    return 0;
}

// ---- An upload, straight into flash a piece at a time (no buffer in RAM) ----
int file_upload_begin(uint32_t length, const char *name) {
    if (w_up.open) return -6;
    if (!length || length > FILE_MAX) return -4;
    up.length = length; up.got = 0; up.crc = 0; up.srt = name_is_srt(name);
    uint32_t room = up.srt ? page_up(length) + 4u * index_room(length) : length;
    return wr_open(&w_up, sectors_for(room), kept_for(up.srt, false, 0, 0) + 1, true);
}

int file_upload_put(const uint8_t *data, uint32_t n) {
    if (!w_up.open || n > up.length - up.got) return -2;
    up.crc = file_crc32(up.crc, data, n);
    up.got += n;
    return wr_put(&w_up, data, n);
}

void file_upload_cancel(void) { w_up.open = false; up.srt = false; }
bool file_upload_open(void) { return w_up.open; }

int file_upload_end(const char *name, bool replace, srt_info_t *info, int *slot_out) {
    writer_t *w = &w_up;
    bool srt = up.srt;
    up.srt = false;                                    // from here on the run is this file's (or a fingerprint's)
    if (!w->open || up.got != up.length || wr_pad(w)) { w->open = false; return -2; }
    const uint8_t *d = wr_data(w);
    if (file_crc32(0, d, up.length) != up.crc) { w->open = false; return -2; }     // read back
    if (srt_check(d, up.length, info) != 0) { w->open = false; return -1; }
    int slot = file_find(name);                       // looked up now: the list may have changed during the upload
    if (slot >= 0 && !replace) { w->open = false; return -4; }
    if (slot < 0) slot = file_free();
    if (slot < 0) { w->open = false; return -5; }
    file_header_t f;
    memset(&f, 0, sizeof f);
    f.length = up.length;
    f.captions = info->captions;
    f.encoding = (uint8_t)info->encoding;
    strncpy(f.name, name, FILE_NAME_MAX);
    head_t h;
    file_head(&h, slot, &f);
    h.p.data_crc = h.p.id_crc = up.crc;
    h.p.id_length = up.length;
    uint32_t times[2] = { info->first_ms, info->last_ms }, loc;
    file_times(&h, d, times);
    int r = srt ? wr_index(w, &h) : 0;
    if (!r) r = wr_close(w, &h, &loc);
    w->open = false;
    if (r) return r;
    file_commit(slot, loc);
    *slot_out = slot;
    return 0;
}

int file_index(int slot, const uint32_t **t) {
    uint32_t loc = slot >= 0 && slot < FILE_SLOTS ? file_loc[slot] : 0;
    const post_ext_t *x = loc ? ext_of(post_of(loc)) : NULL;
    if (!x || !x->index_n) return 0;
    *t = (const uint32_t *)((const uint8_t *)post_of(loc) + FILE_HEADER + page_up(post_of(loc)->f.length));
    return (int)x->index_n;
}

bool file_srt_times(int slot, uint32_t *first_ms, uint32_t *last_ms) {
    const file_header_t *h = file_header(slot);
    if (!h) return false;
    const post_ext_t *x = ext_of(post_of(file_loc[slot]));
    if (x) { *first_ms = x->first_ms; *last_ms = x->last_ms; return true; }
    srt_info_t info;                                   // a file that has not got its start times yet
    if (srt_check(file_data(slot), h->length, &info) != 0) return false;
    *first_ms = info.first_ms; *last_ms = info.last_ms;
    return true;
}

uint32_t file_crc(int slot) {
    uint32_t loc = slot >= 0 && slot < FILE_SLOTS ? file_loc[slot] : 0;
    return loc ? post_of(loc)->data_crc : 0;
}

// An SRT file without start times is written again with them (as Rename does), one file per call
bool files_upgrade_step(void) {
    if (!writable || w_up.open || keep_n) return false;   // not while a log or recording keeps its space
    for (int i = 0; i < FILE_SLOTS; i++) {
        if (!file_loc[i] || file_is_log(i) || ext_of(post_of(file_loc[i])) || (upgrade_failed[i / 8] & (1u << (i % 8)))) continue;
        char name[FILE_NAME_MAX + 1];
        memcpy(name, post_of(file_loc[i])->f.name, FILE_NAME_MAX);
        name[FILE_NAME_MAX] = 0;
        int r = file_rename(i, name);
        if (r) upgrade_failed[i / 8] |= (uint8_t)(1u << (i % 8));
        printf(r == 0 ? "Storage: %s got its start times for Magic Sync\n" : r == -3 ?
               "Storage: %s has no start times for Magic Sync (not enough space to add them): upload it again\n" :
               "Storage: %s could not get its start times (write error), tried again after a restart\n", name);
        return true;
    }
    return false;
}

// ---- The CC fingerprint ----
// start_valid = number of saved side starts (0 or 1 in older files; up to FILE_STARTS_MAX in the last
// version). The first is in the header, the rest right after the checksums. The "L21G" format is the same.
typedef struct { uint32_t magic, length, captions, count; int32_t start_ms; uint32_t start_valid; } fp_header_t;
typedef struct { uint32_t confirmed_s; int32_t max_ms; } fp_side_t;   // file_side_t as saved in the block
#define FP_SIDES (FILE_STARTS_MAX * sizeof(fp_side_t))   // The statistics per side start (64 bytes)
// The most captions that fit, and the most that are accepted (5000, so that the records after the block always fit too)
#define FP_ROOM ((FILE_FP_SLOT - sizeof(fp_header_t) - 4u - FP_SIDES - 4u * (FILE_STARTS_MAX - 1) - 12u - 4u - 4u * FILE_STARTS_MAX) / 6u)
#define FP_MAX ((uint32_t)FILE_FP_MAX)
_Static_assert(FILE_FP_MAX <= FP_ROOM, "the fingerprint post is too small for FILE_FP_MAX captions");

// Where the times start: "L21H" has the rate (4 bytes) between the header and the times, "L21I" the rate and the statistics
static const uint8_t *fp_data(const fp_header_t *a) {
    return (const uint8_t *)(a + 1) + (a->magic == FP_MAGIC_I ? 4u + FP_SIDES : a->magic == FP_MAGIC_H ? 4u : 0u);
}

// The user's number for one side ("Edit side"); the other sides are numbered in the film's
// order from it. An optional record after the block.
typedef struct { uint32_t magic; int32_t start_ms; uint32_t nr; } fp_num_t;
// Where done sides end (file_side_t.end_ms, same order as the starts, -1 = not kept). An optional record after the block
// and the side number, written only when an end is kept. Older firmware does not look there. Not in a package: its film is
// whole, so every side ends where the next one starts.
typedef struct { uint32_t magic; int32_t end_ms[FILE_STARTS_MAX]; } fp_ends_t;
static bool fp_ends(int slot, const fp_header_t *a, fp_ends_t *e);

// The fingerprint post of the file in the slot (by its content), or 0
static uint32_t fp_post(int slot) {
    if (slot < 0 || slot >= FILE_SLOTS || !file_loc[slot]) return 0;
    const post_t *f = post_of(file_loc[slot]);
    int k = fp_index(f->data_crc, f->f.length);
    return k < 0 ? 0 : fp_loc[k];
}

static const fp_header_t *fp_header(int slot) {
    uint32_t loc = fp_post(slot);
    if (!loc) return NULL;
    const file_header_t *h = file_header(slot);
    const fp_header_t *a = (const fp_header_t *)((const uint8_t *)post_of(loc) + FILE_HEADER);
    if ((a->magic != FP_MAGIC && a->magic != FP_MAGIC_H && a->magic != FP_MAGIC_I) || a->length != h->length || a->captions != h->captions || a->count > FP_MAX) return NULL;
    return a;
}

int file_fp(int slot, const uint32_t **t, const uint16_t **chksum) {
    const fp_header_t *a = fp_header(slot);
    if (!a) return 0;
    *t = (const uint32_t *)fp_data(a);
    *chksum = (const uint16_t *)(fp_data(a) + a->count * 4u);
    return (int)a->count;
}

int file_fp_starts(int slot, int32_t *dst, int max) {
    const fp_header_t *a = fp_header(slot);
    if (!a || a->start_valid == 0 || a->start_valid > FILE_STARTS_MAX) return 0;
    int n = (int)a->start_valid;
    if (n > max) n = max;
    if (n > 0) dst[0] = a->start_ms;
    const uint8_t *more = fp_data(a) + a->count * 6u;
    for (int i = 1; i < n; i++) memcpy(&dst[i], more + 4u * (uint32_t)(i - 1), 4);
    return n;
}

// The file's rate (1 = normal; 0.95904 = made for PAL). No fingerprint or "L21G" = 1.
double file_fp_rate(int slot) {
    const fp_header_t *a = fp_header(slot);
    if (!a || (a->magic != FP_MAGIC_H && a->magic != FP_MAGIC_I)) return 1.0;
    uint32_t ppm;
    memcpy(&ppm, a + 1, 4);
    if (ppm < 900000u || ppm > 1100000u) return 1.0;  // outside ±10 %: not a reasonable rate
    return ppm / 1e6;
}

// The statistics per side start. "L21H"/"L21G" (older) give 0 s and no confirmed position.
int file_fp_sides(int slot, file_side_t *dst, int max) {
    const fp_header_t *a = fp_header(slot);
    if (!a || a->start_valid == 0 || a->start_valid > FILE_STARTS_MAX) return 0;
    int n = (int)a->start_valid;
    if (n > max) n = max;
    fp_ends_t e;
    bool ends = fp_ends(slot, a, &e);
    for (int i = 0; i < n; i++) {
        dst[i] = FILE_SIDE_NONE;
        if (a->magic != FP_MAGIC_I) continue;
        fp_side_t s;
        memcpy(&s, (const uint8_t *)(a + 1) + 4u + (uint32_t)i * sizeof s, sizeof s);
        dst[i].confirmed_s = s.confirmed_s > 100u * 3600u ? 0 : s.confirmed_s;   // erased flash (0xFFFFFFFF) or unreasonable
        dst[i].max_ms = s.max_ms;
        if (ends) dst[i].end_ms = e.end_ms[i];
    }
    return n;
}

// A fingerprint post for the file in the slot is written beside the old one (erased after): fp_open keeps its run,
// fp_close writes its header and puts it in the list.
static int fp_open(writer_t *w, int slot) {
    uint32_t old = fp_post(slot);
    const post_t *f = post_of(file_loc[slot]);
    uint32_t id_crc = f->data_crc, id_length = f->f.length;
    // The spare may be used while the old fingerprint is still there, or for the first one of an SRT file (its run was
    // kept). A first fingerprint for content that had no run kept (only logs have it, e.g. a package whose .srt was cut
    // from a long name) must leave the spare free.
    bool kept = old != 0;
    for (int i = 0; i < FILE_SLOTS && !kept; i++)
        kept = file_loc[i] && !file_is_log(i) && post_of(file_loc[i])->data_crc == id_crc && post_of(file_loc[i])->f.length == id_length;
    // Away from the space a running log or recording keeps if it can be; a fingerprint comes first if not
    uint32_t runs = kept_for(false, true, id_crc, id_length) + (kept ? 0 : 1);
    int r = wr_open(w, FP_SECTORS, runs, true);
    if (r == -3) r = wr_open(w, FP_SECTORS, runs, false);
    return r == -3 ? -2 : r;                   // no space happens only for a log's first fingerprint: a write error then
}

static int fp_close(writer_t *w, int slot, uint32_t length, uint32_t crc) {
    uint32_t old = fp_post(slot), loc;
    const post_t *f = post_of(file_loc[slot]);
    uint32_t id_crc = f->data_crc, id_length = f->f.length;
    head_t h;
    memset(&h, 0, sizeof h);
    h.p.f.length = length;
    h.p.f.captions = f->f.captions;
    h.p.type = POST_FP;
    h.p.replaces = old ? post_of(old)->seq : 0;
    h.p.data_crc = crc;
    h.p.id_crc = id_crc; h.p.id_length = id_length;
    int r = wr_close(w, &h, &loc);
    if (r) return r;
    int k = old ? fp_index(id_crc, id_length) : -1;
    if (k < 0) for (k = 0; k < FILE_SLOTS && fp_loc[k]; k++) {}
    if (k >= FILE_SLOTS) { drop(loc); return -2; }   // cannot happen: at most one per file
    fp_loc[k] = loc;
    file_fp_version++;                                 // the old post's data is gone from now on
    if (old) drop(old);
    file_version++;                                    // The file list shows the fingerprint per file
    return 0;
}

static int fp_write(int slot, uint32_t length, fill_t fill, void *ctx) {
    int r = fp_open(&w_sync, slot);
    if (r) return r;
    uint32_t crc = 0;
    r = wr_fill(&w_sync, fill, ctx, length, &crc);
    if (r) { w_sync.open = false; return r; }
    return fp_close(&w_sync, slot, length, crc);
}

// The block as file_fp_save builds it: the header, the rate, the statistics, the times, the checksums, the other side
// starts, the side number and the ends of done sides, byte by byte
typedef struct {
    fp_header_t a; uint32_t ppm; fp_side_t sd[FILE_STARTS_MAX]; fp_num_t num; fp_ends_t ends;
    file_fp_item_t item; void *ctx; const int32_t *start;
    uint32_t o_sd, o_t, o_s, o_f, o_n, o_e;
    int k; uint32_t t; uint16_t chksum;     // the latest item asked for (each is asked for 2 or 4 times in a row)
} fp_build_t;

static void fp_item(fp_build_t *b, int k) {
    if (k == b->k) return;
    b->item(b->ctx, k, &b->t, &b->chksum);
    b->k = k;
}

void file_fp_arrays(void *ctx, int k, uint32_t *t, uint16_t *chksum) {
    const file_fp_arrays_t *a = ctx;
    *t = a->t[k]; *chksum = a->chksum[k];
}

static void fill_fp(void *ctx, uint32_t o, uint8_t *dst, uint32_t n) {
    fp_build_t *b = ctx;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t k = o + i;
        if (k < sizeof b->a) dst[i] = ((const uint8_t *)&b->a)[k];
        else if (k < b->o_sd) dst[i] = ((const uint8_t *)&b->ppm)[k - sizeof b->a];
        else if (k < b->o_t) dst[i] = ((const uint8_t *)b->sd)[k - b->o_sd];
        else if (k < b->o_s) { fp_item(b, (int)((k - b->o_t) / 4u)); dst[i] = ((const uint8_t *)&b->t)[(k - b->o_t) % 4u]; }
        else if (k < b->o_f) { fp_item(b, (int)((k - b->o_s) / 2u)); dst[i] = ((const uint8_t *)&b->chksum)[(k - b->o_s) % 2u]; }
        else if (k < b->o_n) dst[i] = ((const uint8_t *)(b->start + 1))[k - b->o_f];
        else if (k < b->o_e) dst[i] = ((const uint8_t *)&b->num)[k - b->o_n];
        else dst[i] = ((const uint8_t *)&b->ends)[k - b->o_e];
    }
}

int file_fp_save(int slot, file_fp_item_t item, void *ctx, int count, int starts, const int32_t *start,
                      double rate, const file_side_t *sides, int32_t num_start, int num_nr) {
    const file_header_t *h = file_header(slot);
    if (!h) return -1;
    if (count < 0) count = 0;
    if ((uint32_t)count > FP_MAX) count = (int)FP_MAX;
    if (starts < 0) starts = 0;
    if (starts > FILE_STARTS_MAX) starts = FILE_STARTS_MAX;
    static fp_build_t b;                               // static: not on core 1's stack
    b.a = (fp_header_t){ FP_MAGIC_I, h->length, h->captions, (uint32_t)count, starts ? start[0] : 0, (uint32_t)starts };
    b.ppm = (uint32_t)(rate * 1e6 + 0.5);
    memset(b.sd, 0xFF, sizeof b.sd);                   // The statistics, empty slots 0xFF
    memset(b.ends.end_ms, 0xFF, sizeof b.ends.end_ms); // -1: not kept
    b.ends.magic = FP_MAGIC_D;
    bool ends = false;
    for (int i = 0; sides && i < starts; i++) {
        b.sd[i] = (fp_side_t){ sides[i].confirmed_s, sides[i].max_ms };
        b.ends.end_ms[i] = sides[i].end_ms;
        if (sides[i].end_ms >= 0) ends = true;
    }
    b.item = item; b.ctx = ctx; b.start = start; b.k = -1;
    b.o_sd = sizeof b.a + 4u;                          // the rate is between the header and the statistics
    b.o_t = b.o_sd + FP_SIDES;                         // ... and the statistics before the times
    b.o_s = b.o_t + (uint32_t)count * 4u; b.o_f = b.o_s + (uint32_t)count * 2u;
    b.o_n = b.o_f + 4u * (uint32_t)(starts > 1 ? starts - 1 : 0);
    uint32_t length = b.o_n;
    // The side number only with a side it belongs to, and only if it fits (it always does: FP_MAX < FP_ROOM)
    bool num_ok = num_nr >= 1 && num_nr <= FILE_STARTS_MAX && b.o_n + sizeof(fp_num_t) <= FILE_FP_SLOT;
    if (num_ok) { num_ok = false; for (int i = 0; i < starts; i++) if (start[i] == num_start) num_ok = true; }
    b.num = (fp_num_t){ FP_MAGIC_N, num_start, (uint32_t)num_nr };
    if (num_ok) length += sizeof b.num;
    b.o_e = length;
    if (ends) length += sizeof b.ends;                 // fits: FP_MAX <= FP_ROOM
    return fp_write(slot, length, fill_fp, &b);
}

// Clear the file's fingerprint and side starts (Clear fingerprint). The file itself is not changed.
int file_fp_erase(int slot) {
    if (!file_header(slot)) return -1;
    uint32_t loc = fp_post(slot);
    if (!loc) return 0;
    if (!writable || dead_lost || clean()) return -2;
    const post_t *f = post_of(file_loc[slot]);
    int k = fp_index(f->data_crc, f->f.length);
    file_version++;                                    // the web page fetches the file list again
    file_fp_version++;                                 // Magic Sync reads it again (also if the erase failed)
    if (erase_area(sec_offset(loc_sec(loc)), FLASH_SECTOR_SIZE)) return -2;   // not erased for sure: it stays (review)
    fp_loc[k] = 0;
    return 0;
}

// The fingerprint block as it lies in flash, for the Magic Sync package (.l21)
static uint32_t fp_length(const fp_header_t *a) {
    uint32_t extra = a->magic == FP_MAGIC_I ? 4u + FP_SIDES : a->magic == FP_MAGIC_H ? 4u : 0u;
    uint32_t starts = a->start_valid > 1 ? a->start_valid - 1 : 0;
    return (uint32_t)sizeof *a + extra + a->count * 6u + 4u * starts;
}

// The side number record right after the block at a (length n), if it is there and sound
static bool fp_num_at(const uint8_t *a, uint32_t n, uint32_t room, fp_num_t *num) {
    if (n + sizeof *num > room) return false;
    memcpy(num, a + n, sizeof *num);
    return num->magic == FP_MAGIC_N && num->nr >= 1 && num->nr <= FILE_STARTS_MAX;
}

// The block's length as saved in its post (the side number record is inside it or not at all)
static uint32_t fp_room(int slot) { uint32_t loc = fp_post(slot); return loc ? post_of(loc)->f.length : 0; }

static bool fp_ends(int slot, const fp_header_t *a, fp_ends_t *e) {
    uint32_t n = fp_length(a), room = fp_room(slot);
    fp_num_t num;
    if (fp_num_at((const uint8_t *)a, n, room, &num)) n += sizeof num;
    if (n + sizeof *e > room) return false;
    memcpy(e, (const uint8_t *)a + n, sizeof *e);
    return e->magic == FP_MAGIC_D;
}

bool file_fp_number(int slot, int32_t *start, int *nr) {
    const fp_header_t *a = fp_header(slot);
    fp_num_t num;
    if (!a || a->start_valid > FILE_STARTS_MAX || !fp_num_at((const uint8_t *)a, fp_length(a), fp_room(slot), &num)) return false;
    *start = num.start_ms; *nr = (int)num.nr;
    return true;
}

uint32_t file_fp_block(int slot, const uint8_t **data) {
    const fp_header_t *a = fp_header(slot);
    if (!a || a->start_valid > FILE_STARTS_MAX) return 0;
    uint32_t n = fp_length(a);
    if (n > fp_room(slot)) return 0;
    fp_num_t num;
    if (fp_num_at((const uint8_t *)a, n, fp_room(slot), &num)) n += sizeof num;   // the side number goes with the package
    *data = (const uint8_t *)a;
    return n;
}

// A fingerprint block from a package: whole, and made for exactly this file (its length and number of captions)
static int fp_block_check(int slot, const uint8_t *data, uint32_t length) {
    const file_header_t *h = file_header(slot);
    if (!h) return -1;
    fp_header_t a;
    if (length < sizeof a || length > FILE_FP_SLOT) return -4;
    memcpy(&a, data, sizeof a);
    if (a.magic != FP_MAGIC && a.magic != FP_MAGIC_H && a.magic != FP_MAGIC_I) return -4;
    if (a.count > FP_MAX || a.start_valid > FILE_STARTS_MAX) return -4;
    fp_num_t num;                                   // with or without the side number record after the block
    if (fp_length(&a) != length && !(fp_length(&a) + sizeof num == length && fp_num_at(data, fp_length(&a), length, &num))) return -4;
    if (a.length != h->length || a.captions != h->captions) return -5;     // made for another version of the file
    return 0;
}

// A package's fingerprint block, as it arrives after its SRT file (in w_up, straight into flash). It is checked
// where it lies before its header is written.
static struct { int slot; uint32_t length, got, crc, id_crc, id_length; } imp;

int file_fp_import_begin(int slot, uint32_t length) {
    if (!file_header(slot)) return -1;
    if (length < sizeof(fp_header_t) || length > FILE_FP_SLOT) return -4;
    if (w_up.open) return -2;
    int r = fp_open(&w_up, slot);
    if (r) return r;
    imp.slot = slot; imp.length = length; imp.got = 0; imp.crc = 0;
    imp.id_crc = file_crc(slot); imp.id_length = file_header(slot)->length;
    return 0;
}

int file_fp_import_put(const uint8_t *data, uint32_t n) {
    if (!w_up.open || n > imp.length - imp.got) return -2;
    imp.crc = file_crc32(imp.crc, data, n);
    imp.got += n;
    return wr_put(&w_up, data, n);
}

int file_fp_import_end(void) {
    writer_t *w = &w_up;
    if (!w->open || imp.got != imp.length || wr_pad(w)) { w->open = false; return -2; }
    // the file may have been deleted or replaced while the block arrived
    if (!file_header(imp.slot) || file_crc(imp.slot) != imp.id_crc || file_header(imp.slot)->length != imp.id_length) {
        w->open = false; return -5;
    }
    int r = fp_block_check(imp.slot, wr_data(w), imp.length);
    if (r) { w->open = false; return r; }
    return fp_close(w, imp.slot, imp.length, imp.crc);
}

bool file_fp_possible(int slot) { return file_header(slot) != NULL; }

// ---- date and time in the log names ----
// The Pico has no battery-backed clock. The web page sends the browser's local time (cmd=time),
// and the box counts on from it with time_us_64.
static int64_t wall_s;          // local time in seconds since 1970 when it was received (0 = unknown)
static uint64_t wall_us;        // time_us_64() at that moment
void file_set_time(int64_t local_s) { wall_s = local_s; wall_us = time_us_64(); }

bool file_is_log(int slot) {
    const file_header_t *h = file_header(slot);
    if (!h) return false;
    size_t n = strnlen(h->name, sizeof h->name);
    return n < 4 || strncasecmp(h->name + n - 4, ".srt", 4);   // only .srt (a CC recording is one too)
}

// The local time as "YYYY-MM-DD HH:MM:SS", if the web page has sent it (false otherwise)
bool file_local_time(char *dst, size_t n) {
    if (wall_s <= 1600000000) return false;
    time_t t = (time_t)(wall_s + (int64_t)((time_us_64() - wall_us) / 1000000u));
    struct tm d;
    gmtime_r(&t, &d);                                  // the time is already local
    snprintf(dst, n, "%04d-%02d-%02d %02d:%02d:%02d", d.tm_year + 1900, d.tm_mon + 1, d.tm_mday, d.tm_hour, d.tm_min, d.tm_sec);
    return true;
}

void file_new_name(char *dst, size_t n, const char *prefix, const char *extension) {
    if (wall_s > 1600000000) {                         // the time is known: prefix-YYYY-MM-DD_HHMM.extension
        time_t t = (time_t)(wall_s + (int64_t)((time_us_64() - wall_us) / 1000000u));
        struct tm d;
        gmtime_r(&t, &d);                              // the time is already local, so no time zone here
        char base[40];
        snprintf(base, sizeof base, "%s-%04d-%02d-%02d_%02d%02d", prefix, d.tm_year + 1900, d.tm_mon + 1, d.tm_mday, d.tm_hour, d.tm_min);
        snprintf(dst, n, "%s%s", base, extension);
        for (int i = 2; file_find(dst) >= 0 && i < 100; i++) snprintf(dst, n, "%s_%d%s", base, i, extension);
        return;
    }
    for (int i = 1; i < 1000; i++) {                   // the time is unknown: sequence number as before
        snprintf(dst, n, "%s-%d%s", prefix, i, extension);
        if (file_find(dst) < 0) return;
    }
}
