#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wifi_setup.h"

static void menu(const struct wifi_setup *s) {
    printf("\n==== Pico key server: Wi-Fi ====\n"
           "  Network: \"%s\"%s\n"
           "  1) Choose a network from a list\n"
           "  2) Type a network name\n"
           "  3) Change the password\n"
           "  4) Save and restart\n"
           "  5) Forget saved settings\n"
           "  6) Network status and device info\n"
           "  7) Ping an address\n"
           "  0) Cancel changes\n"
           "Select: ",
           s->next.ssid, s->changed ? "  (not saved yet)" : "");
}

static void ask(struct wifi_setup *s, enum wifi_step step) {
    s->step = step;
    if (step == STEP_NAME) printf("Network name (0 = back): ");
    if (step == STEP_PASSWORD) printf("Password for \"%s\" (0 = back): ", s->next.ssid);
    if (step == STEP_SAVE) printf("To save \"%s\", hold BOOTSEL and press Enter (0 = back): ", s->next.ssid);
    if (step == STEP_PING) printf("IP address to ping (Enter = router, 0 = back): ");
    if (step == STEP_FORGET) printf("To forget, hold BOOTSEL and press Enter (0 = back): ");
}

static void back(struct wifi_setup *s) {
    s->step = STEP_MENU;
    menu(s);
}

void wifi_setup_init(struct wifi_setup *s, const char *ssid, const char *password) {
    memset(s, 0, sizeof(*s));
    s->current.magic = WIFI_MAGIC;
    snprintf(s->current.ssid, sizeof(s->current.ssid), "%s", ssid);
    snprintf(s->current.password, sizeof(s->current.password), "%s", password);
    s->next = s->current;
}

void wifi_setup_cancel(struct wifi_setup *s) {
    s->next = s->current;
    s->changed = false;
    s->step = STEP_MENU;
    memset(s->line, 0, sizeof(s->line));
    s->len = 0;
}

bool wifi_setup_busy(const struct wifi_setup *s) {
    return s->len > 0 || s->step != STEP_MENU || s->changed;
}

void wifi_setup_found(struct wifi_setup *s, const uint8_t *ssid, size_t len, int rssi) {
    char name[33];
    if (!len || len > 32) return;
    for (size_t i = 0; i < len; i++)
        if (ssid[i] < 32 || ssid[i] == 127) return; /* hidden, or would upset the terminal */
    memcpy(name, ssid, len);
    name[len] = 0;
    int i;
    for (i = 0; i < s->count; i++) {
        if (strcmp(s->found[i].ssid, name) == 0) {
            if (rssi <= s->found[i].rssi) return;
            memmove(&s->found[i], &s->found[i + 1], (size_t)(s->count - i - 1) * sizeof(s->found[0]));
            s->count--;
            break;
        }
    }
    for (i = 0; i < s->count && s->found[i].rssi >= rssi; i++) {}
    if (i == WIFI_MAX_FOUND) return;
    if (s->count == WIFI_MAX_FOUND) s->count--;
    memmove(&s->found[i + 1], &s->found[i], (size_t)(s->count - i) * sizeof(s->found[0]));
    strcpy(s->found[i].ssid, name);
    s->found[i].rssi = rssi;
    s->count++;
}

void wifi_setup_scan_done(struct wifi_setup *s) {
    if (s->step != STEP_SCANNING) return;
    if (!s->count) {
        printf("No networks found. Try again.\n");
        back(s);
        return;
    }
    printf("\n2.4 GHz networks, strongest first:\n");
    for (int i = 0; i < s->count; i++)
        printf("  %2d) %s  (%d dBm)\n", i + 1, s->found[i].ssid, s->found[i].rssi);
    printf("Select a number (0 = back): ");
    s->step = STEP_PICK;
}

static enum wifi_action run_line(struct wifi_setup *s) {
    const char *line = s->line;
    if (strcmp(line, "0") == 0) {
        if (s->step == STEP_MENU) {
            wifi_setup_cancel(s);
            menu(s);
        } else {
            back(s);
        }
        return WIFI_NONE;
    }
    switch (s->step) {
    case STEP_MENU:
        if (strcmp(line, "1") == 0) {
            s->step = STEP_SCANNING;
            s->count = 0;
            printf("Scanning...\n");
            return WIFI_SCAN;
        }
        if (strcmp(line, "2") == 0) ask(s, STEP_NAME);
        else if (strcmp(line, "3") == 0) ask(s, STEP_PASSWORD);
        else if (strcmp(line, "4") == 0) ask(s, STEP_SAVE);
        else if (strcmp(line, "5") == 0) ask(s, STEP_FORGET);
        else if (strcmp(line, "6") == 0) return WIFI_STATUS;
        else if (strcmp(line, "7") == 0) ask(s, STEP_PING);
        else menu(s);
        break;
    case STEP_SCANNING:
        break;
    case STEP_PING:
        snprintf(s->target, sizeof(s->target), "%s", line);
        s->step = STEP_MENU;
        return WIFI_PING;
    case STEP_PICK: {
        char *end;
        long n = strtol(line, &end, 10);
        if (*end || n < 1 || n > s->count) {
            printf("Select a number from 1 to %d (0 = back): ", s->count);
        } else {
            strcpy(s->next.ssid, s->found[n - 1].ssid);
            s->changed = true;
            ask(s, STEP_PASSWORD);
        }
        break;
    }
    case STEP_NAME:
        if (s->len < 1 || s->len > 32) {
            printf("A network name is 1 to 32 characters.\n");
            ask(s, STEP_NAME);
        } else {
            strcpy(s->next.ssid, line);
            s->changed = true;
            ask(s, STEP_PASSWORD);
        }
        break;
    case STEP_PASSWORD:
        if (s->len < 8 || s->len > 63) {
            printf("A password is 8 to 63 characters.\n");
            ask(s, STEP_PASSWORD);
        } else {
            strcpy(s->next.password, line);
            s->changed = true;
            ask(s, STEP_SAVE);
        }
        break;
    case STEP_SAVE:
        return WIFI_SAVE;
    case STEP_FORGET:
        return WIFI_FORGET;
    }
    return WIFI_NONE;
}

enum wifi_action wifi_setup_key(struct wifi_setup *s, int c) {
    enum wifi_action action = WIFI_NONE;
    if (c == '\r' || c == '\n') {
        /* PuTTY sends CR; ignore the LF some terminals add. */
        if (c == '\n' && !s->len) return WIFI_NONE;
        printf("\n");
        s->line[s->len] = 0;
        action = run_line(s);
        memset(s->line, 0, sizeof(s->line));
        s->len = 0;
    } else if (c == 8 || c == 127) {
        if (s->len) { s->len--; printf("\b \b"); }
    } else if (c >= 32 && c != 127 && c < 256 && s->len < sizeof(s->line) - 1) {
        s->line[s->len++] = (char)c;
        putchar(s->step == STEP_PASSWORD ? '*' : c);
    }
    fflush(stdout);
    return action;
}
