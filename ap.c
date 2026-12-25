// The phone setup network. See ap.h.
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/netif.h"
#include "ap.h"
#include "dhcpserver.h"
#include "dnsserver.h"
#include "lwip/stats.h"
#include "player.h"                      // show_message
#include "settings.h"                    // the password
#include "menu.h"                        // menu_learn_stop
#include "text.h"                        // text_width, MENU_W

static volatile bool want_start, want_stop, by_button;
static bool closing_soon;                // the end was moved forward after a joining
static bool active;
static char ssid[16];                    // "Line21-1A2B"
static int channel, clients = -1;
static uint64_t t_started, t_counted;
static dhcp_server_t dhcp;
static dns_server_t dns;
static ip_addr_t gw, mask;

static int hint;                         // the channel line21.c suggests from the scan (0 = none)
void ap_channel_hint(int ch) { hint = ch; }
void ap_request(bool on) { if (on) want_start = true; else want_stop = true; }
void ap_button(void) { by_button = true; want_start = true; }   // core 0: only flags
bool ap_active(void) { return active; }
const char *ap_ssid(void) { return active ? ssid : ""; }
int ap_clients(void) { return active && clients > 0 ? clients : 0; }
int ap_channel(void) { return active ? channel : 0; }
static uint64_t t_end;                   // when the network closes by itself
uint32_t ap_seconds_left(void) {
    if (!active) return 0;
    uint64_t now = time_us_64();
    return now >= t_end ? 0 : (uint32_t)((t_end - now + 999999u) / 1000000u);
}
// After the box has joined a home network chosen on the page, the network closes 5 minutes
// later (or at its 15 minutes, if sooner), also when nobody presses Close
void ap_close_soon(void) {
    if (!active) return;
    uint64_t end = time_us_64() + AP_AFTER_JOIN_MINUTES * 60000000ull;
    if (end < t_end) { t_end = end; closing_soon = true; printf("Wi-Fi: phone setup network closes in %d minutes (home network joined)\n", AP_AFTER_JOIN_MINUTES); }
}
// Both ends are checked. lwIP accepts a packet for any of the box's addresses on any network, so a computer on
// the home network could reach 192.168.4.1 through a route of its own; its own address is then not 192.168.4.x (and a
// faked one would not get the answers, which go out on the box's own network).
bool ap_is_local(const ip_addr_t *local, const ip_addr_t *remote) {
    return active && local && remote && ip_addr_cmp(local, &gw) && IP_IS_V4(remote) &&
           ip4_addr_netcmp(ip_2_ip4(remote), ip_2_ip4(&gw), ip_2_ip4(&mask));
}

void ap_name(char *dst, size_t max) {
    uint8_t mac[6];
    cyw43_wifi_get_mac(&cyw43_state, CYW43_ITF_STA, mac);
    snprintf(dst, max, "Line21-%02X%02X", mac[4], mac[5]);
}

static void show(void) {
    char r1[48], r2[48];
    snprintf(r1, sizeof r1, "Phone setup: Wi-Fi %s", ssid);
    // Phones start with small letters, so the row says that the password is in capitals. Left out if the letters of
    // this password are so wide that the row would be cut: the password itself must always be seen whole
    snprintf(r2, sizeof r2, "Password (capitals) %s", settings.ap_password);
    if (text_width(0, r2) > MENU_W - 24) snprintf(r2, sizeof r2, "Password %s", settings.ap_password);
    show_message(r1, r2, 120);
}

static void start(void) {
    // A home network on 192.168.4.x would collide with the box's own network (the same addresses): not started then
    const ip4_addr_t *home = netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA]);
    if ((ip4_addr_get_u32(home) & PP_HTONL(0xFFFFFF00u)) == PP_HTONL(0xC0A80400u)) {
        printf("Wi-Fi: phone setup network not started: the home network uses 192.168.4.x, as Line21's own network would\n");
        show_message("Phone setup not possible", "The home network uses 192.168.4.x", 10);
        return;
    }
    uint64_t t0 = time_us_64();
    ap_name(ssid, sizeof ssid);
    // The chip has one radio: next to the home network the box's network uses the same channel
    channel = 0;
    if (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) == CYW43_LINK_UP) {
        uint32_t ch[3] = { 0, 0, 0 };
        if (cyw43_ioctl(&cyw43_state, CYW43_IOCTL_GET_CHANNEL, sizeof ch, (uint8_t *)ch, CYW43_ITF_STA) == 0 && ch[0] >= 1 && ch[0] <= 13)
            channel = (int)ch[0];
    }
    const char *from = channel ? "the home network's" : "";
    if (!channel && hint >= 1 && hint <= 13) { channel = hint; from = "from the scan"; }
    if (channel) cyw43_wifi_ap_set_channel(&cyw43_state, (uint32_t)channel);
    channel = cyw43_state.ap_channel;                            // what the chip is given (the driver's default 3, or the above)
    cyw43_arch_enable_ap_mode(ssid, settings.ap_password, CYW43_AUTH_WPA2_AES_PSK);
    netif_set_default(&cyw43_state.netif[CYW43_ITF_STA]);   // the driver makes the new network the default; the box's own
                                                              // traffic stays on the home network
    IP4_ADDR(ip_2_ip4(&gw), 192, 168, 4, 1);                 // the driver's address for its own network (CYW43_DEFAULT_IP_AP_ADDRESS)
    IP4_ADDR(ip_2_ip4(&mask), 255, 255, 255, 0);
    dhcp_server_init(&dhcp, &cyw43_state.netif[CYW43_ITF_AP], &gw, &mask);
    dns_server_init(&dns, &cyw43_state.netif[CYW43_ITF_AP], &gw);
    active = true;
    clients = -1;
    t_started = t_counted = time_us_64();
    t_end = t_started + AP_MINUTES * 60000000ull;
    closing_soon = false;
    // How long core 1 stood still for the start (the chip's commands), and lwIP's heap in use now (MEMORY lines: highest)
    printf("Wi-Fi: phone setup network %s started on channel %d%s%s in %lu ms (lwIP heap in use %lu B)\n", ssid, channel,
           from[0] ? ", " : "", from, (unsigned long)((time_us_64() - t0) / 1000u), (unsigned long)lwip_stats.mem.used);
    show();
}

// When the box joins a home network on another channel the chip's one radio must move, and the
// box's own network with it (assumption: the log shows what happens). Asked once per joining (one command to the chip).
void ap_home_joined(void) {
    if (!active) return;
    uint32_t ch[3] = { 0, 0, 0 };
    uint64_t t0 = time_us_64();
    if (cyw43_ioctl(&cyw43_state, CYW43_IOCTL_GET_CHANNEL, sizeof ch, (uint8_t *)ch, CYW43_ITF_AP) != 0) return;
    printf("Wi-Fi: the home network joined; phone setup network on channel %lu (started on %d), asked in %lu us\n",
           (unsigned long)ch[0], channel, (unsigned long)(time_us_64() - t0));
    if (ch[0] >= 1 && ch[0] <= 14) channel = (int)ch[0];
}

static void stop(const char *why) {
    dns_server_deinit(&dns);
    dhcp_server_deinit(&dhcp);
    cyw43_arch_disable_ap_mode();
    netif_set_default(&cyw43_state.netif[CYW43_ITF_STA]);
    active = false;
    printf("Wi-Fi: phone setup network %s stopped (%s)\n", ssid, why);
}

bool ap_start_waiting(void) { return want_start && !active; }
void ap_tick(bool may_start) {
    if (by_button) {
        by_button = false;
        printf("Button: short press: phone setup network\n");   // printed here, not on core 0
        if (menu_learn_running()) { menu_learn_stop(); request_redraw(); }   // the TV shows no messages while a remote is learned
    }
    // A start waits while line21.c scans first (may_start false); a press while on shows the details at once
    if (want_start && (active || may_start)) {
        want_start = false;
        if (!active) start(); else show();
    }
    if (want_stop) { want_stop = false; want_start = false; if (active) stop("stopped on the web page"); }   // also a
                                                                                       // start still waiting for the scan
    if (!active) return;
    if (ap_seconds_left() == 0) { stop(closing_soon ? "5 minutes after joining the home network" : "15 minutes passed"); return; }
    if (time_us_64() - t_counted >= 2000000u) {                  // phones joined, every 2 s
        t_counted = time_us_64();
        // Counted from the box's own address list (DHCP), not by asking the chip: the chip's answer held core 1
        // for about 10.8 ms (I1's log). A phone that has had an address since the start counts, also if it has left.
        int n = 0;
        for (int i = 0; i < DHCPS_MAX_IP; i++)
            if (memcmp(dhcp.lease[i].mac, "\0\0\0\0\0\0", 6) != 0) n++;
        if (n != clients) {
            if (clients >= 0 || n > 0) printf("Wi-Fi: phones that joined the setup network: %d (lwIP heap in use %lu B)\n", n,
                                               (unsigned long)lwip_stats.mem.used);
            clients = n;
        }
    }
}
