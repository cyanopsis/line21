// SRT files (checking, playback). See srt.h.
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "srt.h"

const char *srt_encoding_name(srt_encoding_t k) {
    return k == SRT_UTF8 ? "UTF-8" : "Windows-1252";
}

// True if the whole file is valid UTF-8
static int valid_utf8(const uint8_t *p, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t c = p[i];
        int extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (extra < 0) return 0;
        for (int k = 1; k <= extra; k++)
            if (i + k >= n || (p[i + k] & 0xC0) != 0x80) return 0;
        i += extra + 1;
    }
    return 1;
}

static int digits(const uint8_t *p, int n, uint32_t *v) {
    uint32_t x = 0;
    for (int i = 0; i < n; i++) {
        if (p[i] < '0' || p[i] > '9') return 0;
        x = x * 10 + (p[i] - '0');
    }
    *v = x;
    return 1;
}

// Reads "HH:MM:SS,mmm" (a full stop is accepted too). Returns the number of characters, 0 on error.
static int read_time(const uint8_t *p, size_t left, uint32_t *ms) {
    uint32_t h, m, s, t;
    if (left < 12) return 0;
    if (!digits(p, 2, &h) || p[2] != ':' || !digits(p + 3, 2, &m) || p[5] != ':' ||
        !digits(p + 6, 2, &s) || (p[8] != ',' && p[8] != '.') || !digits(p + 9, 3, &t)) return 0;
    *ms = ((h * 60 + m) * 60 + s) * 1000 + t;
    return 12;
}

// Reads a timing line "start --> end" that starts at p. Returns the line's
// length up to the line end (without the line end), 0 if it is not a timing line.
static size_t read_time_row(const uint8_t *p, size_t n, uint32_t *start, uint32_t *end) {
    int a = read_time(p, n, start);
    if (!a) return 0;
    size_t j = (size_t)a;
    while (j < n && p[j] == ' ') j++;
    if (j + 3 > n || p[j] != '-' || p[j + 1] != '-' || p[j + 2] != '>') return 0;
    j += 3;
    while (j < n && p[j] == ' ') j++;
    int b = read_time(p + j, n - j, end);
    if (!b) return 0;
    j += (size_t)b;
    while (j < n && p[j] != '\n') j++;     // the rest of the line (e.g. positions) is skipped
    return j;
}

// Windows-1252 0x80-0x9F as Unicode (0 = undefined)
static const uint16_t cp1252[32] = {
    0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178 };

// Puts the character u as UTF-8. Returns the number of bytes.
static int write_utf8(uint32_t u, char *dst) {
    if (u < 0x80)  { dst[0] = (char)u; return 1; }
    if (u < 0x800) { dst[0] = (char)(0xC0 | (u >> 6)); dst[1] = (char)(0x80 | (u & 0x3F)); return 2; }
    dst[0] = (char)(0xE0 | (u >> 12)); dst[1] = (char)(0x80 | ((u >> 6) & 0x3F)); dst[2] = (char)(0x80 | (u & 0x3F));
    return 3;
}

// Copies a text line to dst as UTF-8. Windows-1252 is converted.
// tags = 1 removes <...> and {...}. Returns the number of bytes in dst.
static size_t copy_row(const uint8_t *p, size_t n, srt_encoding_t k, char *dst, size_t max, int tags) {
    size_t j = 0;
    char end_tag = 0;
    for (size_t i = 0; i < n && p[i] != '\r' && p[i] != '\n' && j + 4 < max; i++) {
        uint8_t c = p[i];
        if (tags) {
            if (end_tag) { if (c == end_tag) end_tag = 0; continue; }
            if (c == '<' || c == '{') {               // tag: only if it ends on the same line
                char s = c == '<' ? '>' : '}';
                size_t e = i + 1;
                while (e < n && p[e] != s && p[e] != '\n') e++;
                if (e < n && p[e] == s) { end_tag = s; continue; }
            }
        }
        if (k == SRT_WINDOWS1252 && c >= 0x80) {
            uint32_t u = c >= 0xA0 ? c : cp1252[c - 0x80];
            j += (size_t)write_utf8(u ? u : '?', dst + j);
        } else {
            dst[j++] = (char)c;
        }
    }
    dst[j] = 0;
    return j;
}

int srt_check(const uint8_t *data, size_t length, srt_info_t *info) {
    memset(info, 0, sizeof *info);
    const uint8_t *p = data;
    size_t n = length;
    if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) { p += 3; n -= 3; }   // BOM
    info->encoding = valid_utf8(p, n) ? SRT_UTF8 : SRT_WINDOWS1252;

    size_t i = 0;
    while (i < n) {
        uint32_t start, end;
        size_t r = read_time_row(p + i, n - i, &start, &end);
        if (r) {
            if (info->captions == 0) {
                info->first_ms = start;
                size_t t = i + r + 1;                     // the text starts on the next line
                if (t < n) copy_row(p + t, n - t, info->encoding,
                                       info->first_text, sizeof info->first_text, 1);
            }
            info->captions++;
            if (end > info->last_ms) info->last_ms = end;
        }
        while (i < n && p[i] != '\n') i++;   // next line
        i++;
    }
    return info->captions > 0 ? 0 : -1;
}

void srt_time_text(uint32_t ms, char dst[13]) {
    unsigned h = ms / 3600000u, m = ms / 60000u % 60u, s = ms / 1000u % 60u, t = ms % 1000u;
    if (h > 99) h = 99;
    snprintf(dst, 13, "%02u:%02u:%02u,%03u", h, m, s, t);
}

// Empty line (only whitespace)?
static int empty_row(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n && p[i] != '\n'; i++)
        if (p[i] != ' ' && p[i] != '\r' && p[i] != '\t') return 0;
    return 1;
}

// Gets the text after the timing line that ends at p (points to the line end)
static int get_text(const uint8_t *p, size_t n, srt_encoding_t k, char row[2][128]) {
    int count = 0;
    size_t i = 0;
    if (i < n && p[i] == '\n') i++;
    row[0][0] = row[1][0] = 0;
    while (i < n && !empty_row(p + i, n - i)) {
        char tmp[128];
        size_t l = copy_row(p + i, n - i, k, tmp, sizeof tmp, 1);
        // Remove whitespace at the start and end
        char *s = tmp;
        while (*s == ' ') s++;
        while (l > 0 && tmp[l - 1] == ' ') tmp[--l] = 0;
        if (*s) {
            if (count < 2) {
                snprintf(row[count], 128, "%s", s);
                count++;
            } else {                                  // third line and more: appended to row 2
                size_t r = strlen(row[1]);
                snprintf(row[1] + r, 128 - r, " %s", s);
            }
        }
        while (i < n && p[i] != '\n') i++;
        i++;
    }
    return count;
}

uint32_t srt_caption_at(const uint8_t *data, size_t length, srt_encoding_t k, uint32_t t_ms,
                        srt_markers_t *m, char row[2][128], int *count) {
    *count = 0;
    size_t i;
    if (m->pos == 0 || m->start_ms > t_ms) {                 // first search or backwards in time: start over
        m->pos = 0; m->start_ms = 0;
        i = (length >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) ? 3 : 0;
    } else {
        i = m->pos - 1;                                      // pos is stored as position + 1 (0 = none)
    }
    uint32_t found = 0, end_found = 0;
    size_t text_pos = 0;
    while (i < length) {
        uint32_t start, end;
        size_t r = read_time_row(data + i, length - i, &start, &end);
        if (r) {
            if (start > t_ms) break;                         // the file is sorted: the rest comes later
            m->pos = (uint32_t)i + 1; m->start_ms = start;
            found = (uint32_t)i + 1; end_found = end; text_pos = i + r;
        }
        while (i < length && data[i] != '\n') i++;
        i++;
    }
    if (!found || t_ms >= end_found) return 0;
    *count = get_text(data + text_pos, length - text_pos, k, row);
    return *count ? found : 0;
}

// ---- synced SRT file per disc side ----
static uint32_t side_time(uint32_t t, int32_t from, double rate) {
    double v = ((double)t - (double)from) / rate;
    return v <= 0 ? 0u : (uint32_t)(v + 0.5);
}

// A caption from data + *i (a timing line that starts in [from, to)) is written to dst + n. Returns the new n, or
// SIZE_MAX if it does not fit (n and *i unchanged). Lines that are not such a timing line are skipped (*i is moved).
static size_t one_caption(const uint8_t *data, size_t length, srt_encoding_t k, int32_t from, int64_t to, double rate,
                        size_t *i, uint32_t nr, uint8_t *dst, size_t n, size_t max, bool *wrote) {
    *wrote = false;
    uint32_t start, end;
    size_t r = read_time_row(data + *i, length - *i, &start, &end);
    if (!r || (int64_t)start < (int64_t)from || (int64_t)start >= to) {
        while (*i < length && data[*i] != '\n') (*i)++;
        (*i)++;
        return n;
    }
    size_t m = n;
    char a[13], b[13];
    srt_time_text(side_time(start, from, rate), a);
    srt_time_text(side_time(end, from, rate), b);
    char header[48];
    int hl = snprintf(header, sizeof header, "%lu\r\n%s --> %s\r\n", (unsigned long)nr, a, b);
    if (m + (size_t)hl >= max) return SIZE_MAX;
    if (dst) memcpy(dst + m, header, (size_t)hl);
    m += (size_t)hl;
    size_t j = *i + r;                                // the line end after the timing line
    if (j < length && data[j] == '\n') j++;
    while (j < length && !empty_row(data + j, length - j)) {
        char row[600];
        size_t l = copy_row(data + j, length - j, k, row, sizeof row, 0);
        if (m + l + 2 >= max) return SIZE_MAX;
        if (dst) { memcpy(dst + m, row, l); dst[m + l] = '\r'; dst[m + l + 1] = '\n'; }
        m += l + 2;
        while (j < length && data[j] != '\n') j++;
        j++;
    }
    if (m + 2 >= max) return SIZE_MAX;
    if (dst) { dst[m] = '\r'; dst[m + 1] = '\n'; }
    m += 2;
    *i = j;
    *wrote = true;
    return m;
}

long srt_export_part(const uint8_t *data, size_t length, srt_encoding_t k, int32_t from, int64_t to, double rate,
                       uint32_t *pos, uint32_t *count, uint8_t *dst, size_t max) {
    size_t i = *pos;
    if (i == 0 && length >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) i = 3;
    if (!dst) max = SIZE_MAX;
    if (rate <= 0) rate = 1.0;
    size_t n = 0;
    while (i < length) {
        bool wrote;
        size_t m = one_caption(data, length, k, from, to, rate, &i, *count + 1, dst, n, max, &wrote);
        if (m == SIZE_MAX) {
            if (n == 0) return -1;                   // the caption does not fit even on its own
            break;                                    // the next piece starts with the caption
        }
        n = m;
        if (wrote) (*count)++;
    }
    *pos = (uint32_t)(i < length ? i : length);
    return (long)n;
}
