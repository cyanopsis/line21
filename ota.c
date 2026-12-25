// Firmware update from the web page. See ota.h.
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "boot/picoboot_constants.h"   // REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE
#include "boot/bootrom_constants.h"   // BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING
#include "hardware/watchdog.h"
#include "hardware/flash.h"
#include "ota.h"
#include "files.h"
#include "player.h"
#include "settings.h"
#include "menu.h"

#define OTA_IDLE_US 45000000u        // no part for 45 s: the update is canceled

static bool     active;
static uint32_t target;              // flash offset of the half being written
static uint32_t image_size, image_crc;
static uint32_t expect;              // the next part's offset; parts after the first come in order, part 0 last
static uint32_t last_offset = 0xFFFFFFFFu;   // the part written last (the page may send it again if the answer was lost)
static bool     complete;            // all parts written, part 0 included
static uint64_t t_last;
static uint64_t restart_at;
static uint32_t restart_base;

// The CRC itself is in files.c (the store checks every post with it)
uint32_t ota_crc32(uint32_t crc, const uint8_t *p, uint32_t n) { return file_crc32(crc, p, n); }

int ota_half(void) {                 // read once: it does not change until the next start
    static int half = -2;
    if (half == -2) {
        boot_info_t b;
        half = rom_get_boot_info(&b) && (b.partition == 0 || b.partition == 1) ? b.partition : -1;
    }
    return half;
}

void ota_cancel(const char *why) {
    if (!active) return;
    active = false;
    if (complete) flash_area_erase(target, FLASH_SECTOR_SIZE);   // part 0 is written: the half must not look whole
    if (buffer_owner == BUFFER_FIRMWARE) buffer_owner = BUFFER_FREE;
    printf("Firmware update canceled: %s. Line21 keeps running the current firmware\n", why);
}

int ota_begin(uint32_t size, uint32_t crc, char *msg, size_t max) {
    if (restart_at) { snprintf(msg, max, "Line21 is restarting."); return 409; }
    if (active) ota_cancel("a new update started");          // the page started again (e.g. after reloading)
    int half = ota_half();
    boot_info_t b;
    // The running firmware is not confirmed yet (its buy failed or is pending): the other half is then the only one
    // that is sure to start, so it must not be overwritten. A restart settles it.
    if (half >= 0 && rom_get_boot_info(&b) && (b.tbyb_and_update_info & BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING)) {
        snprintf(msg, max, "The current firmware is not confirmed yet. Restart Line21 and try again.");
        return 409;
    }
    if (half < 0) {
        snprintf(msg, max, "This Line21 has no firmware halves yet. Install the partition table once via USB (Update from USB in Advanced).");
        return 409;
    }
    if (player_text_chosen()) { snprintf(msg, max, "Turn the subtitles off first."); return 409; }
    if (file_writing()) {                              // the buffer is in use or an upload writes to flash
        snprintf(msg, max, "Line21 is writing a file (log, recording, upload or download). Stop it and try again.");
        return 409;
    }
    if (size < FLASH_SECTOR_SIZE || size > FW_PART_SIZE) {
        snprintf(msg, max, "The firmware must be between 4 and %u kB.", (unsigned)(FW_PART_SIZE / 1024u));
        return 400;
    }
    target = FW_PART_A_START + (uint32_t)(1 - half) * FW_PART_SIZE;
    // The first sector goes first: until part 0 is written last, the half has no start the bootrom would accept
    if (flash_area_erase(target, FLASH_SECTOR_SIZE) != 0) { snprintf(msg, max, "Could not write to the flash memory."); return 500; }
    buffer_take(BUFFER_FIRMWARE);                      // free: file_writing() said so above
    active = true; complete = false;
    image_size = size; image_crc = crc;
    expect = size > OTA_PART ? OTA_PART : 0;
    last_offset = 0xFFFFFFFFu;
    t_last = time_us_64();
    printf("Firmware update: %lu bytes to half %c (from the web page)\n", (unsigned long)size, half ? 'A' : 'B');
    hide_message();                                  // the TV shows nothing about the update
    snprintf(msg, max, "%c", half ? 'A' : 'B');              // the half being written
    return 200;
}

static uint32_t part_length(uint32_t offset) {
    return image_size - offset < OTA_PART ? image_size - offset : OTA_PART;
}

bool ota_part_wanted(uint32_t length) {
    if (!active || buffer_owner != BUFFER_FIRMWARE || length == 0 || length > OTA_PART) return false;
    t_last = time_us_64();
    return true;
}

int ota_part(uint32_t offset, const uint8_t *data, uint32_t length, uint32_t crc, char *msg, size_t max) {
    if (!active) { snprintf(msg, max, "No update is running (it may have timed out). Start again."); return 409; }
    t_last = time_us_64();
    if (player_text_chosen()) { ota_cancel("subtitles were turned on"); snprintf(msg, max, "Subtitles were turned on: update canceled."); return 409; }
    bool again = offset == last_offset;                           // the same part once more: write it again
    if ((!again && (complete || offset != expect)) || length != part_length(offset)) {
        snprintf(msg, max, "Unexpected part at %lu.", (unsigned long)offset);
        ota_cancel("a part came out of order");
        return 409;
    }
    if (ota_crc32(0, data, length) != crc) { snprintf(msg, max, "The part was damaged on the way. Send it again."); return 400; }
    if (flash_area_erase(target + offset, length) != 0 || flash_area_write(target + offset, data, length) != 0 ||
        ota_crc32(0, (const uint8_t *)(FLASH_DATA_BASE + target + offset), length) != crc) {
        ota_cancel("the flash could not be written");
        snprintf(msg, max, "Could not write to the flash memory. Update canceled.");
        return 500;
    }
    last_offset = offset;
    if (offset == 0) complete = true;
    else if (!again) expect = offset + length >= image_size ? 0 : offset + length;
    snprintf(msg, max, "OK");
    return 200;
}

int ota_finish(char *msg, size_t max) {
    if (!active || !complete) { snprintf(msg, max, "The firmware is not complete. Start again."); return 409; }
    uint32_t crc = ota_crc32(0, (const uint8_t *)(FLASH_DATA_BASE + target), image_size);
    if (crc != image_crc) {
        ota_cancel("the written firmware does not match the file");
        snprintf(msg, max, "The written firmware does not match the file. Nothing changed; try again.");
        return 500;
    }
    active = false;
    if (buffer_owner == BUFFER_FIRMWARE) buffer_owner = BUFFER_FREE;
    restart_base = XIP_BASE + target;
    restart_at = time_us_64() + 1000000u;            // the answer reaches the browser first
    printf("Firmware update: written and checked, restarting into the new firmware\n");
    snprintf(msg, max, "OK");
    return 200;
}

void ota_tick(void) {
    if (active && time_us_64() - t_last > OTA_IDLE_US) ota_cancel("no data for 45 s");
    if (!restart_at || time_us_64() < restart_at) return;
    if (settings_changed && !menu_position_running() && !menu_learn_running()) settings_save();   // a change from the last 3 s
    player_save_before_restart();                    // the fingerprint learned since the last save
    printf("Firmware update: restarting\n");
    sleep_ms(100);                                   // the line has time to get out
    // A flash-update boot: the bootrom tries the half at restart_base first; the new firmware confirms itself once it runs
    // (when the picture, Wi-Fi and core 0 work, within 10 s)
    // rom_reboot returns 0 at once and restarts after the delay; with
    // NO_RETURN_ON_SUCCESS it returns only if the restart could not be started
    int r = rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS, 10, restart_base, 0);
    printf("Firmware update: the flash-update restart failed (%d), restarting normally\n", r);
    sleep_ms(100);
    watchdog_reboot(0, 0, 10);                       // a plain restart: the bootrom likely keeps the old half (the new one is unconfirmed)
    for (;;) tight_loop_contents();
}
