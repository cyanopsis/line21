// The menu on the TV and learning the remote. Runs on core 1.
// The menu is shown as a panel with a black background where the text otherwise is:
// row 1 = the choice (white), row 2 = help text (gray).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "ir.h"

// A key event from the remote. Returns true if the panel should be redrawn.
bool menu_ir(const ir_event_t *h);

// A button from the web page, k = BUTTON_MENU ... BUTTON_INFO. Works even if the button is not learned.
bool menu_button(int k);

// Called often. Returns true if the panel should be redrawn (the clock ticks, the menu closes by itself).
bool menu_tick(void);

// The rows to show. Returns false if neither the menu nor the learning is active.
bool menu_rows(char row1[128], char row2[128]);
int menu_page(int *pages);   // the item menu_rows just gave (0..*pages-1), or -1 outside the list of items

// Starts learning the remote (the menu or the web page). Ends by itself after 60 s without a key press.
void menu_learn(void);
// The same at startup when there is neither a remote nor a Wi-Fi network: the TV also offers setup with a phone,
// and the question stays until the remote is learned or Line21's button is pressed.
void menu_learn_first(void);
void menu_learn_stop(void);                    // Line21's button was pressed: the phone setup network takes the TV
bool menu_learn_running(void);
bool menu_is_open(void);
uint32_t menu_idle_ms(void);
// OK with the menu closed hides or shows the subtitles (until OK again or a restart)
bool menu_subtitles_hidden(void);
void menu_set_subtitles_hidden(bool hide);   // from the web page
bool menu_info_on(void);

// The large panel. While it is open it takes all buttons. The version increases at every change.
#include "text.h"
bool menu_panel(panel_t *dst);                 // false = closed; dst may be NULL
uint32_t menu_panel_version(void);
bool menu_panel_open(void);              // the network list or the keyboard is open
// Part B: the network list and the password. Scanning and connecting are done by core 1 in line21.c.
void menu_wifi_open(void);                   // the Wi-Fi menu item
bool menu_wifi_scan_requested(void);              // true once when a scan should be started
void menu_wifi_found(const char *name, int rssi, bool open_net);
void menu_wifi_done(bool ok);
bool menu_wifi_connect_requested(char name[33], char password[KB_TEXT_MAX + 1]);   // true once after the choice

// Defined in line21.c: the web address (empty if Wi-Fi is not connected) and the network's name (empty if none)
const char *web_address(void);
const char *wifi_network(void);
// Wi-Fi chosen on the phone setup network's page (web.c, core 1): a scan, a network to try
// (saved only if the connection succeeds, as from the TV menu), the scan's hits and the attempt's outcome
#define WIFI_WEB_NETS 10                       // as many as the TV list (PANEL_NET_MAX)
typedef struct { char name[33]; int8_t step; bool open_net; uint8_t channel; } wifi_web_net_t;   // step 1-4 = signal, as the TV list
enum { WIFI_TRY_NONE, WIFI_TRY_JOINING, WIFI_TRY_JOINED, WIFI_TRY_FAILED };
void wifi_web_scan(void);
void wifi_web_join(const char *name, const char *password);
int wifi_web_nets(const wifi_web_net_t **nets, bool *scanning);
int wifi_web_try(const char **name, const char **why);   // WIFI_TRY_*; why only after a failure
// Forget the saved network (the TV list or the web page); core 1 does it a second later,
// so that the web page's answer gets out first
void wifi_forget_request(void);
bool wifi_forget_possible(void);                // the saved network is in use (no other network is being tried)

// The menu shows the Position item (the menu is then drawn in the subtitle's place as a preview)
bool menu_shows_position(void);
bool menu_position_running(void);   // Position is being adjusted (OK keeps, Back undoes): settings are not saved meanwhile
bool menu_shows_font(void);        // Font or Text size chosen (also Color, Background): the menu previews the subtitles' font
