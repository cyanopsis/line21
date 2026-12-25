// The parts of the simulator (tests/sim/README.md).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "disc_log.h"

#define SIM_FIELD_US 16683u          // one NTSC field

// sim_net.c: Line21's web server on the computer's own sockets, only reachable from this computer
extern int sim_port;                 // 0 = any free port; the port in use after web_start
void sim_net(void);                  // handles what has arrived; never waits
void sim_net_wait(int ms);           // waits for a connection, data or a command, at most ms

// sim_deck.c: the LaserDisc player (called the deck here, because player.c is Line21's own clock and subtitles)
typedef enum { DECK_OFF, DECK_STOP, DECK_START, DECK_PLAY, DECK_PAUSE, DECK_SEARCH, DECK_SCAN, DECK_END } deck_state_t;
typedef struct {
    bool sync;                       // the player sends a video signal
    bool disc_picture;               // the picture is the disc's, not the player's own
    bool cc_line;                    // line 21 of this field holds captions (field A only)
    uint8_t b1, b2;                  // its two bytes, with parity
} deck_field_t;
typedef struct { double lo, hi; } range_t;   // each time a value between them
extern range_t deck_start_s, deck_search_s, deck_tail_s, deck_off_sync_s, deck_overlap_s, deck_press_s, deck_stop_s, deck_resume_s, deck_skip_s;
extern range_t deck_step_ms, deck_begin_ms, deck_scan_speed, deck_cav;
extern range_t deck_cc_bad, deck_cc_lost;    // share of caption lines with a parity error, or that cannot be read
bool deck_load(const char *srt_file);            // the disc's captions, in film time
bool deck_sides(const char *starts);         // where each side starts in the film, in seconds: "0 3600"
bool deck_command(const char *name, double value);   // false: the player has no such button, or it does nothing now
void deck_seed(uint32_t seed);
void deck_field(uint64_t now, int kind, deck_field_t *f);   // the next field from the player
const char *deck_state_name(void);
const char *deck_shows(void);        // what the TV shows besides Line21's text, in words
int deck_side(void);                 // from 1
double deck_film_ms(void);           // the place in the film
