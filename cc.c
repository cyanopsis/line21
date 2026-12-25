// Closed captions (EIA/CEA-608, line 21) for the subtitle box. See cc.h.
//
// Line 21 per EIA-608: clock run-in (7 cycles of 503.5 kHz) starting about 10.5 us
// after the line sync, three start bits 0 0 1, then two characters of 7 bits + odd
// parity, least significant bit first. One bit is 1.986 us.
#include <string.h>
#include "cc.h"

// ---------- Step 1: samples to bytes ----------

static inline int sample_bit(const uint32_t *s, int i) {
    return (s[i >> 5] >> (i & 31)) & 1;
}

static inline bool odd_parity(uint8_t b) {
    b ^= b >> 4; b ^= b >> 2; b ^= b >> 1;
    return b & 1;
}

bool cc_has_runin(const uint32_t *s) {
    // Run-in lies about 10.5-23.4 us after the line sync. Sampling starts at 8 us
    // and takes 0.248 us per sample, so run-in lands roughly on samples 10-62.
    int rising = 0;
    for (int i = 1; i < 90; i++)
        if (sample_bit(s, i) && !sample_bit(s, i - 1)) rising++;
    return rising >= 5;
}

void cc_runin_balance(const uint32_t *s, uint32_t *high, uint32_t *total) {
    // Whole cycles from the first rising edge to the last one in the run-in (7 cycles, 8 samples each). A gap of more
    // than 12 samples ends the run-in once 5 edges are found, so that the start bits (two zeros, then the third start bit)
    // are never counted; with fewer edges the count starts again (edges before the run-in, e.g. from the color burst).
    int first = -1, last = -1, rising = 0;
    for (int i = 1; i < 90; i++) {
        if (!sample_bit(s, i) || sample_bit(s, i - 1)) continue;
        if (first >= 0 && i - last > 12) {
            if (rising >= 5) break;
            first = -1; rising = 0;
        }
        if (first < 0) first = i;
        last = i;
        if (++rising == 7) break;
    }
    if (rising < 5) return;
    uint32_t h = 0;
    for (int i = first; i < last; i++) h += (uint32_t)sample_bit(s, i);
    *high += h;
    *total += (uint32_t)(last - first);
}

cc_line_t cc_read_line(const uint32_t *s, uint8_t *b1, uint8_t *b2) {
    if (!cc_has_runin(s)) return CC_NO_RUNIN;
    // The third start bit (1) comes after two zeros (16 samples), nominally at sample 78
    int s3 = -1, zeros = 0;
    for (int i = 40; i < 120; i++) {
        if (!sample_bit(s, i)) zeros++;
        else {
            if (zeros >= 10) { s3 = i; break; }
            zeros = 0;
        }
    }
    if (s3 < 0 || !sample_bit(s, s3 + CC_SAMPLES_PER_BIT / 2)) return CC_NO_START;
    uint16_t bits = 0;
    for (int k = 0; k < 16; k++) {
        int middle = s3 + CC_SAMPLES_PER_BIT * (k + 1) + CC_SAMPLES_PER_BIT / 2;
        if (middle >= CC_SAMPLES) return CC_NO_START;
        if (sample_bit(s, middle)) bits |= (uint16_t)(1u << k);
    }
    *b1 = bits & 0xFF;
    *b2 = bits >> 8;
    return (odd_parity(*b1) && odd_parity(*b2)) ? CC_OK : CC_PARITY_ERROR;
}

// ---------- Step 2: bytes to text memory ----------

#define ROWS 15
#define COLUMNS 32
typedef enum { POPON, ROLLUP, PAINTON, TEXTMODE } mode_t;

static uint16_t mem[2][ROWS][COLUMNS];   // character codes (Unicode), 0 = empty
static int shown_mem = 0;                           // which memory is shown
static mode_t mode = POPON;
static int row = ROWS - 1, col = 0;
static int rollup_rows = 2;
static int channel = 1;                         // channel for incoming characters
static uint16_t prev_control = 0;            // to skip doubled control codes
static uint8_t damaged[2];                     // Something was lost while the memory's text was written (the causes, CC_DAMAGE_*)

// The basic table differs from ASCII in a few places
static uint16_t basic_char(uint8_t c) {
    switch (c) {
        case 0x2A: return 0x00E1;  // á
        case 0x5C: return 0x00E9;  // é
        case 0x5E: return 0x00ED;  // í
        case 0x5F: return 0x00F3;  // ó
        case 0x60: return 0x00FA;  // ú
        case 0x7B: return 0x00C7;  // Ç
        case 0x7C: return 0x00F7;  // ÷
        case 0x7D: return 0x00D1;  // Ñ
        case 0x7E: return 0x00F1;  // ñ
        case 0x7F: return 0x25A0;  // ■
        default:   return c;
    }
}

// Special characters 0x11 0x30-0x3F
static const uint16_t special[16] = {
    0x00AE, 0x00B0, 0x00BD, 0x00BF, 0x2122, 0x00A2, 0x00A3, 0x266A,
    0x00E0, 0x0020, 0x00E8, 0x00E2, 0x00EA, 0x00EE, 0x00F4, 0x00FB,
};
// Extended characters 0x12 0x20-0x3F and 0x13 0x20-0x3F (box-drawing characters are shown as spaces)
static const uint16_t extended12[32] = {
    0x00C1, 0x00C9, 0x00D3, 0x00DA, 0x00DC, 0x00FC, 0x2018, 0x00A1,
    0x002A, 0x2019, 0x2014, 0x00A9, 0x2120, 0x2022, 0x201C, 0x201D,
    0x00C0, 0x00C2, 0x00C7, 0x00C8, 0x00CA, 0x00CB, 0x00EB, 0x00CE,
    0x00CF, 0x00EF, 0x00D4, 0x00D9, 0x00F9, 0x00DB, 0x00AB, 0x00BB,
};
static const uint16_t extended13[32] = {
    0x00C3, 0x00E3, 0x00CD, 0x00CC, 0x00EC, 0x00D2, 0x00F2, 0x00D5,
    0x00F5, 0x007B, 0x007D, 0x005C, 0x005E, 0x005F, 0x007C, 0x007E,
    0x00C4, 0x00E4, 0x00D6, 0x00F6, 0x00DF, 0x00A5, 0x00A4, 0x00A6,
    0x00C5, 0x00E5, 0x00D8, 0x00F8, 0x0020, 0x0020, 0x0020, 0x0020,
};

// The row in a preamble address code: first byte 0x10-0x17, bit 5 in the second byte
static int pac_row(uint8_t c1, uint8_t c2) {
    static const int8_t table[8][2] = {
        {10, 10}, {0, 1}, {2, 3}, {11, 12}, {13, 14}, {4, 5}, {6, 7}, {8, 9}
    };
    return table[c1 & 0x07][(c2 & 0x20) ? 1 : 0];
}

static bool write_to_shown(void) { return mode == ROLLUP || mode == PAINTON; }

static bool write_chr(uint16_t chr) {
    if (mode == TEXTMODE) return false;
    int m = write_to_shown() ? shown_mem : 1 - shown_mem;
    if (col < COLUMNS) mem[m][row][col++] = chr;
    return m == shown_mem;
}

static void clear_mem(int m) { memset(mem[m], 0, sizeof mem[m]); damaged[m] = 0; }

// A character or a whole CC line was lost. The memory being written right now is marked as damaged.
// With the cause. A lost line only counts in the middle of a text (the memory already has characters), not
// between captions, where a lost line cannot have removed anything.
static bool has_text(int m) {
    for (int r = 0; r < ROWS; r++) for (int k = 0; k < COLUMNS; k++) if (mem[m][r][k]) return true;
    return false;
}
static void mark_damaged(uint8_t reason) {
    if (mode == TEXTMODE || channel != 1) return;
    int m = write_to_shown() ? shown_mem : 1 - shown_mem;
    if (reason == CC_DAMAGE_DROPPED && !has_text(m)) return;
    damaged[m] |= reason;
}
void cc_dropped(void) { mark_damaged(CC_DAMAGE_DROPPED); }
uint8_t cc_damaged(void) { return damaged[shown_mem]; }

void cc_reset(void) {
    memset(mem, 0, sizeof mem);
    damaged[0] = damaged[1] = 0;
    mode = POPON; row = ROWS - 1; col = 0; channel = 1; prev_control = 0;
}

static bool control_code(uint8_t c1, uint8_t c2) {
    if ((c1 == 0x14 || c1 == 0x15) && c2 >= 0x20 && c2 <= 0x2F) {
        switch (c2) {
            case 0x20: mode = POPON; return false;                       // RCL
            case 0x21:                                                     // BS
                if (col > 0) {
                    col--;
                    int m = write_to_shown() ? shown_mem : 1 - shown_mem;
                    mem[m][row][col] = 0;
                    return m == shown_mem;
                }
                return false;
            case 0x24: {                                                   // DER
                int m = write_to_shown() ? shown_mem : 1 - shown_mem;
                for (int k = col; k < COLUMNS; k++) mem[m][row][k] = 0;
                return m == shown_mem;
            }
            case 0x25: case 0x26: case 0x27:                               // RU2-RU4
                rollup_rows = c2 - 0x23;
                if (mode != ROLLUP) { cc_reset(); mode = ROLLUP; rollup_rows = c2 - 0x23; return true; }
                return false;
            case 0x29: mode = PAINTON; return false;                      // RDC
            case 0x2A: case 0x2B: mode = TEXTMODE; return false;          // TR, RTD
            case 0x2C: clear_mem(shown_mem); return true;                     // EDM
            case 0x2D:                                                     // CR
                if (mode == ROLLUP) {
                    int top_row = row - rollup_rows + 1;
                    if (top_row < 0) top_row = 0;
                    for (int r = top_row; r < row; r++)
                        memcpy(mem[shown_mem][r], mem[shown_mem][r + 1], sizeof mem[shown_mem][r]);
                    memset(mem[shown_mem][row], 0, sizeof mem[shown_mem][row]);
                    col = 0;
                    damaged[shown_mem] = 0;                                       // new row in roll-up
                    return true;
                }
                return false;
            case 0x2E: clear_mem(1 - shown_mem); return false;                // ENM
            case 0x2F: shown_mem = 1 - shown_mem; mode = POPON; return true;          // EOC
            default: return false;                                         // FON etc.
        }
    }
    if (c1 == 0x17 && c2 >= 0x21 && c2 <= 0x23) {                        // TO1-TO3
        col += c2 - 0x20;
        if (col >= COLUMNS) col = COLUMNS - 1;
        return false;
    }
    if (c1 == 0x11 && c2 >= 0x30 && c2 <= 0x3F) return write_chr(special[c2 - 0x30]);
    if ((c1 == 0x12 || c1 == 0x13) && c2 >= 0x20 && c2 <= 0x3F) {
        // An extended character replaces the character before it (sent as a fallback)
        if (col > 0) col--;
        return write_chr(c1 == 0x12 ? extended12[c2 - 0x20] : extended13[c2 - 0x20]);
    }
    if (c1 == 0x11 && c2 >= 0x20 && c2 <= 0x2F) return write_chr(' ');      // mid-row code = space
    if (c2 >= 0x40 && c2 <= 0x7F) {                                       // PAC
        row = pac_row(c1, c2);
        col = (c2 & 0x10) ? ((c2 & 0x0E) >> 1) * 4 : 0;
        return false;
    }
    return false;
}

bool cc_feed(uint8_t b1, uint8_t b2) {
    bool p1 = odd_parity(b1), p2 = odd_parity(b2);
    uint8_t c1 = b1 & 0x7F, c2 = b2 & 0x7F;
    if (c1 == 0 && c2 == 0) return false;                   // empty pair
    if (c1 >= 0x10 && c1 <= 0x1F) {                         // control code
        if (!p1 || !p2) { prev_control = 0; return false; }
        uint16_t par = (uint16_t)((c1 << 8) | c2);
        if (par == prev_control) { prev_control = 0; return false; }   // repeat
        prev_control = par;
        channel = (c1 & 0x08) ? 2 : 1;
        if (channel != 1) return false;                       // only CC1 is shown
        return control_code(c1 & ~0x08, c2);
    }
    prev_control = 0;
    if (c1 < 0x10) return false;                            // XDS data, not used
    if (channel != 1) return false;
    bool changed = false;
    if (!p1 || (!p2 && c2)) mark_damaged(CC_DAMAGE_PARITY);   // a character with a parity error is skipped
    if (p1 && c1 >= 0x20) changed |= write_chr(basic_char(c1));
    if (p2 && c2 >= 0x20) changed |= write_chr(basic_char(c2));
    return changed;
}

// ---------- Step 3: text memory to rows ----------

static bool upper(uint16_t c)  { return (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7); }
static bool is_lower(uint16_t c)   { return (c >= 'a' && c <= 'z') || (c >= 0xDF && c <= 0xFF && c != 0xF7); }
static bool letter(uint16_t c) { return upper(c) || is_lower(c); }
static uint16_t to_lower(uint16_t c) { return upper(c) ? (uint16_t)(c + 0x20) : c; }
static uint16_t to_upper(uint16_t c) {
    if (c >= 'a' && c <= 'z') return (uint16_t)(c - 0x20);
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return (uint16_t)(c - 0x20);
    return c;
}

static int utf8(uint16_t c, char *dst) {
    if (c < 0x80)  { dst[0] = (char)c; return 1; }
    if (c < 0x800) { dst[0] = (char)(0xC0 | (c >> 6)); dst[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    dst[0] = (char)(0xE0 | (c >> 12)); dst[1] = (char)(0x80 | ((c >> 6) & 0x3F));
    dst[2] = (char)(0x80 | (c & 0x3F)); return 3;
}

int cc_text(char dst[2][128], bool caps) {
    // Collect the rows that have text, from top to bottom
    uint16_t rows[ROWS][COLUMNS + 1];
    int count = 0, lower_n = 0, upper_n = 0;
    for (int r = 0; r < ROWS; r++) {
        int first = -1, last = -1;
        for (int k = 0; k < COLUMNS; k++) {
            uint16_t c = mem[shown_mem][r][k];
            if (c && c != ' ') { if (first < 0) first = k; last = k; }
        }
        if (first < 0) continue;
        int n = 0;
        for (int k = first; k <= last; k++) {
            uint16_t c = mem[shown_mem][r][k] ? mem[shown_mem][r][k] : ' ';
            if (upper(c)) upper_n++;
            if (is_lower(c)) lower_n++;
            rows[count][n++] = c;
        }
        rows[count][n] = 0;
        count++;
    }
    int start = count > 2 ? count - 2 : 0;
    // Turns all-caps text into normal case: capital letter at the start of a sentence and in the word "I"
    bool redo = !caps && lower_n == 0 && upper_n >= 2;
    bool sentence_start = true;
    int out_count = 0;
    for (int r = start; r < count; r++) {
        uint16_t *t = rows[r];
        int n = 0;
        for (int k = 0; t[k]; k++) {
            uint16_t c = t[k];
            if (redo) {
                if (letter(c)) {
                    bool lone_i = (c == 'I') && (k == 0 || !letter(t[k - 1])) && !letter(t[k + 1]);
                    c = (sentence_start || lone_i) ? to_upper(c) : to_lower(c);
                    sentence_start = false;
                } else if (c == '.' || c == '!' || c == '?') {
                    sentence_start = true;
                }
            }
            if (n < 124) n += utf8(c, &dst[out_count][n]);
        }
        dst[out_count][n] = 0;
        out_count++;
    }
    return out_count;
}
