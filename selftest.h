// Self test: the last item in the TV menu. Runs on core 1, steered by the menu's buttons.
// Steps: 1 test image (8 levels of red, green, blue and white, and a black fast-blanking box), 2 picture sync and CC,
// 3 the remote, 4 the LED, 5 Wi-Fi, then the result (the box's button is not tested; holding it erases all). The result is printed to the Serial
// Monitor (and so lands in the Line21 log) as one line starting "Self test:".
#pragma once
#include <stdbool.h>
#include <stdint.h>

void selftest_start(void);
bool selftest_running(void);
// A button while the test runs. code = the remote's code (0 from the web page), k = BUTTON_... or -1 if not learned.
// Returns true if the TV should be redrawn.
bool selftest_button(uint32_t code, int k);
// True once after Back ended the test; the menu then opens again on Self test
bool selftest_take_back(void);
// Called often from core 1: timeouts, the box's button and the values that change. True = redraw.
bool selftest_tick(void);
// What the TV shows: 0 = the test is not running, 1 = the two rows (the menu's panel), 2 = the test image
int selftest_view(char row1[128], char row2[128]);
// The step shown as boxes under the rows (0..selftest_steps()-1), or -1 (test image and result: no boxes)
int selftest_step(void);
int selftest_steps(void);

// Defined in line21.c: Wi-Fi for the test. Returns true if connected; *rssi_ok false if the signal could not be read.
// *state = the link's state. Talks to the Wi-Fi chip: only from core 1's main loop, never from a web handler.
bool wifi_signal(int32_t *rssi, bool *rssi_ok, const char **state);
