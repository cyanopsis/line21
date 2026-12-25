// The box's own Wi-Fi network for setting up Wi-Fi from a phone ("phone
// setup network"). The network is called Line21-XXXX (the last digits of the chip's address). Its password is fixed per
// box (settings.ap_password): shown on the TV when the network starts and on the logged-in web page (for a
// label), never printed. A short press on the box's button starts it (led.c), as does the web page. A phone that joins gets an address from the box (DHCP) and every name it looks
// up points to the box (DNS), so the phone opens the box's web page by itself ("sign in to network").
// The box stays on the home network at the same time if the chip allows it. Everything runs on core 1,
// from the Wi-Fi part of its loop; the web page only asks for a start or a stop (ap_request).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "lwip/ip_addr.h"

#define AP_MINUTES 15                  // the network closes by itself after this long
#define AP_AFTER_JOIN_MINUTES 5        // or this long after the box joined a home network chosen on the page
void ap_close_soon(void);              // core 1: a home network was joined from the page

void ap_request(bool on);              // from the web page (in a network callback) or the button (core 0): acted on in
                                       // ap_tick; on when already on shows the name and the password on the TV again
void ap_button(void);                  // core 0, a short press on the button: as ap_request(true)
void ap_name(char *dst, size_t max);   // core 1, Wi-Fi started: "Line21-1A2B" also when the network is off
void ap_tick(bool may_start);          // core 1, after cyw43_arch_poll: start (when may_start), stop, timeout, phones
void ap_channel_hint(int ch);           // without a home network, start on this channel (from the scan; 0 = none)
bool ap_start_waiting(void);           // a start is asked for and the network is off (line21.c scans first)
bool ap_active(void);
const char *ap_ssid(void);             // "Line21-1A2B", or "" when off
int ap_clients(void);                  // phones that have had an address since the start (from DHCP)
uint32_t ap_seconds_left(void);
int ap_channel(void);
bool ap_is_local(const ip_addr_t *local, const ip_addr_t *remote);   // the connection is on the box's own network
void ap_home_joined(void);             // core 1, the home network came up: logs the network's channel if it moved
