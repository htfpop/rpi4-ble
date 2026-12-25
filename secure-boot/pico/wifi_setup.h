/* Wi-Fi settings typed over the serial port. No hardware calls, so it tests on a PC. */
#ifndef WIFI_SETUP_H
#define WIFI_SETUP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_MAGIC 0x57494631u /* "WIF1" */

struct wifi_settings {
    uint32_t magic;
    char ssid[33];
    char password[64];
};

struct wifi_setup {
    struct wifi_settings current, next; /* in use, and typed but not saved */
    char line[80];
    size_t len;
    bool secret;  /* the next line is a password */
    bool changed; /* next differs from what is in use */
};

enum wifi_action { WIFI_NONE, WIFI_SAVE, WIFI_FORGET };

void wifi_setup_init(struct wifi_setup *s, const char *ssid, const char *password);
/* Feed one character. SAVE: write s->next. FORGET: erase the saved settings. */
enum wifi_action wifi_setup_key(struct wifi_setup *s, int c);
/* Someone is part-way through a change. */
bool wifi_setup_busy(const struct wifi_setup *s);

#endif
