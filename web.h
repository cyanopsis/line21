// Web server for Line21 . Runs on core 1 with lwIP.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Starts the server on port 80. Called when Wi-Fi has got an address.
void web_start(void);

// Defined in line21.c:
// true when CC has been found on the disc
bool web_cc_found(void);
// The CC signal for the user: "searching", "found", "weak" or "none", and the latest second's accepted and
// failed reads (locked) and how much of the run-in lies above the CC threshold (%, -1 = not measured)
const char *web_cc_state(void);
void web_cc_numbers(uint32_t *ok, uint32_t *err, int *high_pct);
// Seconds of the last 10 with an unsteady picture sync (the picture sync check in Advanced, the self test and the log), -1 = no disc picture
int web_sync_unstable(void);
