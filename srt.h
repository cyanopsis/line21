// SRT files (checking, playback). No Pico code here, so it can be tested on a computer.
#pragma once
#include <stdint.h>
#include <stddef.h>

typedef enum { SRT_UTF8, SRT_WINDOWS1252 } srt_encoding_t;

typedef struct {
    uint32_t captions;          // number of timing lines "00:00:01,000 --> 00:00:03,000"
    srt_encoding_t encoding;      // UTF-8 or (presumably) Windows-1252
    uint32_t first_ms;         // start time of the first caption in milliseconds
    uint32_t last_ms;          // end time of the last caption in milliseconds
    char first_text[96];       // text of the first caption (UTF-8, one line)
} srt_info_t;

// Goes through the file and fills in info. Returns 0 if the file looks like an
// SRT file (at least one timing line), otherwise -1.
int srt_check(const uint8_t *data, size_t length, srt_info_t *info);

// Name of the encoding, for printing
const char *srt_encoding_name(srt_encoding_t k);

// ---- Playback ----
// The cursor remembers where in the file the last search was, so that playback
// only needs to read forward. Reset with {0} when a new file is chosen.
typedef struct { uint32_t pos; uint32_t start_ms; } srt_markers_t;

// Finds the caption to show at time t_ms. The text (at most two rows,
// UTF-8, without tags like <i> and {\an8}) is put in row. Returns the caption's
// id (> 0, the same id as long as the same caption is shown) or 0 if no caption is shown.
uint32_t srt_caption_at(const uint8_t *data, size_t length, srt_encoding_t k, uint32_t t_ms,
                        srt_markers_t *m, char row[2][128], int *count);

// Writes a time as "HH:MM:SS,mmm" (12 characters + null)
void srt_time_text(uint32_t ms, char dst[13]);

// ---- synced SRT file per disc side ----
// Writes the captions that start in [from, to) (file time) as a new SRT file in UTF-8 with CRLF. The times become
// the side's time: (t - from) / rate, rounded to ms. The text is kept as it is (tags too); Windows-1252
// is converted to UTF-8.
// In pieces. Continues from *pos (0 = start of the file) and writes whole captions as long as they fit
// in max; *pos and *count (captions so far) are counted up. dst == NULL only counts (max does not apply).
// Returns the number of bytes (0 = nothing left), or -1 if a single caption is larger than max.
long srt_export_part(const uint8_t *data, size_t length, srt_encoding_t k, int32_t from, int64_t to, double rate,
                       uint32_t *pos, uint32_t *count, uint8_t *dst, size_t max);
