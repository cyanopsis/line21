// The files in flash. The
// last 1.5 MB is one store where every file and every fingerprint is a "post": a run of whole 4 kB sectors whose first
// page is a header with a CRC-32 of itself and of the data. The header is written last, so an interrupted write leaves
// nothing that looks valid. A changed file (replace, rename, a new fingerprint) is written beside the old post, which
// is erased only when the new one is whole; if the power goes in between, the newer one wins at the next start.
// At startup files_init reads every header and checks every CRC and builds the list in RAM. A "slot" is a place in
// that list (0 to FILE_SLOTS - 1), not a place in flash: the same file can have another slot after a restart.
// The settings are two copies of their own right before the store (settings.c).
// Used only from core 1. While writing, core 0 is paused for a short while at a time.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "srt.h"

#define FILE_SLOTS  64                             // places in the list in RAM: the store's space is the real limit
// The firmware halves, as in partitions.json (keep the two the same)
#define FW_PART_A_START  0x2000u
#define FW_PART_SIZE     (1272u * 1024u)
// The layout after the two firmware halves (flash offsets; FLASH_SECTOR_SIZE comes from hardware/flash.h)
#define SETTINGS_COPY_A  (FW_PART_A_START + 2u * FW_PART_SIZE)   // 0x27E000: the settings, copy A
#define SETTINGS_COPY_B  (SETTINGS_COPY_A + 0x1000u)              // 0x27F000: copy B
#define STORE_START      (SETTINGS_COPY_B + 0x1000u)              // 0x280000: the store, to the end of flash
#define STORE_SECTORS    ((PICO_FLASH_SIZE_BYTES - STORE_START) / 0x1000u)   // 384 sectors = 1.5 MB
// The firmware runs from its half through address translation (QMI ATRANS0), so XIP_BASE + an offset no longer reaches
// the files. flash_map_data() maps the whole flash 1:1 at FLASH_DATA_BASE (ATRANS1, cached): read files and settings there.
// Flash writes (flash_range_erase/program) still take plain flash offsets.
#define FLASH_DATA_BASE  (XIP_BASE + 0x400000u)
void flash_map_data(void);
#define FILE_HEADER    256u                            // the header is the post's first page
// An uploaded file goes straight into flash, so it is
// not limited by the shared buffer. Logs and recordings are made in the shared buffer and are at most BUFFER_MAX.
#define FILE_MAX      (256u * 1024u)                  // largest file: 262 144 bytes
#define BUFFER_MAX    (128u * 1024u - FILE_HEADER)    // the shared buffer: 131 072 - 256 bytes
#define FILE_NAME_MAX 63                              // bytes (UTF-8)

typedef struct {
    uint32_t magic;        // the store's magic value (see files.c)
    uint32_t length;       // length of the file in bytes
    uint32_t captions;
    uint8_t  encoding;     // srt_encoding_t
    uint8_t  reserved[3];
    char     name[64];    // UTF-8, null-terminated
} file_header_t;

// Reads the store (once at startup, before core 1 runs; uses the shared buffer as work space). Writing is refused
// until files_allow_writes() (after a new firmware has confirmed itself and the settings have their copy).
void files_init(void);
void files_allow_writes(void);
bool files_writable(void);

// The header of a slot (0 to FILE_SLOTS - 1), or NULL if the slot is empty
const file_header_t *file_header(int slot);

// The file's data (read directly from flash)
const uint8_t *file_data(int slot);

// The slot with the name, or -1
int file_find(const char *name);

// Only .srt files can be chosen as subtitles, CC recordings (cc-….srt) included.
// The rest (Line21 logs, any other file) can be downloaded, renamed and deleted but not chosen.
bool file_is_log(int slot);

// A free place in the list for a new file, or -1 (FILE_SLOTS files)
int file_free(void);

// Number of files; the space used in bytes (posts, and the space kept for the fingerprints that SRT files can still get);
// the store's size
int file_count(void);
uint32_t file_used(void);
uint32_t file_total(void);
// Is there space for a new file of this length (srt: also the space its fingerprint may need later)?
bool file_room(uint32_t length, bool srt);
// About how much a new file can take (for messages), in bytes
uint32_t file_free_bytes(void);
// A running Line21 log or CC recording keeps space for its next save of up to length bytes (srt: a
// recording, with its start times and a fingerprint's run); every other write leaves it, except a fingerprint. 0 = none.
void file_keep(uint32_t length, bool srt);
// The sequence number the next post gets (a log notes it at its start: its own parts are never deleted for it)
uint32_t file_seq_now(void);
// Deletes the oldest Line21 logs written before seq before until a new file of length fits; false if it still does not
bool file_make_room(uint32_t length, bool srt, uint32_t before);
// One user of the shared buffer at a time: take gives it only if it is free; give frees it if who has it
bool buffer_take(int who);
void buffer_give(int who);
// A file is being written (the shared buffer is in use, or an upload): a firmware update must wait
bool file_writing(void);

// Increases every time a file is saved, deleted or renamed (the web page reloads the list)
extern volatile uint32_t file_version;

// Saves a file in the slot (a new one, or a new version of the file there). Returns 0, -2 on a write error,
// -3 if there is not enough space.
int file_save(int slot, const char *name, const uint8_t *data, uint32_t length, const srt_info_t *info);

// An upload, written straight into flash as it arrives (one at a time; Line21 may save other things meanwhile).
// begin: 0, -2 (writing not allowed), -3 not enough space, -4 empty or larger than FILE_MAX, -6 another upload is open.
// end: 0 and *slot, -1 not an SRT file (no time lines), -2 write error, -4 the name exists (replace false), -5 the list is
// full (FILE_SLOTS). The name, the slot and what it replaces are settled at the end. Nothing is saved before end says 0.
int file_upload_begin(uint32_t length, const char *name);
int file_upload_put(const uint8_t *data, uint32_t n);
int file_upload_end(const char *name, bool replace, srt_info_t *info, int *slot);
void file_upload_cancel(void);
bool file_upload_open(void);
// An SRT file's start times for Magic Sync, sorted, where they lie in flash (made when it was saved). Returns the
// number (0 = none) and *t. Valid until the file is written again or deleted (file_moved is called then).
int file_index(int slot, const uint32_t **t);
// The first caption's start and the last one's end (saved with the file; read from it for a file without start times)
bool file_srt_times(int slot, uint32_t *first_ms, uint32_t *last_ms);
uint32_t file_crc(int slot);                       // the file's identity: the CRC-32 of its content (0 = no file)
// Called (if set) right after the file in the slot has moved, been replaced or deleted
extern void (*file_moved)(int slot);
// A file without start times gets them (written again, as Rename does): one file per call. True if one was done.
bool files_upgrade_step(void);

// Renames the file in the slot (written as a new post with the same data). Returns 0, -2 on error, -3 no space.
int file_rename(int slot, const char *name);

// Deletes a file, and its fingerprint if no other file has the same content (Magic Sync data must not outlive
// its file; erased after the file, so a power cut in between never leaves the file without it). 0, or -2.
int file_erase(int slot);

// The CC fingerprint is a post of its own. It belongs to the file with the same content (the
// file's CRC-32 and length), whatever its name or slot. The block is at most FILE_FP_SLOT long.
// The whole post (8 sectors less its header) and up to FILE_FP_MAX captions (4 h films).
#define FILE_FP_SLOT  (8u * 4096u - FILE_HEADER)
#define FILE_FP_MAX   5000
// Number of captions in the fingerprint (0 = none) and pointers to the times and checksums in flash. They stay valid until
// file_fp_version changes (a fingerprint post written, dropped or erased; Magic Sync reads them where they lie).
int file_fp(int slot, const uint32_t **t, const uint16_t **chksum);
extern volatile uint32_t file_fp_version;
// Saves the fingerprint (beside the old one, which is erased after). Returns 0, -1 if there is no file, -2 on a write error.
// start_ms = the SRT time where the side starts, if start_valid.
// With the fingerprint the file's side starts are saved: the SRT time where each known disc side starts (one file for the whole film
// covers several sides). Up to FILE_STARTS_MAX.
#define FILE_STARTS_MAX 8
// With the file's rate (1 = normal, 0.95904 = made for PAL). "L21G" is read as rate 1.
// With statistics per side start (same order as the starts). Saved as "L21I"; "L21H" and "L21G"
// are read with empty statistics. The ends that are kept are a record of their own after the block ("L21D").
typedef struct {
    uint32_t confirmed_s;      // confirmed playback on the side in seconds (at the file's current rate)
    int32_t  max_ms;      // the longest file time confirmed on the side (-1 = none)
    int32_t  end_ms;      // where a done side ends, kept when the side after it is forgotten (-1 = where the next side starts)
} file_side_t;
#define FILE_SIDE_NONE ((file_side_t){ 0, -1, -1 })   // a side nothing is known about yet
// num_start/num_nr = the user's number for the side that starts at num_start (num_nr 0 = none; saved only if
// num_start is one of the starts). The other sides are numbered in the film's order from it.
// The captions come from item (k = 0 to count - 1, in time order; k counts up, but may start over), so that the
// saved ones can be merged with the new ones while the post is written, without a copy in RAM.
typedef void (*file_fp_item_t)(void *ctx, int k, uint32_t *t, uint16_t *chksum);
int file_fp_save(int slot, file_fp_item_t item, void *ctx, int count, int starts, const int32_t *start,
                      double rate, const file_side_t *sides, int32_t num_start, int num_nr);
// An item function for two arrays (ctx = a file_fp_arrays_t), e.g. a fingerprint saved again as it lies in flash
typedef struct { const uint32_t *t; const uint16_t *chksum; } file_fp_arrays_t;
void file_fp_arrays(void *ctx, int k, uint32_t *t, uint16_t *chksum);
// The saved side number (the side's start and its number 1..FILE_STARTS_MAX). false = none.
bool file_fp_number(int slot, int32_t *start, int *nr);
// The statistics per side start (at most max, same order as file_fp_starts). Returns the number of side starts.
int file_fp_sides(int slot, file_side_t *dst, int max);
double file_fp_rate(int slot);
// The saved side starts (at most max). Returns the number, 0 = none.
int file_fp_starts(int slot, int32_t *dst, int max);

// Every flash operation goes through flash_run, which pauses core 0 (flash_safe_execute) and notes the time.
// Core 0 loses the picture while it is paused, so the clock must not take that as the disc picture going away.
int flash_run(void (*cb)(void *), void *arg);       // PICO_OK or an error from flash_safe_execute
// True if the picture change at t_changed came from a flash pause: it happened at most FLASH_CAUSE_US after the last
// flash operation, and that operation ended less than FLASH_GRACE_US ago.
bool flash_caused(uint64_t t_changed);
// Erase whole sectors from offset (length rounded up), and write data at offset (the area must be erased).
// Only inside the two firmware halves (FW_PART_*); anything else is refused. Plain flash offsets, one sector or page per flash_run. Return 0, or -2 on a write error.
int flash_area_erase(uint32_t offset, uint32_t length);
int flash_area_write(uint32_t offset, const uint8_t *data, uint32_t length);

// CRC-32 (IEEE, as zlib), four bits at a time. Here, so that the store and the tests have it (ota_crc32 uses it).
uint32_t file_crc32(uint32_t crc, const uint8_t *p, uint32_t n);

// Shared buffer for an upload, a CC recording or the Line21 log (one at a time)
enum { BUFFER_FREE, BUFFER_UPLOAD, BUFFER_RECORDING, BUFFER_DISC_LOG, BUFFER_EXPORT,   // EXPORT
       BUFFER_FIRMWARE };   // a firmware update from the web page (ota.c), from its start to its end
extern uint8_t shared_buffer[BUFFER_MAX];
extern int buffer_owner;

// Clear fingerprint. 0 = cleared, -1 no file, -2 flash error.
int file_fp_erase(int slot);
// The fingerprint block as it lies in flash (header, rate, statistics,
// times, checksums, side starts). Returns its length, 0 if the file has no fingerprint.
uint32_t file_fp_block(int slot, const uint8_t **data);
// Writes a fingerprint block from a package as it arrives in pieces (after the package's SRT file, straight into
// flash). Only if it is whole and made for exactly this file (CRC-32 and length). end: 0 = saved, -2 flash error, -4 not a
// fingerprint block, -5 made for another version of the file.
int file_fp_import_begin(int slot, uint32_t length);
int file_fp_import_put(const uint8_t *data, uint32_t n);
int file_fp_import_end(void);
// Can the file have a fingerprint? Every file can (space for it is kept when the file is saved).
bool file_fp_possible(int slot);

// Log names get date and time when the web page has sent the time, otherwise a sequence number.
void file_set_time(int64_t local_s);
bool file_local_time(char *dst, size_t n);   // "YYYY-MM-DD HH:MM:SS", false if the time is unknown
// E.g. file_new_name(name, sizeof name, "line21-log", ".txt") → line21-log-2026-12-01_0805.txt (or line21-log-3.txt)
void file_new_name(char *dst, size_t n, const char *prefix, const char *extension);
