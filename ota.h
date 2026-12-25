// Firmware update from the web page (OTA). Used only from core 1.
// The page reads a line21 .uf2 file, takes out the firmware and sends it in parts of OTA_PART bytes, each with a
// CRC-32. The box writes the parts to the firmware half that is not running (A or B, partitions.json), checks the
// whole image and restarts as a flash update: the bootrom then tries the new half first, and the new firmware must
// confirm itself (try before you buy, line21.c) or the chip goes back to the half that ran before.
// Only while the subtitles are Off and nothing else uses the shared buffer, which holds one part at a time.
// The first sector of the new half is erased at the start and written last, so an interrupted update never leaves
// a half that the bootrom would take for a whole firmware.
// The TV shows nothing about the update (the web page shows it); after the restart the
// TV shows the usual start screen.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define OTA_PART (64u * 1024u)       // largest part; every part except the last one of the image is exactly this

// Answers are written to msg (a short text for the page); the return value is the HTTP status (200, 400, 409 ...).
int  ota_begin(uint32_t size, uint32_t crc, char *msg, size_t max);
// May a part of length bytes come now? (checked when the header has arrived, before the body is received)
bool ota_part_wanted(uint32_t length);
int  ota_part(uint32_t offset, const uint8_t *data, uint32_t length, uint32_t crc, char *msg, size_t max);
int  ota_finish(char *msg, size_t max);    // checks the whole image and restarts 1 s later
void ota_cancel(const char *why);           // stops an update (the page, a timeout); the running half is untouched
// 0 = the box runs from half A, 1 = half B, -1 = no partition table
int  ota_half(void);
// Core 1's loop: the timeout and the restart
void ota_tick(void);
// CRC-32 (IEEE, the same as zlib and the page)
uint32_t ota_crc32(uint32_t crc, const uint8_t *p, uint32_t n);
