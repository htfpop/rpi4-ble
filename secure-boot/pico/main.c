/* Pico W key server: mutual TLS, then release the AES key on a BOOTSEL press.
 *
 * LED: slow blink       joining Wi-Fi or waiting for the Pi
 *      double blink     Pi authenticated, press BOOTSEL
 *      steady           key sent
 *      rapid blink      failed (bad client, bad request or no press in time)
 */
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"
#include "hardware/structs/ioqspi.h"
#include "hardware/structs/sio.h"

#include "lwip/altcp.h"
#include "lwip/altcp_tls.h"
#include "lwip/netif.h"
#include "lwip/udp.h"
#include "mbedtls/ssl.h"
#include "mbedtls/platform_time.h"
#include "mbedtls/x509_crt.h"

#include "pico_secrets.h"

#define TLS_PORT 8443
#define FIND_PORT 8444
#define PRESS_TIMEOUT_MS 60000
#define REQUEST_TIMEOUT_MS 30000

static enum { WAITING, NEED_PRESS, SENT, FAILED } state = WAITING;
static struct altcp_pcb *client;
static uint32_t since_ms; /* when the client connected or asked */
static char request[16];
static size_t request_len;

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

mbedtls_ms_time_t mbedtls_ms_time(void) { return to_ms_since_boot(get_absolute_time()); }

/* BOOTSEL shares the flash chip select, so flash must be idle while reading. */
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
        printf("Pi authenticated: press BOOTSEL within %d seconds\n", PRESS_TIMEOUT_MS / 1000);
        since_ms = now_ms();
    }
    return ERR_OK;
}

static void on_err(void *arg, err_t err) { /* includes failed handshakes */
    client = NULL;
    if (state != SENT) {
        state = FAILED;
        printf("FAILED: connection lost or TLS handshake refused (lwIP error %d)\n", err);
    }
}

static err_t on_accept(void *arg, struct altcp_pcb *pcb, err_t err) {
    if (err != ERR_OK || !pcb) return ERR_VAL;
    if (client) { altcp_abort(pcb); return ERR_ABRT; } /* one at a time */
    client = pcb;
    state = WAITING;
    printf("connection from %s\n", ipaddr_ntoa(altcp_get_ip(pcb, 0)));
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
    static const char *names[] = {"waiting for the Pi", "waiting for BOOTSEL", "key sent", "failed"};
    int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    if (link != CYW43_LINK_UP)
        printf("joining Wi-Fi (status %d; -1 failed, -2 network not found, -3 wrong password)\n", link);
    else
        printf("%s, IP %s\n", names[state], ip4addr_ntoa(netif_ip4_addr(netif_default)));
}

static void idle(uint32_t ms) {
    uint32_t end = now_ms() + ms;
    while ((int32_t)(end - now_ms()) > 0) {
        show_led();
        report();
        cyw43_arch_poll();
        sleep_ms(5);
    }
}

int main(void) {
    stdio_init_all();
    if (cyw43_arch_init()) return 1;
    cyw43_arch_enable_sta_mode();
    cyw43_arch_wifi_connect_async(WIFI_SSID, WIFI_PASSWORD, CYW43_AUTH_WPA2_AES_PSK);
    uint32_t tried = now_ms();
    while (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) != CYW43_LINK_UP) {
        idle(100);
        if (now_ms() - tried > 20000) {
            cyw43_arch_wifi_connect_async(WIFI_SSID, WIFI_PASSWORD, CYW43_AUTH_WPA2_AES_PSK);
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
            if (pressed && !was_pressed) {
                if (altcp_write(client, PICO_AES_KEY, sizeof(PICO_AES_KEY), TCP_WRITE_FLAG_COPY) == ERR_OK) {
                    altcp_output(client);
                    state = SENT; /* the Pi closes once it has the key */
                    since_ms = now_ms();
                    printf("button pressed: key sent\n");
                } else {
                    fail("could not send the key");
                }
            } else if (now_ms() - since_ms > PRESS_TIMEOUT_MS) {
                fail("no button press in time");
            }
        } else if (client && now_ms() - since_ms > REQUEST_TIMEOUT_MS) {
            if (state == SENT) drop_client(); else fail("no request from the client");
        }
        was_pressed = pressed;
    }
}
