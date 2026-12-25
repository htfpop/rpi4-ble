/* Wi-Fi settings menu on the serial port. No hardware calls, so it tests on a PC. */
#ifndef WIFI_SETUP_H
#define WIFI_SETUP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_MAGIC 0x57494631u /* "WIF1" */
#define WIFI_MAX_FOUND 15

struct wifi_settings {
    uint32_t magic;
    char ssid[33];
    char password[64];
};

enum wifi_step { STEP_MENU, STEP_SCANNING, STEP_PICK, STEP_NAME, STEP_PASSWORD, STEP_SAVE, STEP_FORGET, STEP_PING };

struct wifi_setup {
    struct wifi_settings current, next; /* in use, and chosen but not saved */
    enum wifi_step step;
    bool changed; /* next differs from what is in use */
    char line[80];
    size_t len;
    struct { char ssid[33]; int rssi; } found[WIFI_MAX_FOUND]; /* strongest first */
    int count;
    char target[40]; /* what to ping; empty means the gateway */
};

enum wifi_action { WIFI_NONE, WIFI_SCAN, WIFI_SAVE, WIFI_FORGET, WIFI_STATUS, WIFI_PING };

void wifi_setup_init(struct wifi_setup *s, const char *ssid, const char *password);
/* Feed one character. SCAN: report results with found() then scan_done().
 * PING: ping s->target. SAVE: write s->next. FORGET: erase the saved settings. */
enum wifi_action wifi_setup_key(struct wifi_setup *s, int c);
void wifi_setup_found(struct wifi_setup *s, const uint8_t *ssid, size_t len, int rssi);
void wifi_setup_scan_done(struct wifi_setup *s);
/* Drop anything unsaved and go back to the menu. */
void wifi_setup_cancel(struct wifi_setup *s);
/* Someone is part-way through a change. */
bool wifi_setup_busy(const struct wifi_setup *s);

#endif
