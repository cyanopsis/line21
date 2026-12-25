// The LED (GP16, pin 21) and the reset button (GP15, pin 20). See led.h.
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "hardware/clocks.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "led.h"
#include "files.h"
#include "ap.h"

#define PWM_TOP      999u                    // 1000 steps, about 1 kHz
#define LEVEL          100u                    // 10 %, always
#define HOLD_US       7000000u                // 7 s for factory reset
#define FAST_AFTER   300000u                 // fast blink when the button has been held for 0.3 s
#define SHORT_MIN     30000u                  // a short press = down 30-1000 ms (shorter = contact bounce)
#define SHORT_MAX   1000000u
#define OK_US         7000000u                // steady light when Wi-Fi has connected
#define RESTART_MAGIC  0x4632314Cu             // "L21F" in the watchdog's scratch[0]: reset after the restart
// The two settings copies and the store are last in flash, in that order (files.h); the firmware
// halves before them are not touched
#define FACTORY_START  SETTINGS_COPY_A
#define FACTORY_LENGTH  (PICO_FLASH_SIZE_BYTES - SETTINGS_COPY_A)

static void set_level(uint32_t level) { pwm_set_gpio_level(STATUS_LED_PIN, level > PWM_TOP ? PWM_TOP + 1 : level); }

static bool button_down(void) { return !gpio_get(RESET_BUTTON_PIN); }

static volatile bool test_on = false;          // Self test's LED step
void led_set_test(bool on) { test_on = on; }

// Erases the settings (settings, remote, web code, learned step, Wi-Fi) and the whole store (files and fingerprints),
// 64 kB at a time with interrupts off during each erase. Core 1 must not be started.
// The area starts 8 kB before a 64 kB boundary (the two settings copies right before the store), so single
// sectors are erased up to the next block boundary and whole blocks after it. The settings are erased first, so that
// Wi-Fi and the web code are gone even if the power is cut during the rest (about 5 s): both copies.
static void factory_erase(void) {
    set_level(0);                                  // off while erasing (let go of the button)
    uint32_t irq0 = save_and_disable_interrupts();
    flash_range_erase(SETTINGS_COPY_A, 2 * FLASH_SECTOR_SIZE);    // both copies
    restore_interrupts(irq0);
    for (uint32_t o = 0; o < FACTORY_LENGTH; ) {
        bool block = (FACTORY_START + o) % FLASH_BLOCK_SIZE == 0 && FACTORY_LENGTH - o >= FLASH_BLOCK_SIZE;
        uint32_t n = block ? FLASH_BLOCK_SIZE : FLASH_SECTOR_SIZE;
        uint32_t irq = save_and_disable_interrupts();
        flash_range_erase(FACTORY_START + o, n);
        restore_interrupts(irq);
        o += n;
    }
}

bool led_start(void) {
    gpio_init(RESET_BUTTON_PIN);
    gpio_set_dir(RESET_BUTTON_PIN, GPIO_IN);
    gpio_pull_up(RESET_BUTTON_PIN);                  // the button connects the pin to GND (no external resistor)
    gpio_set_function(STATUS_LED_PIN, GPIO_FUNC_PWM);
    uint slice = pwm_gpio_to_slice_num(STATUS_LED_PIN);
    pwm_config c = pwm_get_default_config();
    pwm_config_set_clkdiv(&c, (float)clock_get_hz(clk_sys) / 1000000.0f);   // 1 MHz
    pwm_config_set_wrap(&c, PWM_TOP);
    pwm_init(slice, &c, true);
    set_level(0);
    sleep_ms(20);                             // the pull-up has time to charge the pin

    bool requested = watchdog_hw->scratch[0] == RESTART_MAGIC;    // the button was held in while the box was running
    watchdog_hw->scratch[0] = 0;
    if (!requested && button_down()) {            // the button is held in at startup: 7 s with fast blink, then off
        uint64_t t0 = time_us_64();
        while (button_down() && time_us_64() - t0 < HOLD_US) {
            set_level(((time_us_64() - t0) / 100000u) % 2 ? 0 : LEVEL);
            sleep_ms(5);
        }
        requested = time_us_64() - t0 >= HOLD_US;
        set_level(0);
    }
    if (!requested) return false;
    factory_erase();
    return true;
}

void led_tick(bool wifi_connected) {
    static bool prev = false;                // wifi_connected at the previous call
    static uint64_t t_connected = 0;           // when Wi-Fi last became connected (0 = never)
    static bool down = false;
    static uint64_t t_down = 0;
    static uint32_t latest = 0xFFFFFFFFu;
    static int waiting_release = -1;             // -1 = the first call; 1 = the button was already down at startup
    uint64_t now = time_us_64();
    if (waiting_release < 0) waiting_release = button_down();         // if it is still held after a reset it is not counted
    if (waiting_release && !button_down()) waiting_release = 0;
    if (button_down() && !waiting_release) { if (!down) { down = true; t_down = now; } }
    else {
        // A short press starts the phone setup network (or shows its password on the TV again).
        // Only flags here (core 0, no printf); core 1 prints and starts the network.
        if (down && now - t_down >= SHORT_MIN && now - t_down < SHORT_MAX) {
            ap_button();                                // only flags: core 1 prints and starts
        }
        down = false;
    }
    uint64_t held = down ? now - t_down : 0;
    if (held >= HOLD_US) {
        printf("Reset button held for 7 s: factory reset after restart\n");
        set_level(0);                              // off: let go of the button
        watchdog_hw->scratch[0] = RESTART_MAGIC;
        sleep_ms(100);                        // the printout has time to get out
        watchdog_reboot(0, 0, 10);
        while (true) tight_loop_contents();
    }
    if (wifi_connected && !prev) t_connected = now;
    prev = wifi_connected;

    uint32_t level;
    if (held >= FAST_AFTER) level = (held / 100000u) % 2 ? 0 : LEVEL;          // fast blink: the button is held in
    else if (test_on) level = (now / 200000u) % 2 ? 0 : LEVEL;                       // Self test, 2.5 Hz (not the 5 Hz warning)
    else if (ap_active()) {                                                          // double blink, 1.5 s
        uint32_t p = (uint32_t)(now % 1500000u);
        level = p < 100000u || (p >= 250000u && p < 350000u) ? LEVEL : 0;
    }
    else if (!wifi_connected) level = (now / 500000u) % 2 ? 0 : LEVEL;               // blink: not connected
    else level = now - t_connected < OK_US ? LEVEL : 0;                              // steady light 7 s, then off
    if (level != latest) { set_level(level); latest = level; }
}
