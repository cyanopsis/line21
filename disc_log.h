// The Line21 log. Core 0 samples lines 11-21 and three
// lines in the picture in every field and leaves a summary per field in a queue. Core 1 writes what changes to a text
// log in the shared buffer and saves the log as files (line21-log-....txt), which are downloaded from the web page.
// A report first, the RV numbers every second, and everything printed to the Serial Monitor.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "pico/util/queue.h"

#define VBI_LINES    11     // lines 11-21 in every field
#define VBI_FIRST    11     // line no. of the first sample (l = 0)
#define LIGHT_LINES   3      // lines 60, 140 and 220

typedef struct {
    uint64_t t_us;                  // when the field started (time_us_64)
    uint8_t  kind;                   // 0 = field A, 1 = field B
    char     cls[VBI_LINES];     // KLASS_... in biphase.h
    uint32_t code[VBI_LINES];       // the biphase code when cls is CLASS_BIPHASE
    uint8_t  light[LIGHT_LINES];     // share of light, 0-100 %
    uint8_t  cc;                    // 0 = no CC read, 1 = run-in but error, 2 = byte pair OK
    int8_t   cc_line;              // locked CC line (l, 0-10) or -1 while CC is searched for
    uint8_t  cc_type;                // the field where CC is locked
    uint8_t  disc_picture;              // core 0 sees a disc picture
} field_t;

extern queue_t disc_log_queue;         // core 0 puts, core 1 reads
extern volatile bool disc_log_on;   // core 0 only puts in the queue when the log is on

typedef struct {
    bool     pa;
    uint32_t seconds;
    uint32_t byte, max;
    int      part;                   // 1, 2, ... if the log has been split into several files
    int      marks;
    char     latest_file[64];       // last saved log file ("" if none)
} disc_log_info_t;

void disc_log_init(void);           // before core 1 is started
bool disc_log_start(void);         // false if the buffer is busy
void disc_log_stop(void);         // saves the log
void disc_log_mark(const char *text);   // a mark in the log: what you did with the player
void disc_log_note(const char *text);    // an event from the box itself, e.g. the clock
void disc_log_tick(void);           // called often from core 1
void disc_log_get_info(disc_log_info_t *info);
// While true, what core 1 prints does not go into the log (the status line, kept only once a minute)
void disc_log_quiet(bool quiet);

// Defined in line21.c: the latest second's RV numbers for the log's S line
const char *log_rv_text(void);
