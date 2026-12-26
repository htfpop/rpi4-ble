/* Pico W key server: mutual TLS, then release the AES key on a BOOTSEL press.
 *
 * LED: slow blink       joining Wi-Fi or waiting for the Pi
 *      double blink     Pi authenticated, press BOOTSEL
 *      steady           key sent
 *      rapid blink      failed (bad client or bad request)
 */
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "pico/unique_id.h"
#include "hardware/flash.h"
#include "hardware/watchdog.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"
#include "hardware/structs/ioqspi.h"
#include "hardware/structs/sio.h"

#include "lwip/altcp.h"
#include "lwip/altcp_tls.h"
#include "lwip/netif.h"
#include "lwip/udp.h"
#include "lwip/icmp.h"
#include "lwip/inet_chksum.h"
#include "lwip/raw.h"
#include "lwip/prot/ip4.h"
#include "mbedtls/ssl.h"
#include "mbedtls/platform_time.h"
#include "mbedtls/x509_crt.h"

#include "pico_secrets.h"
#include "wifi_setup.h"

#define TLS_PORT 8443
#define FIND_PORT 8444
#define REQUEST_TIMEOUT_MS 30000

static enum { WAITING, NEED_PRESS, SENT, FAILED } state = WAITING;
static struct altcp_pcb *client;
static uint32_t since_ms; /* when the client connected or asked */
static char request[16];
static size_t request_len;

/* For the status screen. Nothing here is secret. */
static unsigned connections, keys_sent, failures;
static const char *last_failure = "none";
static char last_peer[48] = "none";
static bool saved_settings; /* from flash, not built in */

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

/* The last flash sector. Dragging a new .uf2 on leaves it alone. */
#define SAVED_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)
static struct wifi_setup wifi;
static uint32_t typed_ms; /* last keystroke */

mbedtls_ms_time_t mbedtls_ms_time(void) { return to_ms_since_boot(get_absolute_time()); }

/* BOOTSEL shares the flash chip select, so flash must be idle while reading. */
/* From Raspberry Pi's pico-examples (BSD-3-Clause), see THIRD-PARTY-NOTICES.md. */
static bool __no_inline_not_in_flash_func(bootsel_pressed)(void) {
    const uint CS_PIN_INDEX = 1;
    uint32_t flags = save_and_disable_interrupts();
    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl,
                    GPIO_OVERRIDE_LOW << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
    for (volatile int i = 0; i < 1000; ++i) {}
    bool pressed = !(sio_hw->gpio_hi_in & (1u << CS_PIN_INDEX));
    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl,
                    GPIO_OVERRIDE_NORMAL << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
    restore_interrupts(flags);
    return pressed;
}

static void load_wifi(void) {
    const struct wifi_settings *saved = (const void *)(XIP_BASE + SAVED_OFFSET);
    if (saved->magic == WIFI_MAGIC && memchr(saved->ssid, 0, sizeof(saved->ssid)) &&
        memchr(saved->password, 0, sizeof(saved->password)))
        wifi_setup_init(&wifi, saved->ssid, saved->password), saved_settings = true;
    else
        wifi_setup_init(&wifi, WIFI_SSID, WIFI_PASSWORD);
}

/* NULL erases the saved settings. */
static void store_wifi(const struct wifi_settings *settings) {
    static uint8_t page[FLASH_PAGE_SIZE];
    memset(page, 0xff, sizeof(page));
    if (settings) memcpy(page, settings, sizeof(*settings));
    uint32_t flags = save_and_disable_interrupts();
    flash_range_erase(SAVED_OFFSET, FLASH_SECTOR_SIZE);
    if (settings) flash_range_program(SAVED_OFFSET, page, sizeof(page));
    restore_interrupts(flags);
}

static const char *status_text(void) {
    static char text[96];
    static const char *names[] = {"waiting for the Pi", "waiting for BOOTSEL", "key sent", "failed"};
    int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    if (link != CYW43_LINK_UP)
        snprintf(text, sizeof(text), "not on Wi-Fi (status %d; -1 failed, -2 network not found, -3 wrong password)", link);
    else
        snprintf(text, sizeof(text), "%s, IP %s", names[state], ip4addr_ntoa(netif_ip4_addr(netif_default)));
    return text;
}

static void print_status(void) {
    uint8_t mac[6] = {0};
    char id[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    uint32_t up = now_ms() / 1000;
    bool joined = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) == CYW43_LINK_UP;
    cyw43_wifi_get_mac(&cyw43_state, CYW43_ITF_STA, mac);
    pico_get_unique_board_id_string(id, sizeof(id));

    printf("\n---- Network ----\n"
           "  State        %s\n"
           "  Wi-Fi name   %s (%s)\n"
           "  MAC address  %02x:%02x:%02x:%02x:%02x:%02x\n",
           status_text(), wifi.current.ssid, saved_settings ? "saved on the Pico" : "built in",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    if (joined) {
        int32_t rssi;
        printf("  IP address   %s\n", ip4addr_ntoa(netif_ip4_addr(netif_default)));
        printf("  Netmask      %s\n", ip4addr_ntoa(netif_ip4_netmask(netif_default)));
        printf("  Gateway      %s\n", ip4addr_ntoa(netif_ip4_gw(netif_default)));
        if (cyw43_wifi_get_rssi(&cyw43_state, &rssi) == 0) printf("  Signal       %ld dBm\n", (long)rssi);
    }
    printf("---- Key server ----\n"
           "  Ports        TLS %d, discovery UDP %d\n"
           "  Connections  %u\n"
           "  Keys sent    %u\n"
           "  Failures     %u (last: %s)\n"
           "  Last client  %s\n"
           "---- Device ----\n"
           "  Board ID     %s\n"
           "  Firmware     built %s %s\n"
           "  Uptime       %lud %02lu:%02lu:%02lu\n",
           TLS_PORT, FIND_PORT, connections, keys_sent, failures, last_failure, last_peer, id,
           __DATE__, __TIME__, (unsigned long)(up / 86400), (unsigned long)(up / 3600 % 24),
           (unsigned long)(up / 60 % 60), (unsigned long)(up % 60));
}

/* Menu option 7: four echo requests, one a second, without blocking. */
#define PING_ID 0x5042
#define PING_COUNT 4
static struct raw_pcb *ping_pcb;
static ip_addr_t ping_addr;
static int ping_sent, ping_got; /* ping_sent > 0 while running */
static uint32_t ping_ms;
static bool ping_answered;

static u8_t on_ping(void *arg, struct raw_pcb *pcb, struct pbuf *p, const ip_addr_t *addr) {
    struct icmp_echo_hdr echo;
    u8_t first;
    if (pbuf_copy_partial(p, &first, 1, 0) != 1) return 0;
    u16_t skip = (first & 0x0f) * 4; /* the IP header is still on the front */
    if (!ping_sent || ping_answered || !ip_addr_cmp(addr, &ping_addr) ||
        pbuf_copy_partial(p, &echo, sizeof(echo), skip) != sizeof(echo) ||
        echo.type != ICMP_ER || echo.id != lwip_htons(PING_ID) || echo.seqno != lwip_htons(ping_sent))
        return 0;
    ping_answered = true;
    ping_got++;
    printf("  reply from %s: %lu ms\n", ipaddr_ntoa(addr), (unsigned long)(now_ms() - ping_ms));
    pbuf_free(p);
    return 1;
}

static void send_ping(void) {
    struct pbuf *p = pbuf_alloc(PBUF_IP, sizeof(struct icmp_echo_hdr) + 32, PBUF_RAM);
    if (!p) return;
    memset(p->payload, 'a', p->len);
    struct icmp_echo_hdr *echo = p->payload;
    echo->type = ICMP_ECHO;
    echo->code = 0;
    echo->chksum = 0;
    echo->id = lwip_htons(PING_ID);
    echo->seqno = lwip_htons(++ping_sent);
    echo->chksum = inet_chksum(echo, p->len);
    ping_answered = false;
    ping_ms = now_ms();
    raw_sendto(ping_pcb, p, &ping_addr);
    pbuf_free(p);
}

static void start_ping(const char *target) {
    if (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) != CYW43_LINK_UP) {
        printf("Not on Wi-Fi, cannot ping.\nSelect: ");
    } else if (!*target) {
        ip_addr_copy_from_ip4(ping_addr, *netif_ip4_gw(netif_default));
        goto go;
    } else if (!ipaddr_aton(target, &ping_addr)) {
        printf("That is not an IP address.\nSelect: ");
    } else {
        goto go;
    }
    fflush(stdout);
    return;
go:
    if (!ping_pcb) {
        ping_pcb = raw_new(IP_PROTO_ICMP);
        if (!ping_pcb) return;
        raw_recv(ping_pcb, on_ping, NULL);
    }
    printf("Pinging %s...\n", ipaddr_ntoa(&ping_addr));
    ping_sent = ping_got = 0;
    send_ping();
}

static void run_ping(void) {
    if (!ping_sent || now_ms() - ping_ms < 1000) return;
    if (!ping_answered) printf("  no reply\n");
    if (ping_sent < PING_COUNT) {
        send_ping();
    } else {
        printf("%d of %d answered.\nSelect: ", ping_got, PING_COUNT);
        fflush(stdout);
        ping_sent = 0;
    }
}

static int on_scan(void *env, const cyw43_ev_scan_result_t *result) {
    if (result) wifi_setup_found(&wifi, result->ssid, result->ssid_len, result->rssi);
    return 0;
}

static bool scanning;

static void start_scan(void) {
    cyw43_wifi_scan_options_t options = {0};
    /* A join still in progress would block the scan. */
    if (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) != CYW43_LINK_UP)
        cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
    scanning = cyw43_wifi_scan(&cyw43_state, &options, NULL, on_scan) == 0;
    if (!scanning) wifi_setup_scan_done(&wifi); /* says none were found */
}

/* Changes need the button held, so software on the PC cannot make them alone. */
static void read_serial(void) {
    if (scanning && !cyw43_wifi_scan_active(&cyw43_state)) {
        scanning = false;
        wifi_setup_scan_done(&wifi);
        typed_ms = now_ms();
    }
    /* A menu left open must not block the BOOTSEL press that releases the key. */
    if (wifi_setup_busy(&wifi) && now_ms() - typed_ms > 120000) {
        wifi_setup_cancel(&wifi);
        printf("\nmenu timed out, nothing changed\n");
    }
    run_ping();
    int c;
    while ((c = getchar_timeout_us(0)) != PICO_ERROR_TIMEOUT) {
        typed_ms = now_ms();
        enum wifi_action action = wifi_setup_key(&wifi, c);
        if (action == WIFI_SCAN) start_scan();
        if (action == WIFI_PING) start_ping(wifi.target);
        if (action == WIFI_STATUS) {
            print_status();
            printf("Select: ");
            fflush(stdout);
        }
        if (action != WIFI_SAVE && action != WIFI_FORGET) continue;
        if (!bootsel_pressed()) {
            printf("Not done: hold BOOTSEL while you press Enter (0 = back): ");
            fflush(stdout);
            continue;
        }
        store_wifi(action == WIFI_SAVE ? &wifi.next : NULL);
        printf("Done, restarting. Let go of BOOTSEL.\n");
        sleep_ms(1000);
        watchdog_reboot(0, 0, 0);
        for (;;) {}
    }
}

static void show_led(void) {
    uint32_t t = now_ms();
    bool on;
    if (state == SENT) on = true;
    else if (state == FAILED) on = (t / 80) & 1;
    else if (state == NEED_PRESS) on = t % 1000 < 100 || (t % 1000 >= 200 && t % 1000 < 300);
    else on = (t / 500) & 1;
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

static void drop_client(void) {
    if (!client) return;
    altcp_arg(client, NULL);
    altcp_recv(client, NULL);
    altcp_err(client, NULL);
    if (altcp_close(client) != ERR_OK) altcp_abort(client);
    client = NULL;
}

static void fail(const char *why) {
    printf("FAILED: %s\n", why);
    failures++;
    last_failure = why;
    state = FAILED;
    drop_client();
}

static err_t on_recv(void *arg, struct altcp_pcb *pcb, struct pbuf *p, err_t err) {
    if (!p) { /* the Pi hung up */
        if (state != SENT) fail("the Pi hung up"); else drop_client();
        return ERR_OK;
    }
    size_t room = sizeof(request) - 1 - request_len;
    size_t n = p->tot_len < room ? p->tot_len : room;
    pbuf_copy_partial(p, request + request_len, n, 0);
    request_len += n;
    request[request_len] = 0;
    altcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    /* Data only arrives after the handshake, which required the Pi's cert. */
    if (state == WAITING && strchr(request, '\n')) {
        if (strcmp(request, "GET KEY\n") != 0) { fail("unknown request"); return ERR_OK; }
        state = NEED_PRESS;
        printf("Pi authenticated: press BOOTSEL (no time limit)\n");
        since_ms = now_ms();
    }
    return ERR_OK;
}

static void on_err(void *arg, err_t err) { /* includes failed handshakes */
    client = NULL;
    if (state != SENT) {
        state = FAILED;
        printf("FAILED: connection lost or TLS handshake refused (lwIP error %d)\n", err);
        failures++;
        last_failure = "connection lost or TLS handshake refused";
    }
}

static err_t on_accept(void *arg, struct altcp_pcb *pcb, err_t err) {
    if (err != ERR_OK || !pcb) return ERR_VAL;
    /* One at a time, newest first: with no time limit on the button, a Pi that was
     * power-cycled while waiting would otherwise lock itself out. */
    if (client) {
        printf("replacing the earlier connection\n");
        drop_client();
    }
    client = pcb;
    state = WAITING;
    snprintf(last_peer, sizeof(last_peer), "%s", ipaddr_ntoa(altcp_get_ip(pcb, 0)));
    connections++;
    printf("connection from %s\n", last_peer);
    request_len = 0;
    since_ms = now_ms();
    altcp_recv(pcb, on_recv);
    altcp_err(pcb, on_err);
    return ERR_OK;
}

/* Lets the Pi find this board without a fixed IP. TLS does the trusting. */
static void on_find(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                    const ip_addr_t *addr, u16_t port) {
    if (p->tot_len == 8 && pbuf_memcmp(p, 0, "KEYPICO?", 8) == 0) {
        struct pbuf *reply = pbuf_alloc(PBUF_TRANSPORT, 8, PBUF_RAM);
        if (reply) {
            memcpy(reply->payload, "KEYPICO!", 8);
            udp_sendto(pcb, reply, addr, port);
            printf("answered a discovery request from %s\n", ipaddr_ntoa(addr));
            pbuf_free(reply);
        }
    }
    pbuf_free(p);
}

static bool start_server(void) {
    struct altcp_tls_config *config = altcp_tls_create_config_server_privkey_cert(
        PICO_KEY, sizeof(PICO_KEY), NULL, 0, PICO_CERT, sizeof(PICO_CERT));
    static mbedtls_x509_crt pi_cert;
    mbedtls_x509_crt_init(&pi_cert);
    if (!config || mbedtls_x509_crt_parse(&pi_cert, PI_CERT, sizeof(PI_CERT)) != 0) return false;
    /* lwIP has no server-side client check, so set it on the mbedTLS config,
     * which is the first member of altcp_tls_config. */
    mbedtls_ssl_config *ssl = (mbedtls_ssl_config *)config;
    mbedtls_ssl_conf_ca_chain(ssl, &pi_cert, NULL);
    mbedtls_ssl_conf_authmode(ssl, MBEDTLS_SSL_VERIFY_REQUIRED);

    struct altcp_pcb *pcb = altcp_tls_new(config, IPADDR_TYPE_ANY);
    if (!pcb || altcp_bind(pcb, IP_ANY_TYPE, TLS_PORT) != ERR_OK) return false;
    pcb = altcp_listen(pcb);
    if (!pcb) return false;
    altcp_accept(pcb, on_accept);

    struct udp_pcb *find = udp_new();
    if (!find || udp_bind(find, IP_ANY_TYPE, FIND_PORT) != ERR_OK) return false;
    udp_recv(find, on_find, NULL);
    return true;
}

/* Repeated, because a terminal opened late would miss a one-time message. */
static void report(void) {
    static uint32_t last;
    if (now_ms() - last < 5000) return;
    last = now_ms();
    /* do not talk over the menu */
    if (wifi_setup_busy(&wifi) || (typed_ms && now_ms() - typed_ms < 60000)) return;
    printf("%s  [press Enter for the menu]\n", status_text());
}

static void idle(uint32_t ms) {
    uint32_t end = now_ms() + ms;
    while ((int32_t)(end - now_ms()) > 0) {
        show_led();
        read_serial();
        report();
        cyw43_arch_poll();
        sleep_ms(5);
    }
}

int main(void) {
    stdio_init_all();
    load_wifi();
    if (cyw43_arch_init()) return 1;
    cyw43_arch_enable_sta_mode();
    cyw43_arch_wifi_connect_async(wifi.current.ssid, wifi.current.password, CYW43_AUTH_WPA2_AES_PSK);
    uint32_t tried = now_ms();
    while (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) != CYW43_LINK_UP) {
        idle(100);
        if (now_ms() - tried > 20000 && !wifi_setup_busy(&wifi)) {
            cyw43_arch_wifi_connect_async(wifi.current.ssid, wifi.current.password, CYW43_AUTH_WPA2_AES_PSK);
            tried = now_ms();
        }
    }
    if (!start_server()) {
        printf("FAILED: could not start the server\n");
        state = FAILED;
        for (;;) idle(1000);
    }

    bool was_pressed = true; /* a button already held down does not count */
    for (;;) {
        idle(30);
        bool pressed = bootsel_pressed();
        if (state == NEED_PRESS && client) {
            if (pressed && !was_pressed && !wifi_setup_busy(&wifi)) {
                if (altcp_write(client, PICO_AES_KEY, sizeof(PICO_AES_KEY), TCP_WRITE_FLAG_COPY) == ERR_OK) {
                    altcp_output(client);
                    state = SENT; /* the Pi closes once it has the key */
                    keys_sent++;
                    since_ms = now_ms();
                    printf("button pressed: key sent\n");
                } else {
                    fail("could not send the key");
                }
            }
        } else if (client && now_ms() - since_ms > REQUEST_TIMEOUT_MS) {
            if (state == SENT) drop_client(); else fail("no request from the client");
        }
        was_pressed = pressed;
    }
}
