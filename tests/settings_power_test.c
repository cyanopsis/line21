// Power loss and flash errors in settings.c, with the flash simulator.
// The settings (L21B) and the Wi-Fi record (L21W) are in two copies. A save is cut at every flash
// step, and in a second pass each step fails instead. After a restart (settings_load) the settings must be the old ones
// or the new ones, and the Wi-Fi record, the PIN and the setup network's password must still be there. A new Line21 (no
// copy) gets its first copy from the defaults (settings_first_copy). See files_power_test.c for KNOWN.
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include "pico/stdlib.h"
#include "files.h"
#include "settings.h"

int font_count(void) { return 3; }                    // stubs for what settings.c calls outside itself
void disc_log_quiet(bool on) { (void)on; }
char __flash_binary_end;

static int failures, known_left;
static uint8_t before[SIM_FLASH_SIZE];
static char pin[8], ap[16];

static void check(const char *name, int bad, int total, const char *known) {
    if (!known) {
        printf("%-5s %s (%d of %d steps wrong)\n", bad ? "FAIL" : "PASS", name, bad, total);
        if (bad) failures++;
    } else if (bad) {
        printf("KNOWN %s: %d of %d steps wrong. %s\n", name, bad, total, known);
        known_left++;
    } else {
        printf("FAIL  %s: listed as a known fault but it no longer happens: move it to the checked list\n", name);
        failures++;
    }
}

// settings_load prints what it found, and on a computer a warning about the firmware's size (a host address): the
// lines are not part of the test, so they go to /dev/null
static void load(void) {
    fflush(stdout);
    int keep = dup(1), null = open("/dev/null", O_WRONLY);
    dup2(null, 1);
    settings_load();
    fflush(stdout);
    dup2(keep, 1); close(keep); close(null);
}

static int (*op_fn)(void);
static int op_ret;
static int run(long k, bool fail) {
    memcpy(sim_flash, before, SIM_FLASH_SIZE);
    load();
    sim_reset_counts();
    sim_cut_at = fail ? -1 : k;
    sim_fail_at = fail ? k : -1;
    if (setjmp(sim_power)) { sim_cut_at = -1; return 1; }
    op_ret = op_fn();
    sim_cut_at = sim_fail_at = -1;
    return 0;
}

static int op_save(void) { settings.line = 120; return settings_save(); }
static int op_wifi(void) { return wifi_record_save("Other network", "secret-new"); }

// After a restart: old (line 100, Home) or new, with the PIN and the password unchanged
static bool restart_ok(bool wifi_may_change) {
    memset(&settings, 0, sizeof settings);
    load();
    const wifi_record_t *w = wifi_record();
    bool wifi = w && (!strcmp(w->name, "Home") || (wifi_may_change && !strcmp(w->name, "Other network")));
    return (settings.line == 100 || settings.line == 120) && wifi &&
           !strcmp(settings.web_code, pin) && !strcmp(settings.ap_password, ap);
}
static bool ok_save(void) { return restart_ok(false); }
static bool ok_wifi(void) { return restart_ok(true); }

static void scenario(const char *name, int (*op)(void), bool (*ok)(void), const char *known) {
    op_fn = op;
    int bad = 0, total = 0;
    for (long k = 0; run(k, false); k++) { total++; if (!ok()) bad++; }
    char n[96];
    snprintf(n, sizeof n, "%s, power cut", name);
    check(n, bad, total, known);
    // a step that fails (core 0 did not pause): written again from the same image, so all must be well
    int fbad = 0;
    for (long k = 0; k < 6; k++) { run(k, true); if (op_ret != 0 || !ok()) fbad++; }
    snprintf(n, sizeof n, "%s, one flash step fails", name);
    check(n, fbad, 6, NULL);
}

int main(void) {
    memset(sim_flash, 0xFF, SIM_FLASH_SIZE);
    settings_allow_writes();
    load();                                            // first start: defaults, a new PIN and password
    settings.line = 100;
    if (settings_save() || wifi_record_save("Home", "secret-home")) { printf("FAIL  setup\n"); return 1; }
    memcpy(pin, settings.web_code, sizeof pin); memcpy(ap, settings.ap_password, sizeof ap);
    memcpy(before, sim_flash, SIM_FLASH_SIZE);
    if (!restart_ok(false)) { printf("FAIL  setup: the settings did not survive a restart\n"); return 1; }

    scenario("settings_save", op_save, ok_save, NULL);
    scenario("wifi_record_save", op_wifi, ok_wifi, NULL);
    // a few saves in a row: the two copies take turns, the newest is read
    memcpy(sim_flash, before, SIM_FLASH_SIZE); load();
    bool turns = true;
    for (int i = 0; i < 5; i++) {
        settings.line = (int16_t)(110 + i);
        turns = turns && settings_save() == 0;
        memset(&settings, 0, sizeof settings); load();
        turns = turns && settings.line == 110 + i;
    }
    printf("%-5s Five saves in a row: the newest is read every time\n", turns ? "PASS" : "FAIL");
    if (!turns) failures++;

    // A new Line21 (or after a factory reset): no copy, so the defaults with a new PIN; the first copy keeps them, and
    // nothing is written before (no format before B is read any more)
    memset(sim_flash, 0xFF, SIM_FLASH_SIZE);
    memset(&settings, 0, sizeof settings); load();
    char pin_new[8]; memcpy(pin_new, settings.web_code, sizeof pin_new);
    bool untouched = settings.line == SETTINGS_LINE_DEFAULT && !wifi_record();
    for (uint32_t i = 0; i < SIM_FLASH_SIZE && untouched; i++) untouched = sim_flash[i] == 0xFF;
    bool first = untouched && settings_first_copy() == 0 && settings_first_copy() == 0;
    memset(&settings, 0, sizeof settings); load();
    first = first && !strcmp(settings.web_code, pin_new) && settings.line == SETTINGS_LINE_DEFAULT && !wifi_record();
    printf("%-5s A new Line21: defaults, the first copy keeps the new PIN, no Wi-Fi record\n", first ? "PASS" : "FAIL");
    if (!first) failures++;
    // the first copy cut at every flash step: after the restart there is a whole copy or none, and the next try (at
    // most one more write) gives a copy that keeps its PIN over a restart
    int cut_bad = 0, cut_total = 0;
    for (long k = 0; ; k++) {
        memset(sim_flash, 0xFF, SIM_FLASH_SIZE);
        memset(&settings, 0, sizeof settings); load();
        sim_reset_counts(); sim_cut_at = k; sim_fail_at = -1;
        bool cut = setjmp(sim_power) != 0;
        if (!cut) { settings_first_copy(); sim_cut_at = -1; break; }
        sim_cut_at = -1; cut_total++;
        memset(&settings, 0, sizeof settings); load();
        bool fine = settings.line == SETTINGS_LINE_DEFAULT && !wifi_record() && settings_first_copy() == 0;
        char p1[8]; memcpy(p1, settings.web_code, sizeof p1);
        memset(&settings, 0, sizeof settings); load();
        if (!fine || strcmp(settings.web_code, p1) || settings_first_copy() != 0) cut_bad++;
    }
    check("settings_first_copy, power cut", cut_bad, cut_total, NULL);

    printf("%s: %d failed, %d known faults still there\n", failures ? "FAILED" : "OK", failures, known_left);
    return failures != 0;
}
