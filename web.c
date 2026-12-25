// Web server for Line21. See web.h.
// GET  /                     the page (page.h)
// GET  /files                the files and the storage as JSON
// GET  /status               the clock, the source and the text as JSON
// GET  /download?slot=N      download a file
// POST /upload?name=X&replace=1   the file as body
// POST /rename?slot=N&name=X
// POST /delete?slot=N
// POST /control?cmd=stop|source&slot=N|record&on=1|learn|disclog&on=1 (the Line21 log)|mark&text=X
//               |auto&on=1|clockshow&on=1|reset|syncmode&v=0|1|2
//               |adjust&ms=N (the Timing sheet, at most ±10 min)
// GET  /sync                 Magic Sync's state as JSON (without the events)
// GET  /system               flash and memory for Settings › Advanced as JSON
// POST /clearfp?slot=N       clear the file's fingerprint and side starts
// POST /forgetside?slot=N&start=MS   forget one side (its start in the file, ms); the captions learned stay
// POST /sidenumber?slot=N&start=MS&nr=K   the side that starts at MS is side K; the others follow in order
// POST /control?cmd=key&k=N  a remote button from the web page, N = 0 Menu … 8 Info
// POST /control?cmd=time&t=S the browser's local time in seconds since 1970 (the log names)
// GET  /sides?slot=N         the sides' status for the file as JSON
// GET  /export?slot=N&side=K   synced SRT file for side K, green sides only
// GET  /package?slot=N       the Magic Sync package (.l21): "L21P", version, SRT length, fingerprint
//                            length (4 bytes each, little-endian), the SRT file, the fingerprint block, CRC-32 of all before it
//                            Version 3, with the SRT file's CRC-32 after the lengths (its identity)
// POST /upload?fp=N&id=C&...  The body is a package's SRT file followed by its fingerprint block of N bytes (the
//                            page puts fp first, so that a long name cut at 255 characters cannot cut it off). id =
//                            the CRC-32 of the SRT file the block was made for; the body goes straight into flash
//      The export is built in pieces while it is sent and works during the disc log
// Protection:
//   The Host header must be the box's IP address or line21 (with .local, .lan, .home or .home.arpa), otherwise 403
//   (protection against DNS rebinding). Every POST must have the header X-Line21 (a foreign page cannot send it without
//   the browser asking first, and that question is not answered: protection against CSRF). Everything except the page and /login
//   requires the cookie l21 (401 otherwise). The PIN code is shown on the TV at startup and in the menu next to the address.
//   The cookie holds a key made from the PIN code and the chip's id (cookie_key), not the PIN code.
// POST /login?code=NNNN      the right PIN code gives the cookie (wrong code: the next attempt at the earliest after 1 s)
// POST /fw?cmd=begin&size=N&crc=X | part&off=N&crc=X (the part as body, at most OTA_PART) | finish | cancel
//      Firmware update from the web page (ota.c); /status has "half" (A, B or "")
// GET  /wifi                only on the phone setup network: the scan's networks, the attempt
//                            ("try": none, joining, joined, failed, with name and why), the home address and the PIN as JSON
// POST /wifi?cmd=scan        scan for networks (only on the phone setup network)
// POST /wifi?cmd=join        body n=<name>&p=<password> (URL-encoded): try the network, saved only if it works.
//                            The password is in the body, never in the address, and is never printed.
//   A phone on the box's own network needs no PIN: joining that network took its password (ap.c)
// POST /control?cmd=newcode&old=NNNN    new PIN code; requires the current one; the answer is the new code
// POST /control?cmd=look&k=line|font|yellow|box|interlace|caps&v=N   the appearance; /status has "look"
// POST /control?cmd=subs&on=0|1    hide or show the subtitles, the same as OK on the remote
//      /status also has hidden, syncBad (seconds of the last 10 with unsteady picture sync, -1 = no picture),
//      pin, dot and view (the TV's status dot and Info's word) and net (the Wi-Fi network)
// POST /control?cmd=resetsettings   Reset settings (appearance, the clock in the corner, automation, Magic Sync)
//               |auto&on=1|clockshow&on=1  
// A request must arrive whole within REQUEST_TIME_US (uploads UPLOAD_TIME_US), so that a
//   slow sender cannot hold a connection slot; Content-Length is read as a proper header field and only digits are
//   accepted; a POST other than /upload may carry at most BODY_MAX bytes; a % in the address must be followed by two
//   hex digits and must not be %00; the address may be up to 255 characters.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include "version.h"
#include <stdarg.h>
#include "lwip/tcp.h"
#include "web.h"
#include "files.h"
#include "srt.h"
#include "player.h"
#include "page.h"
#include "pico/time.h"
#include "pico/unique_id.h"
#include "settings.h"
#include "menu.h"
#include "disc_log.h"
#include "text.h"
#include "ota.h"
#include "hardware/flash.h"      // FLASH_SECTOR_SIZE (the settings sector) for /system
#include "ap.h"                  // the phone setup network
#include <ctype.h>

typedef struct {
    char     header[1024];
    int      hlen;
    bool     header_done;
    bool     post_load;
    bool     fw_part;     // the body is a firmware part (into shared_buffer, owned by the update)
    bool     upload;      // the body is an upload, written straight into flash as it arrives (files.c)
    int8_t   up_state;    // UP_FILE, UP_FP, UP_SKIP, UP_DONE (see upload_feed)
    uint32_t up_srt;      // the SRT file's length; a package's fingerprint block follows it
    char     method[8];
    char     path[256];   // so that a 63-byte name with many å, ä, ö keeps &replace=1
    uint32_t content;     // Content-Length
    uint32_t received_n;
    bool     close_conn;        // close when everything is sent
    // What is sent: first the header, then data (flash or answer[])
    char     answer_header[384];
    uint32_t header_length, header_sent;
    const uint8_t *dst;
    uint32_t out_length, out_sent;
    char     answer[2400];   // JSON and text answers (own buffer per connection)
    uint8_t  idle;      // Half-seconds/2 without traffic (tcp_poll every 2 s)
    uint64_t t_accepted;   // when the connection was accepted (time_us_64)
    bool     export;       // The answer is built in pieces in answer[] while it is sent
    bool     files_list;   // the pieces are the /files list (files_part), not an export
    uint8_t  files_next;   // the next slot in the /files list; FILE_SLOTS = the end is next; above = done
    bool     files_any;    // an entry has been written (for the commas)
    bool     exp_error;      // the export was aborted (the file changed): the connection is broken so that the download fails
    player_export_t exp;
    // The Magic Sync package is sent in four parts: 0 its header (in answer[]), 1 the SRT file and 2 the fingerprint
    // block (both straight from flash), 3 the CRC-32 (in answer[]). The CRC is counted on what is written to lwIP.
    bool     pkg;
    uint8_t  pkg_phase;
    int      pkg_slot;
    uint32_t pkg_crc, pkg_version, pkg_fp_len;
    const uint8_t *pkg_fp;
    bool     from_flash;     // a file or package straight from flash: broken off if the store is written meanwhile
} connection_t;

// (fix) the connections are in a fixed pool instead of calloc. Each connection is about 4 kB;
// with more simultaneous connections than the heap could hold, core 1 stopped with "PANIC Out of memory" (the SDK's malloc
// stops instead of returning NULL). More than CONN_MAX at once are refused (the browser tries again), and
// connections without traffic are closed after a few seconds, so that the browser's idle connections do not take the slots.
// The web page polls the box every second; 3 slots give about 15 refused connections a minute (the browser tries
// again). Each slot is about 4.3 kB of bss.
#define CONN_MAX 4
static connection_t conn_pool[CONN_MAX];
static bool conn_busy[CONN_MAX];
static uint32_t conn_refused;
static uint32_t conn_slow;              // connections closed because the request did not arrive in time
static bool fw_receiving;               // one firmware part at a time is copied into shared_buffer

#define REQUEST_TIME_US  5000000u       // the whole request (header and any small body) within 5 s
#define UPLOAD_TIME_US  30000000u       // an upload (at most FILE_MAX bytes and a fingerprint block) within 30 s
#define BODY_MAX         512u           // largest body of a POST other than /upload (/wifi?cmd=join uses one)

static connection_t *conn_new(void) {
    for (int i = 0; i < CONN_MAX; i++)
        if (!conn_busy[i]) { conn_busy[i] = true; memset(&conn_pool[i], 0, sizeof conn_pool[i]); return &conn_pool[i]; }
    return NULL;
}

static void conn_free(connection_t *a) {
    a->export = false;
    for (int i = 0; i < CONN_MAX; i++) if (a == &conn_pool[i]) conn_busy[i] = false;
}

// An upload in progress (UP_FILE or UP_FP) whose connection is gone: nothing of it is saved
enum { UP_FILE, UP_FP, UP_SKIP, UP_DONE };
static connection_t *up_owner;
static void upload_lost(connection_t *a) {
    if (a == up_owner) up_owner = NULL;
    if (a->upload && (a->up_state == UP_FILE || a->up_state == UP_FP)) {
        file_upload_cancel();
        printf(a->up_state == UP_FILE ? "Web: the upload broke off; nothing of it was saved\n" :
                                        "Web: the upload broke off; the file was saved without the package's Magic Sync data\n");
    }
    a->upload = false;
}

static void finish(struct tcp_pcb *pcb, connection_t *a) {
    tcp_arg(pcb, NULL); tcp_recv(pcb, NULL); tcp_sent(pcb, NULL); tcp_err(pcb, NULL);
    if (a) {
        upload_lost(a);
        if (a->fw_part) fw_receiving = false;
        conn_free(a);
    }
    tcp_poll(pcb, NULL, 0);
    if (tcp_close(pcb) != ERR_OK) tcp_abort(pcb);
}

static long files_part(connection_t *a);

// Sends as much as fits in the send buffer. The rest is sent when lwIP reports that something has gone out.
static void append(struct tcp_pcb *pcb, connection_t *a) {
    if (a->exp_error) return;                // broken off: nothing more is sent (the connection is aborted)
    while (a->header_sent < a->header_length) {
        uint32_t n = a->header_length - a->header_sent;
        if (tcp_sndbuf(pcb) < n) { tcp_output(pcb); return; }
        if (tcp_write(pcb, a->answer_header + a->header_sent, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) { tcp_output(pcb); return; }
        a->header_sent += n;
    }
    for (;;) {
        if (a->out_sent >= a->out_length) {
            if (a->pkg && a->pkg_phase < 3) {
                if (file_version != a->pkg_version) {          // the file changed meanwhile: the download should fail
                    printf("Web: package aborted (the file has changed)\n");
                    a->pkg = false; a->exp_error = true; break;
                }
                a->pkg_phase++;
                if (a->pkg_phase == 1) { a->dst = file_data(a->pkg_slot); a->out_length = file_header(a->pkg_slot)->length; }
                else if (a->pkg_phase == 2) { a->dst = a->pkg_fp; a->out_length = a->pkg_fp_len; }
                else { memcpy(a->answer, &a->pkg_crc, 4); a->dst = (const uint8_t *)a->answer; a->out_length = 4; }
                a->out_sent = 0;
                continue;
            }
            if (!a->export) break;
            // The next piece of the export. The previous one is already copied by tcp_write (TCP_WRITE_FLAG_COPY).
            // Or the next piece of the /files list.
            long r = a->files_list ? files_part(a) : player_export_part(&a->exp, (uint8_t *)a->answer, sizeof a->answer);
            if (r < 0) printf("Web: export aborted (%s)\n", r == PLAYER_EXPORT_CHANGED ? "the file has changed" : "a caption is too large");
            if (r <= 0) { a->export = false; a->exp_error = r < 0; break; }
            a->dst = (const uint8_t *)a->answer; a->out_length = (uint32_t)r; a->out_sent = 0;
        }
        // Rename, Replace and Delete free the old sectors at once, and any later write may use them,
        // so a download from flash must not go on reading after a write: it fails, and the user tries again
        if (a->from_flash && file_version != a->pkg_version) {
            printf("Web: download aborted (Line21 wrote to its files meanwhile)\n");
            a->pkg = false; a->exp_error = true; break;
        }
        uint32_t n = a->out_length - a->out_sent;
        uint32_t slot = tcp_sndbuf(pcb);
        if (n > slot) n = slot;
        if (n > TCP_MSS) n = TCP_MSS;
        if (n == 0) break;
        bool more = a->out_sent + n < a->out_length || a->export || (a->pkg && a->pkg_phase < 3);
        if (tcp_write(pcb, a->dst + a->out_sent, (u16_t)n, TCP_WRITE_FLAG_COPY | (more ? TCP_WRITE_FLAG_MORE : 0)) != ERR_OK) break;
        if (a->pkg && a->pkg_phase < 3) a->pkg_crc = ota_crc32(a->pkg_crc, a->dst + a->out_sent, n);
        a->out_sent += n;
    }
    tcp_output(pcb);
}

static void send_reply(struct tcp_pcb *pcb, connection_t *a, const char *status, const char *kind,
                   const char *extra, const void *data, size_t length) {
    a->header_length = (uint32_t)snprintf(a->answer_header, sizeof a->answer_header,
        "HTTP/1.0 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n%s"
        "Connection: close\r\nCache-Control: no-store\r\n\r\n", status, kind, (unsigned)length, extra ? extra : "");
    if (a->header_length >= sizeof a->answer_header) a->header_length = sizeof a->answer_header - 1;
    a->header_sent = 0;
    a->dst = data; a->out_length = (uint32_t)length; a->out_sent = 0;
    a->close_conn = true;
    append(pcb, a);
}

static void text_answer(struct tcp_pcb *pcb, connection_t *a, const char *status, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static void text_answer(struct tcp_pcb *pcb, connection_t *a, const char *status, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(a->answer, sizeof a->answer, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if (n >= (int)sizeof a->answer) n = sizeof a->answer - 1;
    send_reply(pcb, a, status, "text/plain; charset=utf-8", NULL, a->answer, (size_t)n);
}

// ---- the protections ----
// The value of the header field name (case-insensitive), or NULL. The value is copied to dst without leading whitespace.
static const char *header_field(const connection_t *a, const char *name, char *dst, size_t max) {
    size_t nl = strlen(name);
    const char *p = strstr(a->header, "\r\n");        // skip the request line
    while (p && p[2] != '\r' && p[2]) {
        const char *row = p + 2;
        if (strncasecmp(row, name, nl) == 0 && row[nl] == ':') {
            const char *v = row + nl + 1;
            while (*v == ' ' || *v == '\t') v++;
            size_t i = 0;
            while (v[i] && v[i] != '\r' && i + 1 < max) { dst[i] = v[i]; i++; }
            dst[i] = 0;
            return dst;
        }
        p = strstr(row, "\r\n");
    }
    return NULL;
}

// Host must point to the box: the IP address or the name line21 (with or without a local domain), port 80 or none
static bool host_ok(const connection_t *a) {
    char h[96];
    if (!header_field(a, "Host", h, sizeof h)) return false;
    for (char *c = h; *c; c++) *c = (char)tolower((unsigned char)*c);
    char *colon = strchr(h, ':');
    if (colon) { if (strcmp(colon, ":80") != 0) return false; *colon = 0; }
    size_t n = strlen(h);
    if (n && h[n - 1] == '.') h[--n] = 0;              // "line21.local." with a trailing dot
    const char *ip = web_address();                    // "http://192.168.1.23" or empty
    if (strncmp(ip, "http://", 7) == 0 && strcmp(h, ip + 7) == 0) return true;
    if (strcmp(h, "line21") == 0) return true;
    if (ap_active() && strcmp(h, "192.168.4.1") == 0) return true;   // the box on its own network
    static const char *domains[] = { "local", "lan", "home", "home.arpa" };
    if (strncmp(h, "line21.", 7) == 0)
        for (unsigned i = 0; i < sizeof domains / sizeof domains[0]; i++) if (strcmp(h + 7, domains[i]) == 0) return true;
    return false;
}

// The cookie holds a 64-bit key made from the PIN code and the chip's unique id, not the PIN code itself. A key cannot
// be guessed (2^64), so only /login, with its wait after a wrong code, is left to guess against. The key stays the same over
// restarts and updates (no new flash field) and changes with a new PIN code. Never printed.
static void cookie_key(char out[17]) {
    pico_unique_board_id_t id;
    pico_get_unique_board_id(&id);
    uint64_t h = 0xcbf29ce484222325ull;                                 // FNV-1a over "L21K", the id and the PIN code
    const char *tag = "L21K";
    for (int i = 0; tag[i]; i++) { h ^= (uint8_t)tag[i]; h *= 0x100000001b3ull; }
    for (int i = 0; i < PICO_UNIQUE_BOARD_ID_SIZE_BYTES; i++) { h ^= id.id[i]; h *= 0x100000001b3ull; }
    for (int i = 0; i < WEB_CODE_LENGTH; i++) { h ^= (uint8_t)settings.web_code[i]; h *= 0x100000001b3ull; }
    for (int r = 0; r < 3; r++) {                                       // mix (splitmix64 finalizer)
        h += 0x9e3779b97f4a7c15ull;
        h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ull;
        h = (h ^ (h >> 27)) * 0x94d049bb133111ebull;
        h ^= h >> 31;
    }
    snprintf(out, 17, "%08lx%08lx", (unsigned long)(h >> 32), (unsigned long)(uint32_t)h);
}

// The cookie l21 with the right key
static bool code_ok(const connection_t *a) {
    char c[256], key[17];
    if (!header_field(a, "Cookie", c, sizeof c)) return false;
    cookie_key(key);
    for (char *p = c; (p = strstr(p, "l21=")) != NULL; p += 4) {
        if (p != c && p[-1] != ' ' && p[-1] != ';') continue;
        const char *v = p + 4;
        size_t n = strcspn(v, "; ");
        return n == 16 && memcmp(v, key, 16) == 0;
    }
    return false;
}

static void cookie(char *dst, size_t max) {           // answer header that gives the browser the cookie with the key (one year)
    char key[17];
    cookie_key(key);
    snprintf(dst, max, "Set-Cookie: l21=%s; Path=/; Max-Age=31536000; SameSite=Strict; HttpOnly\r\n", key);
}

static void decode_url(const char *in, char *dst, size_t max);
static bool address_ok(const char *path);
static const char *parameter(const char *path, const char *name);
static uint64_t t_next_attempt;                     // wrong code: the next attempt at the earliest then
// With 4 digits a wrong code makes the box wait 1 s before the next try at /login, so that
// 10 000 codes take hours to try
#define WRONG_CODE_WAIT_US 1000000u
static uint32_t errors_in_row;

static void handle_login(struct tcp_pcb *pcb, connection_t *a) {
    uint64_t now = time_us_64();
    if (now < t_next_attempt) { text_answer(pcb, a, "429 Too Many Requests", "Wait a moment and try again."); return; }
    char code[16];
    const char *k = parameter(a->path, "code");
    decode_url(k ? k : "", code, sizeof code);
    if (strlen(code) == WEB_CODE_LENGTH && strcmp(code, settings.web_code) == 0) {
        errors_in_row = 0;
        char extra[128];
        cookie(extra, sizeof extra);
        int n = snprintf(a->answer, sizeof a->answer, "OK");
        printf("Web: a browser gave the right code\n");
        send_reply(pcb, a, "200 OK", "text/plain; charset=utf-8", extra, a->answer, (size_t)n);
        return;
    }
    errors_in_row++;
    t_next_attempt = now + WRONG_CODE_WAIT_US;
    printf("Web: wrong code (%lu in a row)\n", (unsigned long)errors_in_row);   // the code is not printed
    text_answer(pcb, a, "403 Forbidden", "Wrong PIN. It is shown on the TV at startup and in the TV menu.");
}

// The check before every answer. Returns true if the request may continue (otherwise an error answer has been sent).
static bool verify(struct tcp_pcb *pcb, connection_t *a) {
    if (!host_ok(a)) {
        text_answer(pcb, a, "403 Forbidden", "Open Line21 with its address, for example %s/", web_address()[0] ? web_address() : "http://<Line21's address>");
        return false;
    }
    if (!address_ok(a->path)) {
        text_answer(pcb, a, "400 Bad Request", "Bad address.");
        return false;
    }
    bool post = strcmp(a->method, "POST") == 0;
    char x[8];
    if (post && !header_field(a, "X-Line21", x, sizeof x)) {
        text_answer(pcb, a, "403 Forbidden", "Missing header. Use the Line21 web page.");
        return false;
    }
    bool the_page = strcmp(a->method, "GET") == 0 && (strcmp(a->path, "/") == 0 || strncmp(a->path, "/?", 2) == 0);
    bool login = post && strncmp(a->path, "/login", 6) == 0;
    // On the phone setup network the phone is already let in by that network's password
    if (!the_page && !login && !code_ok(a) && !ap_is_local(&pcb->local_ip, &pcb->remote_ip)) {
        text_answer(pcb, a, "401 Unauthorized", "Enter the PIN. It is shown on the TV at startup and in the TV menu.");
        return false;
    }
    return true;
}

// Every % in the address must be followed by two hex digits, and %00 is not allowed
static bool address_ok(const char *path) {
    for (const char *c = path; *c; c++) {
        if (*c != '%') continue;
        if (!isxdigit((unsigned char)c[1]) || !isxdigit((unsigned char)c[2])) return false;
        if (c[1] == '0' && c[2] == '0') return false;
        c += 2;
    }
    return true;
}

// %XX and + in an address
static void decode_url(const char *in, char *dst, size_t max) {
    size_t j = 0;
    for (size_t i = 0; in[i] && in[i] != '&' && j + 1 < max; i++) {
        if (in[i] == '%' && isxdigit((unsigned char)in[i + 1]) && isxdigit((unsigned char)in[i + 2])) {   // both hex
            char hex[3] = { in[i + 1], in[i + 2], 0 };
            dst[j++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else if (in[i] == '+') dst[j++] = ' ';
        else dst[j++] = in[i];
    }
    dst[j] = 0;
}

static const char *parameter(const char *path, const char *name) {
    const char *q = strchr(path, '?');
    size_t n = strlen(name);
    while (q) {
        q++;
        if (strncmp(q, name, n) == 0 && q[n] == '=') return q + n + 1;
        q = strchr(q, '&');
    }
    return NULL;
}

// Numbers in the address are read strictly. Only decimal digits, with a minus
// sign where allowed, up to the end of the value (& or the end); anything else, or a value outside the range, counts as
// missing. atoi/strtoul took "12abc" as 12, "-1" as 4294967295 and gave undefined results on overflow.
static bool decimal(const char *p, bool sign, int64_t max, int64_t *out) {
    bool neg = false;
    if (sign && *p == '-') { neg = true; p++; }
    if (*p < '0' || *p > '9') return false;
    int64_t v = 0;
    for (; *p >= '0' && *p <= '9'; p++) {
        v = v * 10 + (*p - '0');
        if (v > max + (neg ? 1 : 0)) return false;
    }
    if (*p && *p != '&') return false;
    *out = neg ? -v : v;
    return true;
}

static int integer(const char *path, const char *name, int standard) {
    const char *p = parameter(path, name);
    int64_t v;
    return p && decimal(p, true, INT32_MAX, &v) ? (int)v : standard;
}

// An unsigned 32-bit number (a CRC or a size), 0 if missing (or not a plain number)
static uint32_t number_u32(const char *path, const char *name) {
    const char *p = parameter(path, name);
    int64_t v;
    return p && decimal(p, false, UINT32_MAX, &v) ? (uint32_t)v : 0;
}

// A file name from the address: decoded, without slashes and control characters, at most FILE_NAME_MAX bytes
static bool file_name(const char *path, char *name, size_t max) {
    const char *p = parameter(path, "name");
    char tmp[256];
    decode_url(p ? p : "", tmp, sizeof tmp);
    size_t j = 0;
    for (size_t i = 0; tmp[i] && j + 1 < max && j < FILE_NAME_MAX; i++) {
        unsigned char c = (unsigned char)tmp[i];
        if (c < 0x20 || c == '/' || c == '\\' || c == '"') continue;
        name[j++] = (char)c;
    }
    while (j > 0 && (name[j - 1] & 0xC0) == 0x80) j--;    // do not cut in the middle of a UTF-8 character
    if (j > 0 && (unsigned char)name[j - 1] >= 0xC0) j--;
    name[j] = 0;
    char *s = name;
    while (*s == ' ') s++;
    if (s != name) memmove(name, s, strlen(s) + 1);
    return name[0] != 0;
}

// Puts s as a JSON string (with quotes). Returns the number of bytes.
static size_t json_string(char *dst, size_t max, const char *s, size_t smax) {
    size_t k = 0;
    if (max < 3) return 0;
    dst[k++] = '"';
    for (size_t j = 0; j < smax && s[j] && k + 8 < max; j++) {
        unsigned char c = (unsigned char)s[j];
        if (c == '"' || c == '\\') { dst[k++] = '\\'; dst[k++] = (char)c; }
        else if (c < 0x20) k += (size_t)snprintf(dst + k, max - k, "\\u%04x", c);
        else dst[k++] = (char)c;
    }
    dst[k++] = '"';
    dst[k] = 0;
    return k;
}

// The list is built in pieces in answer[] while it is sent (as the export). With many files and long
// names (a name can take up to about 390 bytes as JSON) it does not fit in answer[] at once. No Content-Length: the answer
// ends when the connection is closed (HTTP/1.0).
#define FILES_ENTRY_MAX 640u    // room kept for one entry: the name escaped (at most 64 x 6 bytes) and the numbers
#define FILES_END_MAX   160u    // room kept for the end of the list

static long files_part(connection_t *a) {
    if (a->files_next > FILE_SLOTS) return 0;                 // done
    char *json = a->answer;
    size_t max = sizeof a->answer, n = 0;
    if (a->files_next == 0 && !a->files_any) n += (size_t)snprintf(json + n, max - n, "{\"files\":[");
    while (a->files_next < FILE_SLOTS && n + FILES_ENTRY_MAX < max) {
        int i = a->files_next++;
        const file_header_t *h = file_header(i);
        if (!h) continue;
        n += (size_t)snprintf(json + n, max - n, "%s{\"slot\":%d,\"name\":", a->files_any ? "," : "", i);
        n += json_string(json + n, max - n, h->name, sizeof h->name);
        const uint32_t *ft; const uint16_t *fs;
        int32_t st[FILE_STARTS_MAX];
        int fp = file_fp(i, &ft, &fs), sides = file_fp_starts(i, st, FILE_STARTS_MAX);
        n += (size_t)snprintf(json + n, max - n, ",\"count\":%lu,\"enc\":\"%s\",\"size\":%lu,\"fp\":%d,\"sides\":%d,\"log\":%s}",
                              (unsigned long)h->captions, srt_encoding_name((srt_encoding_t)h->encoding),
                              (unsigned long)h->length, fp, sides,
                              file_is_log(i) ? "true" : "false");   // the page offers no Use for a log
        a->files_any = true;
    }
    if (a->files_next == FILE_SLOTS && n + FILES_END_MAX < max) {
        // Space instead of slots
        n += (size_t)snprintf(json + n, max - n,
                              "],\"count\":%d,\"used\":%lu,\"total\":%lu,\"free\":%lu,\"max\":%lu,\"fpMax\":%d}",
                              file_count(), (unsigned long)file_used(), (unsigned long)file_total(),
                              (unsigned long)file_free_bytes(), (unsigned long)FILE_MAX, FILE_FP_MAX);
        a->files_next++;
    }
    if (n >= max) n = max - 1;
    return (long)n;
}

static void answer_files(struct tcp_pcb *pcb, connection_t *a) {
    a->header_length = (uint32_t)snprintf(a->answer_header, sizeof a->answer_header,
        "HTTP/1.0 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nCache-Control: no-store\r\n\r\n");
    a->header_sent = 0;
    a->dst = NULL; a->out_length = 0; a->out_sent = 0;
    a->files_list = true; a->files_next = 0; a->files_any = false;
    a->export = true; a->exp_error = false;
    a->close_conn = true;
    append(pcb, a);
}

#define STATUS_END_MAX 400u     // room kept for "look" and the font names after the text rows

// You changed the time from the dashboard: the TV shows the clock in its corner for a while,
// as after the remote's Left and Right (not while the clock stands still: there is nothing to see)
static void time_changed(void) {
    player_info_t i;
    player_get_info(&i);
    if (i.mode != CLOCK_STOP) player_corner_show(PLAYER_ADJ_CORNER_MS);
}

static void answer_status(struct tcp_pcb *pcb, connection_t *a) {
    player_info_t s;
    player_get_info(&s);
    disc_log_info_t d;
    disc_log_get_info(&d);
    static const char *modes[] = { "stopped", "playing", "paused" };
    char side_start[16] = "null";                       // the file's offset at the start of the side (ms)
    int32_t ss;
    if (player_side_start(&ss)) snprintf(side_start, sizeof side_start, "%ld", (long)ss);
    uint32_t cc_ok, cc_err; int cc_high;
    web_cc_numbers(&cc_ok, &cc_err, &cc_high);
    const char *view;
    int dot = sync_view(&view);                         // the page's status agrees with the TV
    char *json = a->answer;
    size_t max = sizeof a->answer, n = 0;
    n += (size_t)snprintf(json + n, max - n,
        "{\"version\":\"" LINE21_VERSION "\",\"half\":\"%s\",\"source\":%d,\"state\":\"%s\",\"clock\":%lu,\"offset\":%ld,\"record\":%s,\"recording\":%s,"
        "\"recorded\":%lu,\"damaged\":%lu,\"bytes\":%lu,\"files\":%lu,\"max\":%lu,\"cc\":%s,\"ccState\":\"%s\",\"ccOk\":%lu,\"ccErr\":%lu,\"ccHigh\":%d,"
        "\"buttons\":%d,\"learning\":%s,\"menu\":%s,\"disc\":%s,\"auto\":%s,\"clockShown\":%s,"
        "\"sync\":\"%s\",\"fingerprint\":%d,\"sideStart\":%s,\"sideStarts\":%d,\"mem\":%lu,\"memLow\":%lu,"
        "\"hidden\":%s,\"syncBad\":%d,\"pin\":\"%s\",\"dot\":%d,\"view\":\"%s\","
        "\"disclog\":{\"on\":%s,\"seconds\":%lu,\"bytes\":%lu,\"max\":%lu,\"part\":%d,\"marks\":%d,\"last\":",
        ota_half() == 0 ? "A" : ota_half() == 1 ? "B" : "",    // the firmware half that runs
        s.source, modes[s.mode], (unsigned long)s.clock_ms, (long)s.adjust_ms,
        s.recording ? "true" : "false", s.recording_now ? "true" : "false",
        (unsigned long)s.recorded, (unsigned long)s.recorded_damaged, (unsigned long)s.recorded_bytes, (unsigned long)file_version,
        (unsigned long)FILE_MAX, web_cc_found() ? "true" : "false", web_cc_state(), (unsigned long)cc_ok, (unsigned long)cc_err, cc_high,
        settings_button_count(), menu_learn_running() ? "true" : "false", menu_is_open() ? "true" : "false",
        s.disc_picture ? "true" : "false", s.automatic ? "true" : "false", settings.clock_visible ? "true" : "false",
        player_magic_mode(), player_fp_count(), side_start, player_side_starts(), (unsigned long)mem_free_now(), (unsigned long)mem_lowest(),
        menu_subtitles_hidden() ? "true" : "false", web_sync_unstable(), settings.web_code,   // the page is logged in
        dot, view,                                                    // the TV's status dot and Info's word
        d.pa ? "true" : "false", (unsigned long)d.seconds, (unsigned long)d.byte, (unsigned long)d.max, d.part, d.marks);
    n += json_string(json + n, max - n, d.latest_file, sizeof d.latest_file);
    n += (size_t)snprintf(json + n, max - n, "},\"net\":");                    // the Wi-Fi network's name
    n += json_string(json + n, max - n, wifi_network(), 33);
    // The phone setup network (the password is only on the TV)
    // "here" = this page came in on the phone setup network (it then offers to choose the home network)
    n += (size_t)snprintf(json + n, max - n, ",\"ap\":{\"on\":%s,\"ssid\":\"%s\",\"phones\":%d,\"left\":%lu,\"ch\":%d,\"here\":%s}",
                          ap_active() ? "true" : "false", ap_ssid(), ap_clients(), (unsigned long)ap_seconds_left(), ap_channel(),
                          ap_is_local(&pcb->local_ip, &pcb->remote_ip) ? "true" : "false");
    n += (size_t)snprintf(json + n, max - n, ",\"text\":[");
    // The text rows may only fill the buffer up to the room kept for the end (a row of control characters takes
    // 6 bytes each), so that the end below always fits and n never passes max
    size_t text_max = max - STATUS_END_MAX;
    for (int i = 0; i < s.text_count && n + 16 < text_max; i++) {
        if (i) json[n++] = ',';
        n += json_string(json + n, text_max - n, s.text[i], sizeof s.text[i]);
    }
    // The appearance, the same settings as in the TV menu
    n += (size_t)snprintf(json + n, max - n, "],\"look\":{\"line\":%d,\"maxLine\":%d,\"font\":%d,\"yellow\":%d,\"box\":%d,"
                          "\"interlace\":%d,\"caps\":%d,\"size\":%d,\"fonts\":[", settings.line, MAX_LINE, settings.ts, settings.yellow, settings.black,
                          settings.interlace, settings.caps, settings.text_size == 1);
    for (int i = 0; i < font_count(); i++) {
        if (i) json[n++] = ',';
        n += json_string(json + n, max - n, font_name(i), 64);
    }
    n += (size_t)snprintf(json + n, max - n, "]}}");
    if (n >= max) n = max - 1;
    send_reply(pcb, a, "200 OK", "application/json", NULL, json, n);
}

// Memory for Settings › Advanced. The page asks only while that view is open.
extern char __flash_binary_end;          // the linker's end of the firmware (linked at XIP_BASE in its half)
static void answer_system(struct tcp_pcb *pcb, connection_t *a) {
    mem_report_t m;
    mem_report(&m);
    char *json = a->answer;
    int n = snprintf(json, sizeof a->answer,
        "{\"flash\":%lu,\"fw\":%lu,\"fwPart\":%lu,\"half\":\"%s\",\"filesUsed\":%lu,\"files\":%d,\"filesTotal\":%lu,"
        "\"settings\":%lu,\"ram\":%lu,\"free\":%lu,\"low\":%lu,\"c0\":[%lu,%lu,%s],\"c1\":[%lu,%lu],\"net\":[%lu,%lu,%s],\"conn\":[%lu,%lu]}",
        (unsigned long)PICO_FLASH_SIZE_BYTES, (unsigned long)((uintptr_t)&__flash_binary_end - XIP_BASE), (unsigned long)FW_PART_SIZE,
        ota_half() == 0 ? "A" : ota_half() == 1 ? "B" : "", (unsigned long)file_used(), file_count(), (unsigned long)file_total(),
        (unsigned long)FLASH_SECTOR_SIZE, (unsigned long)(SRAM_END - SRAM_BASE), (unsigned long)mem_free_now(), (unsigned long)mem_lowest(),
        (unsigned long)m.c0_used, (unsigned long)m.c0_size, m.c0_measured ? "true" : "false", (unsigned long)m.c1_used, (unsigned long)m.c1_size,
        (unsigned long)m.net_used, (unsigned long)m.net_size, m.net_started ? "true" : "false", (unsigned long)m.conn_used, (unsigned long)m.conn_size);
    if (n < 0) n = 0;
    if ((size_t)n >= sizeof a->answer) n = (int)sizeof a->answer - 1;
    send_reply(pcb, a, "200 OK", "application/json", NULL, json, (size_t)n);
}

// Magic Sync: setting, state, captions toward the confirmation, the latest score. The events are left out
// (they are in the Line21 log)
static void answer_sync(struct tcp_pcb *pcb, connection_t *a) {
    player_magic_info_t m;
    player_magic_get(&m);
    char *json = a->answer;
    size_t max = sizeof a->answer;
    char score[16] = "null";
    if (m.score_valid) snprintf(score, sizeof score, "%.1f", (double)m.score);
    int n = snprintf(json, max,
        "{\"mode\":\"%s\",\"state\":\"%s\",\"n\":%d,\"need\":%d,\"score\":%s,\"seconds\":%lu,\"now\":%lu,\"nr\":%lu,"
        "\"speed\":%.6f,\"speedText\":\"%s\",\"by\":\"%s\"}",
        player_magic_choice_name(settings.magic_choice), player_magic_mode(), m.n, m.needed, score, (unsigned long)m.seconds,
        (unsigned long)(time_us_64() / 1000000u), (unsigned long)player_magic_event_nr(), m.rate, m.rate_text, m.lock_how);
    if (n < 0) n = 0;
    if ((size_t)n >= max) n = (int)max - 1;
    send_reply(pcb, a, "200 OK", "application/json", NULL, json, (size_t)n);
}

// Content-Disposition with the file name: ASCII version plus UTF-8 per RFC 5987
static void attachment(const char *name, size_t name_max, char *extra, size_t emax, bool ascii_only) {
    char ascii[70], encoded[200];
    size_t j = 0, k = 0;
    for (size_t i = 0; i < name_max && name[i]; i++) {
        unsigned char c = (unsigned char)name[i];
        if (j + 1 < sizeof ascii) ascii[j++] = (c >= 0x20 && c < 0x7F && c != '"' && c != '\\') ? (char)c : '_';
        if (k + 4 < sizeof encoded) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')
                encoded[k++] = (char)c;
            else k += (size_t)snprintf(encoded + k, sizeof encoded - k, "%%%02X", c);
        }
    }
    ascii[j] = 0; encoded[k] = 0;
    if (ascii_only) snprintf(extra, emax, "Content-Disposition: attachment; filename=\"%s\"\r\n", ascii);
    else snprintf(extra, emax, "Content-Disposition: attachment; filename=\"%s\"; filename*=UTF-8''%s\r\n", ascii, encoded);
}

static void answer_get(struct tcp_pcb *pcb, connection_t *a) {
    int slot = integer(a->path, "slot", -1);
    const file_header_t *h = file_header(slot);
    if (!h) { text_answer(pcb, a, "404 Not Found", "There is no file in that slot."); return; }
    char extra[400];
    attachment(h->name, sizeof h->name, extra, sizeof extra, false);
    printf("Web: sending %s (%lu bytes)\n", h->name, (unsigned long)h->length);
    size_t nl = strnlen(h->name, sizeof h->name);
    bool txt = nl > 4 && strcmp(h->name + nl - 4, ".txt") == 0;
    a->from_flash = true; a->pkg_version = file_version;
    send_reply(pcb, a, "200 OK", txt ? "text/plain; charset=utf-8" : "application/x-subrip; charset=utf-8", extra, file_data(slot), h->length);
}

// The Magic Sync package (.l21) for a file: the SRT file and everything Magic Sync has learned about
// it (the fingerprint block with side starts, rate and statistics). Sent straight from flash, so no buffer is needed.
static void answer_package(struct tcp_pcb *pcb, connection_t *a) {
    int slot = integer(a->path, "slot", -1);
    const file_header_t *h = file_header(slot);
    if (!h || file_is_log(slot)) { text_answer(pcb, a, "404 Not Found", "There is no subtitle file in that slot."); return; }
    // Only for a whole film, so that half-learned packages are not passed on
    if (!player_film_done(slot)) { text_answer(pcb, a, "409 Conflict", "Not ready: every side must be synced and played to its end first."); return; }
    const uint8_t *fp = NULL;
    uint32_t fp_len = file_fp_block(slot, &fp);
    char name[FILE_NAME_MAX + 8];
    size_t nl = strnlen(h->name, sizeof h->name);
    if (nl > 4 && strcasecmp(h->name + nl - 4, ".srt") == 0) nl -= 4;
    snprintf(name, sizeof name, "%.*s.l21", (int)nl, h->name);
    // Version 3 names the SRT file it was made for by its CRC-32 (the file's identity), so
    // that its Magic Sync data goes only to exactly that file. Versions 1 and 2 are not read.
    uint32_t head[5] = { 0x5031324Cu, 3u, h->length, fp_len, file_crc(slot) };   // "L21P"
    memcpy(a->answer, head, sizeof head);
    uint32_t total = (uint32_t)sizeof head + h->length + fp_len + 4u;
    char extra[400];
    for (int attempt = 0; attempt < 2; attempt++) {      // a long name with å, ä, ö: without the UTF-8 name if the header gets too long
        attachment(name, sizeof name, extra, sizeof extra, attempt == 1);
        a->header_length = (uint32_t)snprintf(a->answer_header, sizeof a->answer_header,
            "HTTP/1.0 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %lu\r\n%s"
            "Connection: close\r\nCache-Control: no-store\r\n\r\n", (unsigned long)total, extra);
        if (a->header_length < sizeof a->answer_header) break;
    }
    if (a->header_length >= sizeof a->answer_header) a->header_length = sizeof a->answer_header - 1;
    printf("Web: sending the package %s (%lu bytes, fingerprint %lu bytes)\n", name, (unsigned long)total, (unsigned long)fp_len);
    a->header_sent = 0;
    a->dst = (const uint8_t *)a->answer; a->out_length = sizeof head; a->out_sent = 0;
    a->pkg = true; a->pkg_phase = 0; a->pkg_slot = slot; a->pkg_crc = 0; a->pkg_version = file_version; a->from_flash = true;
    a->pkg_fp = fp; a->pkg_fp_len = fp_len;
    a->exp_error = false;
    a->close_conn = true;
    append(pcb, a);
}

// The sides' status for a file
static void answer_sides(struct tcp_pcb *pcb, connection_t *a) {
    int slot = integer(a->path, "slot", -1);
    // "done" from what is saved; the chosen file's sides below come from memory, so it is asked separately
    // (cheap: its times are known). Another file is read through once, for both.
    const player_sides_t *sdp = file_header(slot) ? player_sides_read(slot) : NULL;
    if (!sdp) { text_answer(pcb, a, "404 Not Found", "There is no file in that slot."); return; }
    bool done = sdp->selected ? player_film_done(slot) : !file_is_log(slot) && player_sides_done(sdp);   // own buffer
    char *json = a->answer;
    size_t max = sizeof a->answer, n = 0;
    n += (size_t)snprintf(json + n, max - n, "{\"slot\":%d,\"current\":%s,\"playingUnknown\":%s,\"speed\":%.6f,\"speedText\":\"%s\","
                          "\"fileEnd\":%lu,\"done\":%s,\"numbered\":%s,\"sides\":[", slot, sdp->selected ? "true" : "false", sdp->playing_unknown ? "true" : "false",
                          sdp->rate, sdp->rate_text, (unsigned long)sdp->file_end, done ? "true" : "false", sdp->numbered ? "true" : "false");
    for (int i = 0; i < sdp->n && n + 200 < max; i++) {
        const player_side_t *x = &sdp->s[i];
        n += (size_t)snprintf(json + n, max - n, "%s{\"nr\":%d,\"start\":%ld,\"end\":%lld,\"endBy\":\"%s\",\"confirmed\":%lu,"
                              "\"need\":%lu,\"maxMs\":%ld,\"green\":%s,\"playing\":%s,\"captions\":%d,\"label\":%d}", i ? "," : "", i + 1, (long)x->start,
                              (long long)x->end, x->end_of_file ? "file" : "next", (unsigned long)x->confirmed_s, (unsigned long)x->required_s,
                              (long)x->max_ms, x->green ? "true" : "false", x->playing ? "true" : "false",
                              player_side_captions(slot, x->start, x->end, x->end_of_file), x->label);
    }
    n += (size_t)snprintf(json + n, max - n, "]}");
    if (n >= max) n = max - 1;
    send_reply(pcb, a, "200 OK", "application/json", NULL, json, n);
}

// Synced SRT file for a side.
// Built in pieces in the connection's answer[] while it is sent (append), so that the shared buffer is not
// needed: the download works while the disc log or a recording is running. The SRT file has Content-Length (the file in
// flash does not change; if it is replaced meanwhile the connection is broken).
static void answer_export(struct tcp_pcb *pcb, connection_t *a) {
    int slot = integer(a->path, "slot", -1), nr = integer(a->path, "side", 0);
    if (!file_header(slot)) { text_answer(pcb, a, "404 Not Found", "There is no file in that slot."); return; }
    char name[80];
    uint32_t count = 0;
    long n = player_export_begin(&a->exp, slot, nr, name, sizeof name, &count);
    if (n < 0) {
        if (n == PLAYER_EXPORT_NO_SIDE) text_answer(pcb, a, "404 Not Found", "That side is not known for this file.");
        else if (n == PLAYER_EXPORT_NOT_GREEN) text_answer(pcb, a, "409 Conflict", "This side is not green yet, so the synced file is not offered. See the side list for what is missing.");
        else text_answer(pcb, a, "500 Internal Server Error", "The file could not be read.");
        return;
    }
    if (count == 0) {
        text_answer(pcb, a, "404 Not Found", "There are no subtitles between this side's start and end in the file.");
        return;
    }
    char extra[400];
    char length[40];
    snprintf(length, sizeof length, "Content-Length: %ld\r\n", n);
    for (int attempt = 0; attempt < 2; attempt++) {      // a long name with å, ä, ö: without the UTF-8 name if the header gets too long
        attachment(name, sizeof name, extra, sizeof extra, attempt == 1);
        a->header_length = (uint32_t)snprintf(a->answer_header, sizeof a->answer_header,
            "HTTP/1.0 200 OK\r\nContent-Type: %s\r\n%s%sConnection: close\r\nCache-Control: no-store\r\n\r\n",
            "application/x-subrip; charset=utf-8", length, extra);
        if (a->header_length < sizeof a->answer_header) break;
    }
    if (a->header_length >= sizeof a->answer_header) a->header_length = sizeof a->answer_header - 1;
    a->header_sent = 0;
    a->dst = NULL; a->out_length = 0; a->out_sent = 0;
    a->export = true; a->exp_error = false;
    a->close_conn = true;
    append(pcb, a);
}

// An upload goes straight into flash as it arrives, 256 bytes at a time through the stack,
// so it needs no buffer: it works while the log runs, and a file can be up to FILE_MAX. upload_start checks what can be
// checked before the body (size, space, the name); upload_feed writes the body; the SRT file is saved as soon as it is
// whole, and a package's fingerprint block (fp bytes after it) is written after it. handle_upload answers at the end.
static srt_info_t up_info;          // one upload at a time: up_owner, from upload_start to its answer or its end
static int up_slot, up_fp_result;
static bool up_replace_said;
static bool numbers_ok(const char *path);

static void upload_name(connection_t *a, char *name, size_t n) {
    if (!file_name(a->path, name, n)) snprintf(name, n, "unnamed.srt");
}

static void upload_start(struct tcp_pcb *pcb, connection_t *a) {
    char name[FILE_NAME_MAX + 1];
    upload_name(a, name, sizeof name);
    if (!numbers_ok(a->path)) { text_answer(pcb, a, "400 Bad Request", "A number in the address is not valid."); return; }
    int fp = integer(a->path, "fp", 0);
    if (fp < 0 || fp > (int)FILE_FP_SLOT || (uint32_t)fp >= a->content || (fp > 0 && !parameter(a->path, "id"))) {
        text_answer(pcb, a, "400 Bad Request", "The package is damaged. Nothing was saved.");
        return;
    }
    uint32_t length = a->content - (uint32_t)fp;
    if (length > FILE_MAX) {
        text_answer(pcb, a, "413 Payload Too Large", "Too large: %lu kB (max %lu kB)", (unsigned long)((length + 1023u) / 1024u),
                    (unsigned long)(FILE_MAX / 1024u));
        return;
    }
    if (up_owner || file_upload_open()) { text_answer(pcb, a, "503 Service Unavailable", "Another upload is in progress."); return; }
    int slot = file_find(name);
    if (slot >= 0 && integer(a->path, "replace", 0) != 1) {
        text_answer(pcb, a, "409 Conflict", "A file named \"%s\" already exists. Nothing was saved.", name);
        return;
    }
    if (slot < 0 && file_free() < 0) {
        text_answer(pcb, a, "507 Insufficient Storage", "Line21 holds at most %d files. Delete a file first.", FILE_SLOTS);
        return;
    }
    int r = file_upload_begin(length, name);
    if (r == -3) {
        text_answer(pcb, a, "507 Insufficient Storage", "Not enough space: %lu kB free. Delete a file first.",
                    (unsigned long)(file_free_bytes() / 1024u));
        return;
    }
    if (r) { text_answer(pcb, a, "503 Service Unavailable", "Line21 cannot save files right now. Try again in a moment."); return; }
    a->post_load = true; a->upload = true; a->up_state = UP_FILE; a->up_srt = length;
    up_owner = a;
    up_fp_result = fp > 0 ? -4 : 0;
    printf("Web: receiving %s, %lu bytes%s\n", name, (unsigned long)length, fp > 0 ? " and Magic Sync data" : "");
}

// The SRT file is whole: it is saved (the store settles its slot now), and the fingerprint block may follow
static void upload_file_done(struct tcp_pcb *pcb, connection_t *a) {
    char name[FILE_NAME_MAX + 1];
    upload_name(a, name, sizeof name);
    up_replace_said = integer(a->path, "replace", 0) == 1;
    int r = file_upload_end(name, up_replace_said, &up_info, &up_slot);
    a->up_state = UP_DONE;
    if (r) printf("Web: %s was not saved (%s)\n", name, r == -1 ? "not an SRT file" : r == -4 ? "the name exists" :
                  r == -5 ? "too many files" : "flash error");
    if (r == -1) { text_answer(pcb, a, "400 Bad Request", "This does not look like an SRT file (no time lines found). Nothing was saved."); return; }
    if (r == -4) { text_answer(pcb, a, "409 Conflict", "A file named \"%s\" already exists. Nothing was saved.", name); return; }
    if (r == -5) { text_answer(pcb, a, "507 Insufficient Storage", "Line21 holds at most %d files. Delete a file first.", FILE_SLOTS); return; }
    if (r) { text_answer(pcb, a, "500 Internal Server Error", "Could not write to the flash memory."); return; }
    printf("Web: saved %s in slot %d: %lu captions, %s. First caption (%lu ms): %s\n", name, up_slot + 1,
           (unsigned long)up_info.captions, srt_encoding_name(up_info.encoding), (unsigned long)up_info.first_ms, up_info.first_text);
    // Always after the save. A new file never inherits Magic Sync data: it belongs to the content
    player_file_changed(up_slot, false);
    uint32_t fp = a->content - a->up_srt;
    if (!fp) return;
    // The package names the SRT file it was made for by its CRC-32; only that file gets the block
    if (number_u32(a->path, "id") != file_crc(up_slot)) { up_fp_result = -5; a->up_state = UP_SKIP; return; }
    up_fp_result = file_fp_import_begin(up_slot, fp);
    a->up_state = up_fp_result ? UP_SKIP : UP_FP;
}

static void upload_feed(struct tcp_pcb *pcb, connection_t *a, struct pbuf *p, uint16_t pos, uint16_t n) {
    uint8_t piece[256];
    while (n > 0 && !a->close_conn) {
        uint32_t o = a->received_n;                    // the body's bytes so far
        uint16_t k = n < sizeof piece ? n : (uint16_t)sizeof piece;
        if (o < a->up_srt && k > a->up_srt - o) k = (uint16_t)(a->up_srt - o);   // the file's end, then the block
        pbuf_copy_partial(p, piece, k, pos);
        if (a->up_state == UP_FILE) {
            if (file_upload_put(piece, k)) {
                file_upload_cancel();
                a->up_state = UP_DONE;
                printf("Web: the upload was not saved (flash error)\n");
                text_answer(pcb, a, "500 Internal Server Error", "Could not write to the flash memory.");
                return;
            }
        } else if (a->up_state == UP_FP && file_fp_import_put(piece, k)) {
            file_upload_cancel();
            up_fp_result = -2;
            a->up_state = UP_SKIP;
        }
        a->received_n += k; pos += k; n -= k;
        if (a->up_state == UP_FILE && a->received_n == a->up_srt) upload_file_done(pcb, a);
    }
}

static void handle_upload(struct tcp_pcb *pcb, connection_t *a) {
    if (a->up_state == UP_FP) {
        up_fp_result = file_fp_import_end();
        a->up_state = UP_DONE;
    }
    a->upload = false;
    if (up_owner == a) up_owner = NULL;
    const char *ms = "";
    if (a->content > a->up_srt) {
        printf("Web: Magic Sync data from the package: %s\n", up_fp_result == 0 ? "restored" : up_fp_result == -5 ?
               "made for another version of the file" : up_fp_result == -2 ? "flash error" : "damaged");
        ms = up_fp_result == 0 ? " Magic Sync data restored." : " The Magic Sync data did not match this file and was left out.";
        player_file_changed(up_slot, false);         // the fingerprint and side starts are read again
    }
    text_answer(pcb, a, "200 OK", "Saved: %s – %lu subtitles, %s.%s First subtitle: %s", file_header(up_slot) ? file_header(up_slot)->name : "",
              (unsigned long)up_info.captions, srt_encoding_name(up_info.encoding), ms, up_info.first_text);
}

static void handle_rename(struct tcp_pcb *pcb, connection_t *a) {
    int slot = integer(a->path, "slot", -1);
    char name[FILE_NAME_MAX + 1];
    if (!file_header(slot)) { text_answer(pcb, a, "404 Not Found", "There is no file in that slot."); return; }
    if (!file_name(a->path, name, sizeof name)) { text_answer(pcb, a, "400 Bad Request", "The name is empty."); return; }
    int exists = file_find(name);
    if (exists >= 0 && exists != slot) {
        text_answer(pcb, a, "409 Conflict", "A file named \"%s\" already exists. Choose another name.", name);
        return;
    }
    int r = file_rename(slot, name);           // written anew beside the old one, so it needs space for a while
    if (r == -3) { text_answer(pcb, a, "507 Insufficient Storage", "Not enough space to rename it. Delete a file first."); return; }
    if (r != 0) { text_answer(pcb, a, "500 Internal Server Error", "Could not write to the flash memory."); return; }
    printf("Web: slot %d is now called %s\n", slot + 1, name);
    text_answer(pcb, a, "200 OK", "Renamed to \"%s\".", name);
}

// A command from the web page in the Line21 log, with its numbers only (never text such as a PIN code).
// The time (every 10 min) and marks (in the log already) are left out.
static void log_command(const char *cmd, const char *path) {
    if (!disc_log_on || !strcmp(cmd, "time") || !strcmp(cmd, "mark")) return;
    if (!strcmp(cmd, "key") && menu_panel_open()) return;     // the keys would spell out the Wi-Fi password
    static const char *const names[] = { "k", "v", "on", "slot", "ms" };
    char row[96];
    int n = snprintf(row, sizeof row, "WEB %s", cmd);
    const char *k = parameter(path, "k");
    char key[16] = "";
    if (k) decode_url(k, key, sizeof key);
    if (!strcmp(cmd, "look") && key[0]) n += snprintf(row + n, sizeof row - (size_t)n, " %s", key);   // the setting's name
    for (size_t i = 0; i < sizeof names / sizeof names[0] && n < (int)sizeof row; i++) {
        if (!strcmp(cmd, "look") && i == 0) continue;
        if (parameter(path, names[i])) {
            int v = integer(path, names[i], -1);
            if (!strcmp(cmd, "key") && i == 0 && v >= 0 && v < BUTTON_COUNT)
                n += snprintf(row + n, sizeof row - (size_t)n, " %s", settings_button_name(v));
            else n += snprintf(row + n, sizeof row - (size_t)n, " %s=%d", names[i], v);
        }
    }
    disc_log_note(row);
}

static void handle_control(struct tcp_pcb *pcb, connection_t *a) {
    char cmd[16];
    const char *p = parameter(a->path, "cmd");
    decode_url(p ? p : "", cmd, sizeof cmd);
    // The remote on the dashboard goes through cmd=key, as the real remote
    if      (strcmp(cmd, "stop") == 0)    player_stop();
    else if (strcmp(cmd, "adjust") == 0) {             // the Timing sheet's larger steps
        int ms = integer(a->path, "ms", 0);
        // The Timing sheet sends the sum of its steps when you tap Set (at most 10 h either way)
        if (ms == 0 || ms < -36000000 || ms > 36000000) { text_answer(pcb, a, "400 Bad Request", "Adjust by at most 10 hours."); return; }
        player_adjust(ms);
        time_changed();
    }
    else if (strcmp(cmd, "source") == 0)  player_choose(integer(a->path, "slot", -1));
    else if (strcmp(cmd, "record") == 0)  player_recording(integer(a->path, "on", 0) == 1);
    else if (strcmp(cmd, "subs") == 0)    menu_set_subtitles_hidden(integer(a->path, "on", 1) == 0);   // shown or hidden
    else if (strcmp(cmd, "learn") == 0)   { menu_learn(); request_redraw(); }   // the TV shows the first button directly
    else if (strcmp(cmd, "reset") == 0)   { player_reset(); time_changed(); }   // the Timing sheet's Reset to 0:00:00
    else if (strcmp(cmd, "time") == 0) {               // The browser's local time, for the log names
        const char *t = parameter(a->path, "t");
        int64_t v;
        if (t && decimal(t, false, 99999999999LL, &v) && v > 1600000000LL) file_set_time(v);   // strict
    }
    else if (strcmp(cmd, "key") == 0) {                // The web page's remote buttons
        int k = integer(a->path, "k", -1);
        if (k < 0 || k >= BUTTON_COUNT) { text_answer(pcb, a, "400 Bad Request", "Unknown button."); return; }
        if (menu_learn_running()) { text_answer(pcb, a, "409 Conflict", "Remote setup is running: use the real remote."); return; }
        menu_button(k);
        request_redraw();
    }
    else if (strcmp(cmd, "syncmode") == 0) { player_magic_choice(integer(a->path, "v", 0)); request_redraw(); }
    else if (strcmp(cmd, "auto") == 0)    player_automatic(integer(a->path, "on", 1) == 1);
    else if (strcmp(cmd, "clockshow") == 0) { settings.clock_visible = integer(a->path, "on", 1) == 1; settings_changed = true; request_redraw(); }
    else if (strcmp(cmd, "disclog") == 0) {
        if (integer(a->path, "on", 0) == 1) {
            if (!disc_log_start()) {
                text_answer(pcb, a, "503 Service Unavailable", buffer_owner != BUFFER_FREE && buffer_owner != BUFFER_DISC_LOG ?
                          "Busy: a caption recording or firmware update is running." : "Not enough space. Delete a file first.");
                return;
            }
        } else disc_log_stop();
    }
    else if (strcmp(cmd, "newcode") == 0) {
        // The current code is required (a wrong code counts as a login attempt). The answer contains the
        // new code, so that it can be typed in on other devices; this browser gets the new cookie.
        uint64_t now = time_us_64();
        if (now < t_next_attempt) { text_answer(pcb, a, "429 Too Many Requests", "Wait a moment and try again."); return; }
        char old[16];
        const char *g = parameter(a->path, "old");
        decode_url(g ? g : "", old, sizeof old);
        if (strcmp(old, settings.web_code) != 0) {
            errors_in_row++;
            t_next_attempt = now + WRONG_CODE_WAIT_US;
            printf("Web: wrong code when changing the code (%lu in a row)\n", (unsigned long)errors_in_row);
            text_answer(pcb, a, "403 Forbidden", "That is not the current PIN. Nothing was changed.");
            return;
        }
        errors_in_row = 0;
        settings_new_web_code();
        request_redraw();
        char extra[128];
        cookie(extra, sizeof extra);
        int n = snprintf(a->answer, sizeof a->answer, "%s", settings.web_code);   // only the code: the page shows it
        send_reply(pcb, a, "200 OK", "text/plain; charset=utf-8", extra, a->answer, (size_t)n);
        return;
    }
    else if (strcmp(cmd, "look") == 0) {              // The appearance from the web page (the same as the TV menu)
        const char *k = parameter(a->path, "k");
        int v = integer(a->path, "v", -1);
        char name[16];
        decode_url(k ? k : "", name, sizeof name);
        if (strcmp(name, "line") == 0 && v >= 0 && v <= MAX_LINE) settings.line = (int16_t)v;
        else if (strcmp(name, "font") == 0 && v >= 0 && v < font_count()) settings.ts = (int8_t)v;
        else if (strcmp(name, "yellow") == 0 && (v == 0 || v == 1)) settings.yellow = (uint8_t)v;
        else if (strcmp(name, "box") == 0 && (v == 0 || v == 1)) settings.black = (uint8_t)v;
        else if (strcmp(name, "interlace") == 0 && (v == 0 || v == 1)) settings.interlace = (uint8_t)v;
        else if (strcmp(name, "caps") == 0 && (v == 0 || v == 1)) settings.caps = (uint8_t)v;
        else if (strcmp(name, "size") == 0 && (v == 0 || v == 1)) settings.text_size = (uint8_t)v;
        else { text_answer(pcb, a, "400 Bad Request", "Unknown setting or value."); return; }
        settings_changed = true;
        request_redraw();
    }
    else if (strcmp(cmd, "resetsettings") == 0) {
        settings_restore();
        request_redraw();
        text_answer(pcb, a, "200 OK", "Settings reset. Remote, Wi-Fi, PIN and files are kept.");
        return;
    }
    else if (strcmp(cmd, "update") == 0) {             // Firmware update mode
        if (file_writing() || up_owner) {   // a file is being written (an upload does not take the buffer)
            text_answer(pcb, a, "409 Conflict", "Line21 is writing a file (log, recording, upload or download). Stop it and try again.");
            return;
        }
        if (!usb_computer()) {
            text_answer(pcb, a, "409 Conflict", "Connect Line21 to a computer first. If it is connected, try another USB cable: some only carry power.");
            return;
        }
        request_update_mode();
        text_answer(pcb, a, "200 OK", "Line21 restarts as the USB drive RP2350. Copy the .uf2 file to it.");
        return;
    }
    else if (strcmp(cmd, "setupnet") == 0) {           // on=1 start (or show on the TV again), 0 stop
        int on = integer(a->path, "on", -1);
        if (on != 0 && on != 1) { text_answer(pcb, a, "400 Bad Request", "Unknown value."); return; }
        if (on == 1 && !web_address()[0]) { text_answer(pcb, a, "409 Conflict", "Wi-Fi is not connected."); return; }
        ap_request(on == 1);                           // core 1 starts or stops it after this network callback
    }
    else if (strcmp(cmd, "forgetwifi") == 0) {         // forget the saved network
        if (!wifi_forget_possible()) { text_answer(pcb, a, "409 Conflict", "No saved network is in use right now."); return; }
        wifi_forget_request();                         // core 1, a second later: this answer gets out first
    }
    else if (strcmp(cmd, "setupinfo") == 0) {          // the network's name and password for the label;
        char name[16];                                 // only on request (not in /status), never printed
        ap_name(name, sizeof name);
        int n = snprintf(a->answer, sizeof a->answer, "%s\n%s", name, settings.ap_password);
        send_reply(pcb, a, "200 OK", "text/plain; charset=utf-8", NULL, a->answer, (size_t)n);
        return;
    }
    else if (strcmp(cmd, "mark") == 0) {
        char text[64];
        const char *t = parameter(a->path, "text");
        decode_url(t ? t : "", text, sizeof text);
        disc_log_mark(text);
    }
    else { text_answer(pcb, a, "400 Bad Request", "Unknown command."); return; }
    log_command(cmd, a->path);
    text_answer(pcb, a, "200 OK", "OK");
}

// The firmware update's steps (ota.c checks the order and the state)
static void handle_fw(struct tcp_pcb *pcb, connection_t *a) {
    char cmd[12], msg[160];
    const char *p = parameter(a->path, "cmd");
    decode_url(p ? p : "", cmd, sizeof cmd);
    int r;
    if (strcmp(cmd, "begin") == 0)       r = ota_begin(number_u32(a->path, "size"), number_u32(a->path, "crc"), msg, sizeof msg);
    else if (strcmp(cmd, "part") == 0) {
        if (!a->fw_part) { text_answer(pcb, a, "400 Bad Request", "The part is missing."); return; }
        r = ota_part(number_u32(a->path, "off"), shared_buffer, a->received_n, number_u32(a->path, "crc"), msg, sizeof msg);
        a->fw_part = false; fw_receiving = false;     // written (or refused): the next part may come
    }
    else if (strcmp(cmd, "finish") == 0) r = ota_finish(msg, sizeof msg);
    else if (strcmp(cmd, "cancel") == 0) { ota_cancel("canceled on the web page"); r = 200; snprintf(msg, sizeof msg, "Canceled."); }
    else { text_answer(pcb, a, "400 Bad Request", "Unknown command."); return; }
    text_answer(pcb, a, r == 200 ? "200 OK" : r == 400 ? "400 Bad Request" : r == 409 ? "409 Conflict" : "500 Internal Server Error",
                "%s", msg);
}

// Choosing the home network from a phone on the phone setup network
static void answer_wifi(struct tcp_pcb *pcb, connection_t *a) {
    const wifi_web_net_t *nets;
    bool scanning;
    int count = wifi_web_nets(&nets, &scanning);
    const char *name, *why;
    int t = wifi_web_try(&name, &why);
    static const char *const tries[] = { "none", "joining", "joined", "failed" };
    char *json = a->answer;
    size_t max = sizeof a->answer, n = 0;
    n += (size_t)snprintf(json + n, max - n, "{\"scanning\":%s,\"nets\":[", scanning ? "true" : "false");
    // Room for the end (name, address, PIN, network: up to about 520 bytes with escaped names) is kept, and an entry
    // takes at most about 230 bytes (a name of 32 control characters is 194 escaped), so n never passes max
    for (int i = 0; i < count && n + 240 + 600 < max; i++) {
        n += (size_t)snprintf(json + n, max - n, "%s{\"n\":", i ? "," : "");
        n += json_string(json + n, max - n, nets[i].name, sizeof nets[i].name);
        n += (size_t)snprintf(json + n, max - n, ",\"s\":%d,\"o\":%s}", nets[i].step, nets[i].open_net ? "true" : "false");
    }
    n += (size_t)snprintf(json + n, max - n, "],\"try\":\"%s\",\"name\":", tries[t >= 0 && t <= 3 ? t : 0]);
    n += json_string(json + n, max - n, name, 33);
    n += (size_t)snprintf(json + n, max - n, ",\"why\":\"%s\",\"addr\":\"%s\",\"pin\":\"%s\",\"net\":", why, web_address(), settings.web_code);
    n += json_string(json + n, max - n, wifi_network(), 33);
    n += (size_t)snprintf(json + n, max - n, "}");
    if (n >= max) n = max - 1;
    send_reply(pcb, a, "200 OK", "application/json", NULL, json, n);
}

static void handle_wifi(struct tcp_pcb *pcb, connection_t *a) {
    char cmd[8];
    const char *p = parameter(a->path, "cmd");
    decode_url(p ? p : "", cmd, sizeof cmd);
    if (strcmp(cmd, "scan") == 0) { wifi_web_scan(); text_answer(pcb, a, "200 OK", "OK"); return; }
    if (strcmp(cmd, "join") != 0) { text_answer(pcb, a, "400 Bad Request", "Unknown command."); return; }
    // The body is in answer[] after a '?' (on_recv), so that parameter() reads it like an address
    size_t body = a->received_n <= BODY_MAX ? a->received_n : 0;     // on_recv copied at most BODY_MAX bytes
    a->answer[0] = '?';
    a->answer[1 + body] = 0;
    char name[40], password[KB_TEXT_MAX + 2];
    const char *pn = parameter(a->answer, "n"), *pp = parameter(a->answer, "p");
    decode_url(pn ? pn : "", name, sizeof name);
    decode_url(pp ? pp : "", password, sizeof password);
    bool zero = strstr(a->answer, "%00") != NULL;            // a name or password cut short by a zero byte
    memset(a->answer, 0, 2 + body);                          // the password does not stay in the connection's buffer
    size_t nl = strlen(name), pl = strlen(password);
    if (zero || !pn || nl == 0 || nl > 32) { memset(password, 0, sizeof password); text_answer(pcb, a, "400 Bad Request", "The network's name must be 1 to 32 characters."); return; }
    if (pl != 0 && (pl < 8 || pl > KB_TEXT_MAX)) { memset(password, 0, sizeof password); text_answer(pcb, a, "400 Bad Request", "A Wi-Fi password has 8 to 63 characters."); return; }
    wifi_web_join(name, password);                           // core 1 tries it after this network callback
    memset(password, 0, sizeof password);
    text_answer(pcb, a, "200 OK", "OK");
}

// Every number the dashboard sends is checked before anything is done, so a malformed
// value is refused rather than read as a default that is itself an action (e.g. slot -1 = subtitles off). "k" is left
// out: cmd=look sends a setting's name in it (integer() still reads a malformed key number as -1, which does nothing).
static bool numbers_ok(const char *path) {
    // read by integer() (int32, a sign allowed), then by number_u32() and cmd=time (no sign)
    static const char *const signed_names[] = { "slot", "on", "v", "ms", "side", "start", "nr", "fp", "replace" };
    static const char *const unsigned_names[] = { "size", "crc", "off", "id" };
    int64_t v;
    for (size_t i = 0; i < sizeof signed_names / sizeof signed_names[0]; i++) {
        const char *p = parameter(path, signed_names[i]);
        if (p && !decimal(p, true, INT32_MAX, &v)) return false;
    }
    for (size_t i = 0; i < sizeof unsigned_names / sizeof unsigned_names[0]; i++) {
        const char *p = parameter(path, unsigned_names[i]);
        if (p && !decimal(p, false, UINT32_MAX, &v)) return false;
    }
    const char *t = parameter(path, "t");
    return !t || decimal(t, false, 99999999999LL, &v);
}

static void handle(struct tcp_pcb *pcb, connection_t *a) {
    bool get = strcmp(a->method, "GET") == 0, post = strcmp(a->method, "POST") == 0;
    const char *s = a->path;
    if (!numbers_ok(s)) { text_answer(pcb, a, "400 Bad Request", "A number in the address is not valid."); return; }
    if (get && (strcmp(s, "/") == 0 || strncmp(s, "/?", 2) == 0))
        send_reply(pcb, a, "200 OK", "text/html; charset=utf-8", NULL, PAGE_HTML, sizeof PAGE_HTML - 1);
    else if (get && strcmp(s, "/files") == 0)        answer_files(pcb, a);
    else if (get && strcmp(s, "/status") == 0)       answer_status(pcb, a);
    else if ((get && strcmp(s, "/wifi") == 0) || (post && strncmp(s, "/wifi?", 6) == 0)) {
        if (!ap_is_local(&pcb->local_ip, &pcb->remote_ip)) text_answer(pcb, a, "403 Forbidden", "Only on Line21's phone setup network.");
        else if (get) answer_wifi(pcb, a);
        else handle_wifi(pcb, a);
    }
    else if (get && strcmp(s, "/sync") == 0)         answer_sync(pcb, a);
    else if (get && strcmp(s, "/system") == 0)       answer_system(pcb, a);
    else if (post && strncmp(s, "/clearfp", 8) == 0) {
        int slot = integer(s, "slot", -1);
        const file_header_t *h = file_header(slot);
        if (!h) { text_answer(pcb, a, "404 Not Found", "There is no file in that slot."); return; }
        char name[64];
        snprintf(name, sizeof name, "%.60s", h->name);
        int r = player_clear_fp(slot);
        if (r != 0) text_answer(pcb, a, "500 Internal Server Error", "Could not clear the fingerprint.");
        else text_answer(pcb, a, "200 OK", "Fingerprint and side starts cleared for \"%s\".", name);
    }
    else if (post && strncmp(s, "/forgetside", 11) == 0) {
        int slot = integer(s, "slot", -1);
        if (!file_header(slot)) { text_answer(pcb, a, "404 Not Found", "There is no file in that slot."); return; }
        int r = player_forget_side(slot, (int32_t)integer(s, "start", -2000000000));
        if (r == -4) text_answer(pcb, a, "404 Not Found", "That side is not known for this file.");
        else if (r == -5) text_answer(pcb, a, "409 Conflict", "Side in use. Stop the disc, then Adjust › Reset to 0:00:00.");
        else if (r == -6) text_answer(pcb, a, "503 Service Unavailable", "Line21 is busy with a log, a recording or an upload. Try again when it has finished.");
        else if (r != 0) text_answer(pcb, a, "500 Internal Server Error", "Could not forget the side.");
        else text_answer(pcb, a, "200 OK", "Side forgotten.");
    }
    else if (post && strncmp(s, "/sidenumber", 11) == 0) {
        int slot = integer(s, "slot", -1);
        if (!file_header(slot)) { text_answer(pcb, a, "404 Not Found", "There is no file in that slot."); return; }
        int nr = integer(s, "nr", 0);
        int r = player_set_side_number(slot, (int32_t)integer(s, "start", -2000000000), nr);
        if (r == -4) text_answer(pcb, a, "404 Not Found", "That side is not known for this file.");
        else if (r == -7) text_answer(pcb, a, "409 Conflict", "That number does not fit the other sides.");
        else if (r == -6) text_answer(pcb, a, "503 Service Unavailable", "Line21 is busy with a log, a recording or an upload. Try again when it has finished.");
        else if (r != 0) text_answer(pcb, a, "500 Internal Server Error", "Could not save the side number.");
        else text_answer(pcb, a, "200 OK", "Saved as side %d.", nr);
    }
    else if (get && strncmp(s, "/download", 9) == 0) answer_get(pcb, a);
    else if (get && strncmp(s, "/sides", 6) == 0)    answer_sides(pcb, a);
    else if (get && strncmp(s, "/export", 7) == 0)   answer_export(pcb, a);
    else if (get && strncmp(s, "/package", 8) == 0)  answer_package(pcb, a);
    else if (post && strncmp(s, "/upload", 7) == 0)  handle_upload(pcb, a);
    else if (post && strncmp(s, "/fw?", 4) == 0)     handle_fw(pcb, a);
    else if (post && strncmp(s, "/rename", 7) == 0)  handle_rename(pcb, a);
    else if (post && strncmp(s, "/control", 8) == 0) handle_control(pcb, a);
    else if (post && strncmp(s, "/login", 6) == 0)   handle_login(pcb, a);
    else if (post && strncmp(s, "/delete", 7) == 0) {
        int slot = integer(s, "slot", -1);
        const file_header_t *h = file_header(slot);
        if (!h) { text_answer(pcb, a, "404 Not Found", "There is no file in that slot."); return; }
        char name[64];
        snprintf(name, sizeof name, "%s", h->name);
        player_file_changed(slot, true);
        // With what Magic Sync learned about it, as the page's question says (file_erase does it)
        if (file_erase(slot) == 0) {
            printf("Web: slot %d deleted (%s)\n", slot + 1, name);
            text_answer(pcb, a, "200 OK", "Deleted \"%s\".", name);
        } else text_answer(pcb, a, "500 Internal Server Error", "Could not delete the file.");
    }
    else text_answer(pcb, a, "404 Not Found", "Not found.");
}

// Copies the next word (up to white space, at most max - 1 characters) to dst and moves *p past it. False = no more words.
static bool next_word(const char **p, char *dst, size_t max) {
    while (isspace((unsigned char)**p)) (*p)++;
    size_t n = 0;
    while (n < max - 1 && **p && !isspace((unsigned char)**p)) dst[n++] = *(*p)++;
    dst[n] = 0;
    return n > 0;
}

// Reads the request line and Content-Length when the whole header has arrived.
// Content-Length is found as a header field (any case, not inside another line) and must be 1-9 digits.
static bool parse_header(connection_t *a) {
    a->header[a->hlen] = 0;
    const char *p = a->header;               // not sscanf: it alone would add 21 kB to the firmware
    if (!next_word(&p, a->method, sizeof a->method) || !next_word(&p, a->path, sizeof a->path)) return false;
    char cl[16];
    a->content = 0;
    if (header_field(a, "Content-Length", cl, sizeof cl)) {
        size_t n = strlen(cl);
        while (n && (cl[n - 1] == ' ' || cl[n - 1] == '\t')) cl[--n] = 0;
        if (n == 0 || n > 9 || strspn(cl, "0123456789") != n) return false;
        a->content = (uint32_t)strtoul(cl, NULL, 10);
    }
    return true;
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    connection_t *a = arg;
    if (a && !a->close_conn) a->idle = 0;   // bytes after the answer do not keep the connection alive
    if (!p) { finish(pcb, a); return ERR_OK; }
    if (err != ERR_OK || !a || a->close_conn) { tcp_recved(pcb, p->tot_len); pbuf_free(p); return ERR_OK; }

    uint16_t pos = 0;
    if (!a->header_done) {
        // Copy until the header ends ("\r\n\r\n")
        while (pos < p->tot_len && a->hlen < (int)sizeof a->header - 1) {
            a->header[a->hlen++] = (char)pbuf_get_at(p, pos++);
            if (a->hlen >= 4 && memcmp(a->header + a->hlen - 4, "\r\n\r\n", 4) == 0) { a->header_done = true; break; }
        }
        if (!a->header_done && a->hlen >= (int)sizeof a->header - 1) {
            text_answer(pcb, a, "400 Bad Request", "Request header too long.");
        } else if (a->header_done) {
            if (!parse_header(a)) text_answer(pcb, a, "400 Bad Request", "Bad request.");
            // On the box's own network every name points to the box (DNS); a phone checking for
            // the internet gets sent to the page, so that it offers to open it ("sign in to network")
            else if (ap_is_local(&pcb->local_ip, &pcb->remote_ip) && !host_ok(a))
                send_reply(pcb, a, "302 Found", "text/plain; charset=utf-8", "Location: http://192.168.4.1/\r\n", "Line21", 6);
            else if (!verify(pcb, a)) { }       // The error answer has been sent
            else if (strcmp(a->method, "POST") == 0 && strncmp(a->path, "/upload", 7) == 0) {
                if (a->content == 0) text_answer(pcb, a, "400 Bad Request", "The file is empty.");
                else upload_start(pcb, a);                // straight into flash, no buffer to take
            } else if (strcmp(a->method, "POST") == 0 && strncmp(a->path, "/fw?", 4) == 0 && a->content > 0) {
                // A firmware part goes into shared_buffer, which the update owns from its start to its end
                char c[8];
                const char *q = parameter(a->path, "cmd");
                decode_url(q ? q : "", c, sizeof c);
                if (strcmp(c, "part") != 0 || a->content > OTA_PART)
                    text_answer(pcb, a, "413 Payload Too Large", "Request body too large.");
                else if (fw_receiving || !ota_part_wanted(a->content))
                    text_answer(pcb, a, "409 Conflict", "No firmware update is running, or a part is already arriving. Start again.");
                else { a->post_load = true; a->fw_part = true; fw_receiving = true; }
            } else if (a->content > BODY_MAX) {
                text_answer(pcb, a, "413 Payload Too Large", "Request body too large.");
            } else if (a->content == 0) {
                handle(pcb, a);
            }
        }
    }
    // The body (only uploads are saved)
    if (a->header_done && !a->close_conn && pos < p->tot_len) {
        uint16_t n = p->tot_len - pos;
        if (a->upload) {                              // straight into flash
            if (a->received_n + n > a->content) n = (uint16_t)(a->content - a->received_n);
            upload_feed(pcb, a, p, pos, n);
            n = 0;                                    // counted in received_n already
        } else if (a->post_load && (!a->fw_part || buffer_owner == BUFFER_FIRMWARE)) {   // not after a cancel
            if (a->received_n + n > a->content) n = (uint16_t)(a->content - a->received_n);
            pbuf_copy_partial(p, shared_buffer + a->received_n, n, pos);
        } else if (!a->post_load && strncmp(a->path, "/wifi?cmd=join", 14) == 0 && ap_is_local(&pcb->local_ip, &pcb->remote_ip)) {
            // The small body of POST /wifi?cmd=join, kept in answer[] after a '?' (handle_wifi); only on the
            // phone setup network, so that a password is never left in a buffer that nothing reads
            if (a->received_n + n > a->content) n = (uint16_t)(a->content - a->received_n);
            if (a->received_n + n <= BODY_MAX) pbuf_copy_partial(p, a->answer + 1 + a->received_n, n, pos);
        }
        a->received_n += n;
    }
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    if (a->header_done && !a->close_conn && a->content > 0 && a->received_n >= a->content) handle(pcb, a);
    return ERR_OK;
}

static err_t on_sent(void *arg, struct tcp_pcb *pcb, u16_t len) {
    (void)len;
    connection_t *a = arg;
    if (!a) return ERR_OK;
    a->idle = 0;
    append(pcb, a);
    if (a->exp_error) {                                 // The export was aborted, the download should fail
        tcp_arg(pcb, NULL); tcp_recv(pcb, NULL); tcp_sent(pcb, NULL); tcp_err(pcb, NULL); tcp_poll(pcb, NULL, 0);
        upload_lost(a);
        conn_free(a);
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    if (a->close_conn && a->header_sent >= a->header_length && a->out_sent >= a->out_length &&
        tcp_sndqueuelen(pcb) == 0) finish(pcb, a);
    return ERR_OK;
}

static void on_error(void *arg, err_t err) {
    (void)err;
    connection_t *a = arg;                  // the connection is already gone in lwIP
    if (a) {
        upload_lost(a);
        if (a->fw_part) fw_receiving = false;
        conn_free(a);
    }
}

// Every 2 s: a connection without traffic is closed (with nothing received after 4 s, otherwise after 10 s).
// A request that has not arrived whole in time is also closed, even if bytes keep trickling in.
static err_t on_poll(void *arg, struct tcp_pcb *pcb) {
    connection_t *a = arg;
    if (!a) return ERR_OK;
    a->idle++;
    bool too_slow = !a->close_conn &&
        time_us_64() - a->t_accepted > (a->post_load ? UPLOAD_TIME_US : REQUEST_TIME_US);
    if (too_slow && (conn_slow++ & 31u) == 0)
        printf("Web: a request did not arrive in time, closed (%lu so far)\n", (unsigned long)conn_slow);
    if (!too_slow && a->close_conn && (a->header_sent < a->header_length || a->out_sent < a->out_length || a->export))
        append(pcb, a);                 // try again if lwIP's heap was full (tcp_write failed with nothing in flight)
    if (too_slow || a->idle >= (a->hlen == 0 ? 2 : 5)) {
        tcp_arg(pcb, NULL); tcp_recv(pcb, NULL); tcp_sent(pcb, NULL); tcp_err(pcb, NULL); tcp_poll(pcb, NULL, 0);
        upload_lost(a);
        if (a->fw_part) fw_receiving = false;
        conn_free(a);
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    return ERR_OK;
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)arg;
    if (err != ERR_OK || !pcb) return ERR_VAL;
    connection_t *a = conn_new();
    if (!a) {                                         // all slots taken: the browser tries again
        if ((conn_refused++ & 31u) == 0) printf("Web: all %d connections busy, refused (%lu so far)\n", CONN_MAX, (unsigned long)conn_refused);
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    a->t_accepted = time_us_64();
    tcp_arg(pcb, a);
    tcp_poll(pcb, on_poll, 4);
    tcp_recv(pcb, on_recv);
    tcp_sent(pcb, on_sent);
    tcp_err(pcb, on_error);
    return ERR_OK;
}

void web_start(void) {
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (!pcb || tcp_bind(pcb, IP_ANY_TYPE, 80) != ERR_OK) { printf("Web: could not start the server\n"); return; }
    pcb = tcp_listen_with_backlog(pcb, 4);
    tcp_accept(pcb, on_accept);
}
