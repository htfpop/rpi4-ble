#include <stdio.h>
#include <string.h>

#include "wifi_setup.h"

static void help(void) {
    printf("Commands:\n"
           "  ssid NAME  set the 2.4 GHz network name\n"
           "  password   type the password (not shown)\n"
           "  save       hold BOOTSEL and press Enter: store and restart\n"
           "  cancel     drop unsaved changes\n"
           "  show       print the network name\n"
           "  forget     hold BOOTSEL and press Enter: use the built-in settings\n");
}

void wifi_setup_init(struct wifi_setup *s, const char *ssid, const char *password) {
    memset(s, 0, sizeof(*s));
    s->current.magic = WIFI_MAGIC;
    snprintf(s->current.ssid, sizeof(s->current.ssid), "%s", ssid);
    snprintf(s->current.password, sizeof(s->current.password), "%s", password);
    s->next = s->current;
}

bool wifi_setup_busy(const struct wifi_setup *s) {
    return s->len > 0 || s->secret || s->changed;
}

static enum wifi_action run_line(struct wifi_setup *s) {
    const char *line = s->line;
    if (s->secret) {
        s->secret = false;
        if (s->len < 8 || s->len > 63) {
            printf("not changed: a password is 8 to 63 characters\n");
        } else {
            strcpy(s->next.password, line);
            s->changed = true;
            printf("password set; type save to keep it\n");
        }
    } else if (strncmp(line, "ssid ", 5) == 0) {
        if (s->len < 6 || s->len - 5 > 32) {
            printf("not changed: a network name is 1 to 32 characters\n");
        } else {
            strcpy(s->next.ssid, line + 5);
            s->changed = true;
            printf("network set to \"%s\"; type password, or save\n", s->next.ssid);
        }
    } else if (strcmp(line, "password") == 0) {
        s->secret = true;
        printf("password: ");
    } else if (strcmp(line, "save") == 0) {
        return WIFI_SAVE;
    } else if (strcmp(line, "forget") == 0) {
        return WIFI_FORGET;
    } else if (strcmp(line, "cancel") == 0) {
        s->next = s->current;
        s->changed = false;
        printf("changes dropped\n");
    } else if (strcmp(line, "show") == 0) {
        printf("network in use: \"%s\"\n", s->current.ssid);
        if (s->changed) printf("not saved yet: \"%s\"\n", s->next.ssid);
    } else if (s->len) {
        help();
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
    } else if (c >= 32 && c < 127 && s->len < sizeof(s->line) - 1) {
        s->line[s->len++] = (char)c;
        putchar(s->secret ? '*' : c);
    }
    fflush(stdout);
    return action;
}
