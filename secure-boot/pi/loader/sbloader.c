/* sbloader BUNDLE OUTFILE
 *
 * 1. Check the bundle's RSA-4096 signature (before bothering the Pico).
 * 2. Get the AES key from the Pico W over mutual TLS with pinned certificates.
 * 3. AES-256-GCM decrypt into OUTFILE.
 *
 * Prints "exec" or "kernel <cmdline>" and exits 0 only if all of that worked.
 * SB_DIR (default /etc/sb) holds pico.crt, pi.crt, pi.key and sign.pub.
 * SB_PICO overrides discovery with an IPv4 address.
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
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

static void die(const char *why) {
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
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    set_timeout(fd, 90); /* covers the 60 s wait for the BOOTSEL press */
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) die("cannot connect to the key server");
    SSL *ssl = SSL_new(ctx);
    SSL_set_fd(ssl, fd);
    if (SSL_connect(ssl) != 1) die("TLS handshake failed");

    /* Pin: it must be exactly the Pico's certificate. */
    FILE *f = fopen(in_dir("pico.crt"), "r");
    X509 *pinned = f ? PEM_read_X509(f, NULL, NULL, NULL) : NULL;
    X509 *peer = SSL_get1_peer_certificate(ssl);
    if (!pinned || !peer || X509_cmp(pinned, peer) != 0) die("key server certificate is not pinned");
    fclose(f);

    if (SSL_write(ssl, "GET KEY\n", 8) != 8) die("request failed");
    fprintf(stderr, "sbloader: press BOOTSEL on the Pico\n");
    for (int got = 0; got < KEY_LEN;) {
        int n = SSL_read(ssl, key + got, KEY_LEN - got);
        if (n <= 0) die("the key server did not release the key");
        got += n;
    }
    SSL_shutdown(ssl);
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(fd);
}

int main(int argc, char **argv) {
    if (argc != 3) die("usage: sbloader BUNDLE OUTFILE");
    if (getenv("SB_DIR")) sb_dir = getenv("SB_DIR");
    signal(SIGPIPE, SIG_IGN);

    size_t len;
    unsigned char *data = read_file(argv[1], &len);
    size_t body_len = len - SIG_LEN;
    check_signature(data, body_len);

    uint64_t ct_len = 0;
    for (int i = 7; i >= 0; i--) ct_len = ct_len << 8 | data[20 + i];
    size_t line_len = data[6] | (size_t)data[7] << 8;
    size_t start = HEADER_LEN + line_len;
    if (memcmp(data, "SBB1", 4) || data[4] != 1 || (data[5] != 1 && data[5] != 2) ||
        line_len > 2048 || ct_len > MAX_BUNDLE || start + ct_len + TAG_LEN != body_len)
        die("not a version 1 bundle");

    unsigned char key[KEY_LEN];
    fetch_key(key);

    unsigned char *plain = malloc(ct_len ? ct_len : 1);
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int n = 0, tail = 0;
    if (!plain || !c || EVP_DecryptInit_ex(c, EVP_aes_256_gcm(), NULL, key, data + 8) != 1 ||
        EVP_DecryptUpdate(c, NULL, &n, data, (int)start) != 1 ||
        EVP_DecryptUpdate(c, plain, &n, data + start, (int)ct_len) != 1 ||
        EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, TAG_LEN, data + start + ct_len) != 1 ||
        EVP_DecryptFinal_ex(c, plain + n, &tail) != 1)
        die("decryption failed: wrong key");
    EVP_CIPHER_CTX_free(c);
    OPENSSL_cleanse(key, sizeof key);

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
