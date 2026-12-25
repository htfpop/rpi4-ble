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

int main(void) {
    struct wifi_setup s;
    wifi_setup_init(&s, "old", "oldpassword");
    assert(!wifi_setup_busy(&s));
    type(&s, "ssid My Home\r\n");
    assert(strcmp(s.next.ssid, "My Home") == 0 && wifi_setup_busy(&s));
    assert(strcmp(s.next.password, "oldpassword") == 0);
    type(&s, "password\rshort\r");
    assert(strcmp(s.next.password, "oldpassword") == 0);
    type(&s, "password\rhunter2hunter\bz\r");
    assert(strcmp(s.next.password, "hunter2huntez") == 0 && !s.secret);
    assert(type(&s, "save\r") == WIFI_SAVE && s.next.magic == WIFI_MAGIC);
    type(&s, "cancel\r");
    assert(strcmp(s.next.ssid, "old") == 0 && !wifi_setup_busy(&s));
    type(&s, "ssid \r");
    type(&s, "ssid 123456789012345678901234567890123\r");
    assert(strcmp(s.next.ssid, "old") == 0);
    for (int i = 0; i < 500; i++) wifi_setup_key(&s, 'x'); /* no overflow */
    assert(s.len == sizeof(s.line) - 1);
    type(&s, "\r");
    assert(type(&s, "forget\r") == WIFI_FORGET);
    printf("\nwifi_setup: all passed\n");
    return 0;
}
