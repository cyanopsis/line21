// The LED (GP16, pin 21) and the reset button (GP15, pin 20) on the box.
// The LED (one sequence for all states, always dim, no setting):
//   blink (1 Hz) = not connected to Wi-Fi (anything but LINK_UP), at startup and when the network is lost, until it is up,
//   steady light for 7 s when Wi-Fi has connected, then off,
//   fast blink (5 Hz) = the reset button is held in,
//   double blink every 1.5 s = the phone setup network is on.
// A short press (under 1 s) starts the phone setup network, or shows its password on the TV again.
// The button held in for 7 s (the LED then goes off, and you let go): factory reset of everything (settings, remote, Wi-Fi, web code, files and fingerprints).
// The button is also read directly at startup, before the settings are used.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define STATUS_LED_PIN 16
#define RESET_BUTTON_PIN 15

// Called first in main, before settings_load(): sets up the pins and does the factory reset if the button is held in
// at startup (7 s) or if it was requested before a restart. Core 1 must not be started.
// Returns true if the factory reset was done (main prints it once USB is running).
bool led_start(void);

// Called in core 0's loop: the LED sequence and the reset button (7 s gives restart and reset).
void led_tick(bool wifi_connected);
// Self test. While on, the LED blinks at 2.5 Hz (the held button's 5 Hz comes first).
void led_set_test(bool on);
