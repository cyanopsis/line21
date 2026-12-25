// Self test. See selftest.h. Runs on core 1.
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "selftest.h"
#include "settings.h"
#include "led.h"
#include "web.h"
#include "menu.h"

#define IDLE_US       120000000u   // the test ends after 2 min without a button
#define REFRESH_US     1000000u    // the values on the screen are read again every second

// The box's button is not tested (holding it 7 s erases everything: too risky)
enum { S_IMAGE, S_SIGNAL, S_REMOTE, S_LED, S_WIFI, S_RESULT, S_OFF };
#define STEPS 5                        // S_IMAGE..S_WIFI, shown as boxes from S_SIGNAL on
enum { R_NOT_RUN, R_OK, R_NO, R_SKIPPED };
static const char *const result_names[] = { "not run", "ok", "no", "skipped" };

static int step = S_OFF;
static uint64_t t_step, t_active, t_refresh;
static int r_remote, r_led;
static char remote_seen[48];          // the latest button from the remote, e.g. "Info" or "code 7B3D400C"
// What was seen, for the result line
static int seen_unstable = -1;
static int pic_seen = -2;             // picture sync as shown when step 2 was left (-2 = not reached)
static char seen_cc[12] = "-";
static int seen_high = -1;
// Wi-Fi is read only in selftest_tick (core 1's main loop): the Wi-Fi chip's driver must not be called from a web
// handler (the web page's remote buttons) or twice at once
static int32_t seen_rssi;
static bool seen_wifi, seen_rssi_ok;
static const char *seen_state = "not read";
static bool report_pending;           // the result line is printed by selftest_tick (it reads Wi-Fi first)
static bool back_pending;             // Back ended the test, the menu opens again on Self test

static void read_wifi(void) { seen_wifi = wifi_signal(&seen_rssi, &seen_rssi_ok, &seen_state); }

bool selftest_running(void) { return step != S_OFF; }

bool selftest_take_back(void) { bool b = back_pending; back_pending = false; return b; }

static void go(int s) {
    step = s;
    t_step = time_us_64();
    led_set_test(s == S_LED);                         // the LED blinks fast only in its own step
    if (s == S_WIFI) t_refresh = 0;                   // read at once (in selftest_tick)
}

void selftest_start(void) {
    r_remote = r_led = R_NOT_RUN;
    pic_seen = -2;
    remote_seen[0] = 0;
    t_active = time_us_64();
    printf("Self test: started\n");
    go(S_IMAGE);
}

static const char *rssi_word(int32_t r) { return r >= -60 ? "good" : r >= -72 ? "fair" : "weak"; }
static const char *rssi_word_tv(int32_t r) { return r >= -60 ? "Good" : r >= -72 ? "Fair" : "Weak"; }

static void report(void) {
    uint32_t ok, err;                                  // read now: the test can end before their steps
    web_cc_numbers(&ok, &err, &seen_high);
    seen_unstable = web_sync_unstable();
    snprintf(seen_cc, sizeof seen_cc, "%s", web_cc_state());
    read_wifi();
    char wifi[48];
    if (seen_wifi && seen_rssi_ok) snprintf(wifi, sizeof wifi, "connected, %ld dBm (%s)", (long)seen_rssi, rssi_word(seen_rssi));
    else if (seen_wifi) snprintf(wifi, sizeof wifi, "connected, signal not read");
    else snprintf(wifi, sizeof wifi, "%s", seen_state);
    char sync[32];
    if (seen_unstable < 0) snprintf(sync, sizeof sync, "no disc picture");
    else snprintf(sync, sizeof sync, "unstable %d of 10 s", seen_unstable);
    printf("Self test: picture sync %s, CC %s (run-in high %d %%), remote %s%s%s, light %s, Wi-Fi %s\n",
           seen_unstable == 0 ? "stable" : sync, seen_cc, seen_high, result_names[r_remote],
           remote_seen[0] ? " " : "", remote_seen, result_names[r_led], wifi);
}

static void finish(void) { report_pending = true; }

static void stop(void) {
    led_set_test(false);
    step = S_OFF;
}

bool selftest_button(uint32_t code, int k) {
    if (step == S_OFF) return false;
    t_active = time_us_64();
    if (step == S_REMOTE) {
        if (code) {                                        // any button on a remote counts, learned or not
            r_remote = R_OK;
            if (k >= 0) snprintf(remote_seen, sizeof remote_seen, "%s", settings_button_name(k));
            else snprintf(remote_seen, sizeof remote_seen, "code %08lX", (unsigned long)code);
        }
        // Only OK does something here. Back and Menu are buttons to try like the others
        if (k == BUTTON_OK) {
            if (r_remote == R_NOT_RUN) r_remote = R_SKIPPED;   // OK from the web page
            go(S_LED);
        }
        return true;
    }
    if (k < 0) return false;
    if (k == BUTTON_MENU) {                                // Menu ends the test (not in the remote step)
        if (step != S_RESULT) finish();
        stop();
        return true;
    }
    // Back goes back to the menu.
    // Not in the LED step, where Back answers "no", or in the remote step (above)
    if (k == BUTTON_BACK && step != S_LED) {
        if (step != S_RESULT) finish();
        stop();
        back_pending = true;
        return true;
    }
    switch (step) {
        case S_LED:                                        // the question: OK yes, Back no
            if (k == BUTTON_OK) { r_led = R_OK; go(S_WIFI); return true; }
            if (k == BUTTON_BACK) { r_led = R_NO; go(S_WIFI); return true; }
            return false;
        case S_RESULT:
            if (k == BUTTON_OK) { stop(); return true; }
            return false;
        default:
            if (k == BUTTON_OK) {
                if (step == S_SIGNAL) pic_seen = seen_unstable;   // the verdict uses what the step showed
                if (step == S_WIFI) { finish(); go(S_RESULT); }
                else go(step + 1);
                return true;
            }
            return false;
    }
}

bool selftest_tick(void) {
    if (report_pending) { report_pending = false; report(); return true; }
    if (step == S_OFF) return false;
    uint64_t now = time_us_64();
    if (menu_learn_running() || menu_panel_open()) {     // remote setup or the Wi-Fi list started meanwhile: they need the TV
        printf("Self test: ended (remote setup or the Wi-Fi list started)\n");
        stop();
        return true;
    }
    if (now - t_active > IDLE_US) {
        printf("Self test: ended after 2 min without a button\n");
        if (step != S_RESULT) report();
        stop();
        return true;
    }
    if ((step == S_SIGNAL || step == S_WIFI) && now - t_refresh >= REFRESH_US) {
        t_refresh = now;
        if (step == S_WIFI) read_wifi();
        return true;
    }
    return false;
}

// "Captions: Good" instead of CC's state and run-in percentage (42 % can be read as failing).
// Good = found with the run-in level inside the web page's band (35-65 %), Fair = found outside it
static const char *captions_word(void) {
    if (!strcmp(seen_cc, "found")) return seen_high < 0 || (seen_high >= 35 && seen_high <= 65) ? "Good" : "Fair";
    if (!strcmp(seen_cc, "weak")) return "Weak";
    if (!strcmp(seen_cc, "none")) return "None";
    return "Searching…";
}

static void capitalized(char *dst, size_t n, const char *s) {
    snprintf(dst, n, "%s", s);
    if (dst[0] >= 'a' && dst[0] <= 'z') dst[0] = (char)(dst[0] - 'a' + 'A');
}

// The verdict on the result screen: failed first, then what was not done, else all passed
static void verdict(char row1[128]) {
    const char *failed[2]; int nf = 0;
    const char *undone[3]; int nu = 0;
    if (pic_seen > 0) failed[nf++] = "Picture";
    else if (pic_seen < 0) undone[nu++] = "picture";
    if (r_remote != R_OK) undone[nu++] = "remote";
    if (r_led == R_NO) { failed[nf] = nf ? "light" : "Light"; nf++; }
    else if (r_led != R_OK) undone[nu++] = "light";
    if (nf == 2) snprintf(row1, 128, "%s and %s failed", failed[0], failed[1]);
    else if (nf == 1) snprintf(row1, 128, "%s failed", failed[0]);
    else if (nu == 0) snprintf(row1, 128, "All tests passed");
    else {
        int n = snprintf(row1, 128, "Not done: %s", undone[0]);
        for (int i = 1; i < nu && n < 128; i++) n += snprintf(row1 + n, 128 - n, ", %s", undone[i]);
    }
}

int selftest_step(void) { return step >= S_SIGNAL && step <= S_WIFI ? step : -1; }   // boxes 0..STEPS-1
int selftest_steps(void) { return STEPS; }

int selftest_view(char row1[128], char row2[128]) {
    switch (step) {
        case S_OFF: return 0;
        case S_IMAGE: return 2;
        case S_SIGNAL: {
            uint32_t ok, err;
            web_cc_numbers(&ok, &err, &seen_high);
            seen_unstable = web_sync_unstable();
            snprintf(seen_cc, sizeof seen_cc, "%s", web_cc_state());
            if (seen_unstable < 0) snprintf(row1, 128, "Picture sync: No disc picture");
            else if (seen_unstable == 0) snprintf(row1, 128, "Picture sync: Stable");
            else snprintf(row1, 128, "Picture sync: Unstable (%d of 10 s)", seen_unstable);
            snprintf(row2, 128, "Captions: %s · OK next", captions_word());
            return 1;
        }
        case S_REMOTE:
            if (remote_seen[0]) snprintf(row1, 128, "Remote: %s", remote_seen);
            else snprintf(row1, 128, "Press any button on the remote");
            snprintf(row2, 128, "OK next");
            return 1;
        case S_LED:
            snprintf(row1, 128, "Is Line21's light blinking fast?");
            snprintf(row2, 128, "OK yes · Back no");
            return 1;
        case S_WIFI: {
            char st[48];
            capitalized(st, sizeof st, seen_state);
            if (t_refresh < t_step) snprintf(row1, 128, "Wi-Fi: Checking…");
            else if (seen_wifi && seen_rssi_ok) snprintf(row1, 128, "Wi-Fi: %ld dBm, %s", (long)seen_rssi, rssi_word_tv(seen_rssi));
            else if (seen_wifi) snprintf(row1, 128, "Wi-Fi: Connected, signal not read");
            else snprintf(row1, 128, "Wi-Fi: %s", st);
            snprintf(row2, 128, "OK next");
            return 1;
        }
        case S_RESULT: {
            verdict(row1);
            if (report_pending) snprintf(row2, 128, "OK close");
            else if (seen_wifi && seen_rssi_ok) snprintf(row2, 128, "Wi-Fi: %s · OK close", rssi_word_tv(seen_rssi));
            else if (seen_wifi) snprintf(row2, 128, "Wi-Fi: Connected · OK close");
            else snprintf(row2, 128, "Wi-Fi: Not connected · OK close");
            return 1;
        }
    }
    return 0;
}
