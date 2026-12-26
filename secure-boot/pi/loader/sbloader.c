/* sbloader BUNDLE OUTFILE
 *
 * 1. Check the bundle's RSA-4096 signature (before bothering the Pico).
 * 2. Get the AES key from the Pico W over mutual TLS with pinned certificates.
 * 3. AES-256-GCM decrypt into OUTFILE.
 *
 * Prints "exec" or "kernel <cmdline>" and exits 0 only if all of that worked.
 * SB_DIR (default /etc/sb) holds pico.crt, pi.crt, pi.key and sign.pub.
 * SB_PICO overrides discovery with an IPv4 address.
 * SB_UI (a terminal) gets a live picture of the exchange, SB_LOG (a file) the
 * same lines without colour. Neither ever gets the AES key or a private key.
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdarg.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>

#define HEADER_LEN 28
#define TAG_LEN 16
#define SIG_LEN 512
#define KEY_LEN 32
#define MAX_BUNDLE (600u * 1024 * 1024)

static const char *sb_dir = "/etc/sb";
static FILE *screen, *logfile;

#define CYAN "\033[1;36m"
#define GREEN "\033[1;32m"
#define RED "\033[1;31m"
#define YELLOW "\033[1;33m"
#define PLAIN "\033[0m"
#define DIM "\033[2m"
#define BOLD "\033[1m"
#define BADGE_PASS "\033[1;30;42m PASS \033[0m"
#define BADGE_WAIT "\033[1;30;43m WAIT \033[0m"
#define BADGE_FAIL "\033[1;97;41m FAIL \033[0m"

/* To the screen as written; to the log with the colour codes removed. */
static void ui(const char *fmt, ...) {
    char line[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    if (screen) {
        fputs(line, screen);
        fflush(screen);
    }
    if (logfile) {
        for (const char *c = line; *c; c++) {
            if (*c == '\033') {
                while (c[1] && *c != 'm' && *c != 'J' && *c != 'H') c++;
                continue;
            }
            fputc(*c, logfile);
        }
        fflush(logfile);
    }
}

/* Redrawn in place (countdown, progress bar), so it stays out of the log. */
static void live(const char *fmt, ...) {
    if (!screen) return;
    va_list args;
    va_start(args, fmt);
    fputc('\r', screen);
    vfprintf(screen, fmt, args);
    va_end(args);
    fflush(screen);
}

/* "-- 2  KEY SERVER ------" across the screen. */
static void section(const char *title) {
    ui("\n" CYAN "── %s " PLAIN DIM, title);
    for (int i = (int)strlen(title); i < 68; i++) ui("─");
    ui(PLAIN "\n");
}

static void banner(const char *stage) {
    ui("\033[2J\033[H\033[1;97;44m  SECURE BOOT  │  Raspberry Pi 4  │  %-37s" PLAIN "\n", stage);
}

static const char *hint(const char *why) {
    static const struct { const char *why, *hint; } hints[] = {
        { "no key server", "Is the Pico powered, and on the same Wi-Fi as this Pi?" },
        { "cannot connect", "The Pico answered discovery but refused TCP. Restart the Pico." },
        { "handshake failed", "Pico and card were built from different keys: rebuild both." },
        { "not pinned", "This is not your Pico's certificate. Someone else may be answering." },
        { "did not release", "The Pico dropped the connection. Check it, then reboot the Pi." },
        { "BAD SIGNATURE", "payload.sbb was changed or signed by another key. Rebuild it." },
        { "wrong key", "The Pico's AES key is not the one payload.sbb was built with." },
        { "version 1 bundle", "payload.sbb is damaged or not a bundle. Rebuild it." },
    };
    for (size_t i = 0; i < sizeof hints / sizeof *hints; i++)
        if (strstr(why, hints[i].why)) return hints[i].hint;
    return "See bootlog.txt on the boot drive.";
}

static void die(const char *why) {
    char detail[256] = "";
    unsigned long code = ERR_peek_error();
    if (code) ERR_error_string_n(code, detail, sizeof detail);
    ui("\n\n\033[1;97;41m  BOOT STOPPED                                                            " PLAIN "\n\n");
    ui("  " BADGE_FAIL "  %s\n", why);
    ui("  try      %s\n", hint(why));
    if (code) ui("  detail   %s\n", detail);
    ui("\n  The kernel stays encrypted and nothing is started.\n");
    fprintf(stderr, "sbloader: %s\n", why);
    ERR_print_errors_fp(stderr);
    exit(1);
}

static const char *in_dir(const char *name) {
    static char path[512];
    snprintf(path, sizeof path, "%s/%s", sb_dir, name);
    return path;
}

static unsigned char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) die("cannot open the bundle");
    if (fseek(f, 0, SEEK_END) != 0) die("cannot read the bundle");
    long size = ftell(f);
    if (size < HEADER_LEN + TAG_LEN + SIG_LEN || (unsigned long)size > MAX_BUNDLE)
        die("bundle size is wrong");
    rewind(f);
    unsigned char *data = malloc(size);
    if (!data || fread(data, 1, size, f) != (size_t)size) die("cannot read the bundle");
    fclose(f);
    *len = size;
    return data;
}

static void check_signature(const unsigned char *body, size_t body_len) {
    FILE *f = fopen(in_dir("sign.pub"), "r");
    EVP_PKEY *key = f ? PEM_read_PUBKEY(f, NULL, NULL, NULL) : NULL;
    if (!key) die("cannot load sign.pub");
    fclose(f);
    EVP_MD_CTX *md = EVP_MD_CTX_new();
    EVP_PKEY_CTX *pctx = NULL;
    if (!md || EVP_DigestVerifyInit(md, &pctx, EVP_sha256(), NULL, key) != 1 ||
        EVP_PKEY_CTX_set_rsa_padding(pctx, RSA_PKCS1_PSS_PADDING) != 1 ||
        EVP_PKEY_CTX_set_rsa_pss_saltlen(pctx, RSA_PSS_SALTLEN_DIGEST) != 1)
        die("cannot set up verification");
    if (EVP_DigestVerify(md, body + body_len, SIG_LEN, body, body_len) != 1)
        die("BAD SIGNATURE: bundle rejected");
    EVP_MD_CTX_free(md);
    EVP_PKEY_free(key);
}

static void set_timeout(int fd, int seconds) {
    struct timeval tv = { .tv_sec = seconds };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

static void show_cert(const char *title, const char *verdict, X509 *cert) {
    char name[128] = "?";
    X509_NAME_get_text_by_NID(X509_get_subject_name(cert), NID_commonName, name, sizeof name);
    unsigned char point[133], digest[32];
    size_t point_len = 0;
    unsigned int digest_len = 0;
    EVP_PKEY *key = X509_get0_pubkey(cert);
    X509_digest(cert, EVP_sha256(), digest, &digest_len);
    ui("\n  " BADGE_PASS "  " BOLD "%s" PLAIN "  CN=%s\n", title, name);
    ui("          %s\n", verdict);
    if (key && EVP_PKEY_get_octet_string_param(key, "pub", point, sizeof point, &point_len) == 1) {
        ui("          " DIM "public key  EC P-256" PLAIN);
        for (size_t i = 1; i < point_len; i++)
            ui("%s%02x", (i - 1) % 32 == 0 ? "\n          " : "", point[i]);
        ui("\n");
    }
    ui("          " DIM "SHA-256 fingerprint" PLAIN "\n          ");
    for (unsigned int i = 0; i < digest_len; i++) ui("%02x", digest[i]);
    ui("\n");
}

/* First line of a small file, or the MAC the kernel learnt for an address. */
static void own_mac(char out[18]) {
    FILE *f = fopen("/sys/class/net/wlan0/address", "r");
    if (!f || fscanf(f, "%17s", out) != 1) strcpy(out, "unknown");
    if (f) fclose(f);
}

static void peer_mac(const char *ip, char out[18]) {
    char line[256], address[64], mac[18];
    strcpy(out, "unknown");
    FILE *f = fopen("/proc/net/arp", "r");
    if (!f) return;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%63s %*s %*s %17s", address, mac) == 2 && !strcmp(address, ip))
            strcpy(out, mac);
    fclose(f);
}

/* Broadcast until the Pico answers. The answer is only an address: TLS below
 * decides whether to trust whoever is there. */
static struct in_addr find_pico(void) {
    struct in_addr result;
    const char *fixed = getenv("SB_PICO");
    if (fixed) {
        if (inet_pton(AF_INET, fixed, &result) != 1) die("SB_PICO is not an IPv4 address");
        return result;
    }
    int fd = socket(AF_INET, SOCK_DGRAM, 0), yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes);
    set_timeout(fd, 1);
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(8444),
                              .sin_addr.s_addr = htonl(INADDR_BROADCAST) };
    for (int i = 0; i < 60; i++) {
        sendto(fd, "KEYPICO?", 8, 0, (struct sockaddr *)&to, sizeof to);
        char reply[16];
        struct sockaddr_in from;
        socklen_t from_len = sizeof from;
        ssize_t n = recvfrom(fd, reply, sizeof reply, 0, (struct sockaddr *)&from, &from_len);
        if (n == 8 && memcmp(reply, "KEYPICO!", 8) == 0) {
            close(fd);
            return from.sin_addr;
        }
        if (n >= 0) sleep(1);
    }
    die("no key server answered");
    return result;
}

static void fetch_key(unsigned char key[KEY_LEN]) {
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx || !SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) ||
        SSL_CTX_use_certificate_file(ctx, in_dir("pi.crt"), SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_use_PrivateKey_file(ctx, in_dir("pi.key"), SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_load_verify_locations(ctx, in_dir("pico.crt"), NULL) != 1)
        die("cannot load the TLS identity");
    /* The Pi has no clock this early, so certificate dates mean nothing. */
    X509_VERIFY_PARAM_set_flags(SSL_CTX_get0_param(ctx), X509_V_FLAG_NO_CHECK_TIME);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);

    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(8443),
                                .sin_addr = find_pico() };
    section("2  KEY SERVER");
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    set_timeout(fd, 90);
    /* The button has no time limit, so notice a Pico that has gone away. */
    int on = 1, idle = 10, every = 5, tries = 6;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof every);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &tries, sizeof tries);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) die("cannot connect to the key server");
    struct sockaddr_in me;
    socklen_t me_len = sizeof me;
    getsockname(fd, (struct sockaddr *)&me, &me_len);
    char pi_ip[INET_ADDRSTRLEN], pico_ip[INET_ADDRSTRLEN], pi_mac[18], pico_mac[18];
    inet_ntop(AF_INET, &me.sin_addr, pi_ip, sizeof pi_ip);
    inet_ntop(AF_INET, &addr.sin_addr, pico_ip, sizeof pico_ip);
    own_mac(pi_mac);
    peer_mac(pico_ip, pico_mac);
    ui("  " BOLD "This Pi" PLAIN "   %-21s MAC %s\n", pi_ip, pi_mac);
    ui("  " BOLD "Pico W " PLAIN "   %-21s MAC %s\n", pico_ip, pico_mac);
    ui("            port %u, found by %s\n", ntohs(addr.sin_port),
       getenv("SB_PICO") ? "fixed address" : "UDP broadcast on 8444");
    SSL *ssl = SSL_new(ctx);
    SSL_set_fd(ssl, fd);
    if (SSL_connect(ssl) != 1) die("TLS handshake failed");

    /* Pin: it must be exactly the Pico's certificate. */
    FILE *f = fopen(in_dir("pico.crt"), "r");
    X509 *pinned = f ? PEM_read_X509(f, NULL, NULL, NULL) : NULL;
    X509 *peer = SSL_get1_peer_certificate(ssl);
    if (!pinned || !peer || X509_cmp(pinned, peer) != 0) die("key server certificate is not pinned");
    fclose(f);

    const char *group = OBJ_nid2sn(SSL_get_negotiated_group(ssl));
    ui("\n  " DIM "mutual TLS: %s · %s · %s" PLAIN "\n", SSL_get_version(ssl),
       SSL_get_cipher_name(ssl), group ? group : "?");
    show_cert("Pico certificate", "received; matches the one pinned in this image", peer);
    show_cert("Pi certificate  ", "sent; accepted by the Pico", SSL_get_certificate(ssl));
    if (SSL_write(ssl, "GET KEY\n", 8) != 8) die("request failed");
    fprintf(stderr, "sbloader: press BOOTSEL on the Pico\n");
    section("3  KEY RELEASE");
    for (int waited = 0; !SSL_pending(ssl); waited++) {
        struct pollfd wait = { .fd = fd, .events = POLLIN };
        live("  " BADGE_WAIT "  press BOOTSEL on the Pico  %c  %d s ", "|/-\\"[waited % 4], waited);
        if (poll(&wait, 1, 1000) != 0) break;
    }
    for (int got = 0; got < KEY_LEN;) {
        int n = SSL_read(ssl, key + got, KEY_LEN - got);
        if (n <= 0) die("the key server did not release the key");
        got += n;
    }
    live("%-70s\r", "");
    ui("  " BADGE_PASS "  Key released by the Pico  " DIM "(32 bytes, memory only, never shown)" PLAIN "\n");
    SSL_shutdown(ssl);
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(fd);
}

/* AES takes a fraction of a second; pace_ms stretches the bar so it can be seen. */
static void progress(size_t done, size_t total, const struct timespec *start, long pace_ms) {
    static int shown = -1;
    int percent = total ? (int)(done * 100 / total) : 100;
    if (!screen || percent == shown) return;
    shown = percent;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    long early = pace_ms * percent / 100 - (now.tv_sec - start->tv_sec) * 1000 -
                 (now.tv_nsec - start->tv_nsec) / 1000000;
    if (early > 0) {
        struct timespec nap = { early / 1000, early % 1000 * 1000000 };
        nanosleep(&nap, NULL);
    }
    char bar[50 * 3 + 32];
    size_t at = 0;
    for (int i = 0; i < 50; i++) {
        if (i == percent / 2) at += sprintf(bar + at, PLAIN DIM);
        at += sprintf(bar + at, "%s", i < percent / 2 ? "█" : "░");
    }
    live("  " GREEN "%s" PLAIN " %3d%%  %5.2f / %.2f MiB", bar, percent,
         done / 1048576.0, total / 1048576.0);
}

int main(int argc, char **argv) {
    if (argc != 3) die("usage: sbloader BUNDLE OUTFILE");
    if (getenv("SB_DIR")) sb_dir = getenv("SB_DIR");
    signal(SIGPIPE, SIG_IGN);
    if (getenv("SB_UI")) screen = fopen(getenv("SB_UI"), "w");
    if (getenv("SB_LOG")) logfile = fopen(getenv("SB_LOG"), "a");
    long pace_ms = getenv("SB_PACE_MS") ? atol(getenv("SB_PACE_MS")) : 0;
    banner("verifying");
    section("1  VERIFY");
    ui("  " BADGE_PASS "  Loader image    RSA-4096 signature, checked by U-Boot\n");

    size_t len;
    unsigned char *data = read_file(argv[1], &len);
    size_t body_len = len - SIG_LEN;
    check_signature(data, body_len);
    ui("  " BADGE_PASS "  Kernel bundle   RSA-4096 PSS signature, %.2f MiB\n", len / 1048576.0);

    uint64_t ct_len = 0;
    for (int i = 7; i >= 0; i--) ct_len = ct_len << 8 | data[20 + i];
    size_t line_len = data[6] | (size_t)data[7] << 8;
    size_t start = HEADER_LEN + line_len;
    if (memcmp(data, "SBB1", 4) || data[4] != 1 || (data[5] != 1 && data[5] != 2) ||
        line_len > 2048 || ct_len > MAX_BUNDLE || start + ct_len + TAG_LEN != body_len)
        die("not a version 1 bundle");

    unsigned char key[KEY_LEN];
    fetch_key(key);

    if (screen && pace_ms) sleep(4);
    banner("decrypting");
    section("4  DECRYPT  AES-256-GCM");
    unsigned char *plain = malloc(ct_len ? ct_len : 1);
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int n = 0, tail = 0;
    if (!plain || !c || EVP_DecryptInit_ex(c, EVP_aes_256_gcm(), NULL, key, data + 8) != 1 ||
        EVP_DecryptUpdate(c, NULL, &n, data, (int)start) != 1)
        die("decryption failed: wrong key");
    struct timespec began;
    clock_gettime(CLOCK_MONOTONIC, &began);
    n = 0;
    for (size_t done = 0; done < ct_len;) {
        int step = ct_len - done > 65536 ? 65536 : (int)(ct_len - done), got = 0;
        if (EVP_DecryptUpdate(c, plain + done, &got, data + start + done, step) != 1)
            die("decryption failed: wrong key");
        done += step;
        n += got;
        progress(done, ct_len, &began, pace_ms);
    }
    if (screen) fputc('\n', screen);
    if (EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, TAG_LEN, data + start + ct_len) != 1 ||
        EVP_DecryptFinal_ex(c, plain + n, &tail) != 1)
        die("decryption failed: wrong key");
    EVP_CIPHER_CTX_free(c);
    OPENSSL_cleanse(key, sizeof key);
    ui("  " BADGE_PASS "  %llu bytes decrypted, authentication tag verified\n",
       (unsigned long long)ct_len);

    int out = open(argv[2], O_WRONLY | O_CREAT | O_TRUNC, 0700);
    if (out < 0) die("cannot create the output file");
    for (size_t done = 0; done < ct_len;) {
        ssize_t w = write(out, plain + done, ct_len - done);
        if (w <= 0) die("cannot write the output file");
        done += w;
    }
    close(out);

    if (data[5] == 1) puts("exec");
    else printf("kernel %.*s\n", (int)line_len, (const char *)data + HEADER_LEN);
    return 0;
}
