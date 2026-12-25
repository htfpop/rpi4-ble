/* gcc -I pico tests/wifi_setup_test.c pico/wifi_setup.c && ./a.out */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "wifi_setup.h"

static enum wifi_action type(struct wifi_setup *s, const char *text) {
    enum wifi_action last = WIFI_NONE;
    for (; *text; text++) {
        enum wifi_action a = wifi_setup_key(s, (unsigned char)*text);
        if (a != WIFI_NONE) last = a;
    }
    return last;
}

static void found(struct wifi_setup *s, const char *name, int rssi) {
    wifi_setup_found(s, (const uint8_t *)name, strlen(name), rssi);
}

int main(void) {
    struct wifi_setup s;
    wifi_setup_init(&s, "old", "oldpassword");
    type(&s, "\r");
    assert(!wifi_setup_busy(&s));

    /* pick from the list, then password, then save */
    assert(type(&s, "1\r\n") == WIFI_SCAN && wifi_setup_busy(&s));
    found(&s, "weak", -80);
    found(&s, "My Home", -70);
    found(&s, "My Home", -40); /* same network, stronger access point */
    found(&s, "", -10);
    found(&s, "bad\x1b[2J", -10);
    assert(s.count == 2 && strcmp(s.found[0].ssid, "My Home") == 0);
    wifi_setup_scan_done(&s);
    type(&s, "7\r");
    assert(s.step == STEP_PICK);
    type(&s, "1\r");
    assert(s.step == STEP_PASSWORD && strcmp(s.next.ssid, "My Home") == 0);
    type(&s, "short\r");
    assert(s.step == STEP_PASSWORD);
    type(&s, "hunter2hunter\bz\r");
    assert(s.step == STEP_SAVE && strcmp(s.next.password, "hunter2huntez") == 0);
    assert(type(&s, "\r") == WIFI_SAVE && s.step == STEP_SAVE); /* can retry without BOOTSEL */
    type(&s, "0\r");
    assert(s.step == STEP_MENU && wifi_setup_busy(&s));
    type(&s, "0\r");
    assert(strcmp(s.next.ssid, "old") == 0 && !wifi_setup_busy(&s));

    type(&s, "2\r123456789012345678901234567890123\r");
    assert(s.step == STEP_NAME && strcmp(s.next.ssid, "old") == 0);
    type(&s, "0\r5\r");
    assert(type(&s, "\r") == WIFI_FORGET);
    wifi_setup_cancel(&s);
    assert(type(&s, "6\r") == WIFI_STATUS);
    assert(type(&s, "7\r10.0.0.1\r") == WIFI_PING && strcmp(s.target, "10.0.0.1") == 0);
    assert(s.step == STEP_MENU && !wifi_setup_busy(&s));
    assert(type(&s, "7\r\r") == WIFI_PING && s.target[0] == 0);
    assert(type(&s, "7\r0\r") == WIFI_NONE && s.step == STEP_MENU);

    for (int i = 0; i < 40; i++) { /* more networks than the list holds */
        char name[8];
        snprintf(name, sizeof(name), "n%d", i);
        found(&s, name, -90 + i);
    }
    assert(s.count == WIFI_MAX_FOUND && s.found[0].rssi == -40 && s.found[1].rssi == -51);
    for (int i = 0; i < 500; i++) wifi_setup_key(&s, 'x'); /* no overflow */
    assert(s.len == sizeof(s.line) - 1);
    printf("\nwifi_setup: all passed\n");
    return 0;
}
