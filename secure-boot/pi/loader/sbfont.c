/* sbfont DIR TTY...: size the console text to the screen.
 *
 * The kernel's own font is 8x16 pixels whatever the screen, so on a TV the text
 * is tiny. This reads the screen's width and loads a Terminus font, enlarged if
 * needed, that gives about 110 to 120 characters a line. DIR holds 24x12.psf
 * and 32x16.psf. */
#include <endian.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define GLYPHS 256 /* with 512 the console loses its bright colours */
#define MAX_PAIRS 512

static uint8_t psf[1 << 18], out[GLYPHS * 8 * 128];
static struct unipair pairs[MAX_PAIRS];

/* Beyond ASCII and Latin-1: lines, blocks, arrows and marks. First those the boot screens use. */
static const uint16_t extra[] = {
    0x2500, 0x2502, 0x2588, 0x2591, 0x25b6, 0x25bc, 0x2026, 0x2192, 0x250c, 0x2510, 0x2514, 0x2518,
    0x251c, 0x2524, 0x252c, 0x2534, 0x253c, 0x2550, 0x2551, 0x2554, 0x2557, 0x255a, 0x255d, 0x2592,
    0x2593, 0x2580, 0x2584, 0x258c, 0x2590, 0x25a0, 0x2190, 0x2191, 0x2193, 0x2022, 0x2013, 0x2014,
    0x2018, 0x2019, 0x201c, 0x201d, 0x20ac, 0x2713, 0x25cf, 0x256d, 0x256e, 0x256f, 0x2570, 0xfffd };

/* PSF2: glyph number for a character, or -1. */
static int find(size_t len, uint32_t c) {
    const uint32_t *h = (const uint32_t *)psf;
    size_t at = le32toh(h[2]) + (size_t)le32toh(h[4]) * le32toh(h[5]);
    int glyph = 0, sequence = 0;
    while (at < len) {
        uint8_t b = psf[at];
        if (b == 0xff) { glyph++; sequence = 0; at++; continue; }
        if (b == 0xfe) { sequence = 1; at++; continue; }
        int n = b < 0x80 ? 1 : b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4;
        uint32_t u = n == 1 ? b : b & (0xff >> (n + 1));
        for (int i = 1; i < n && at + i < len; i++) u = u << 6 | (psf[at + i] & 0x3f);
        if (!sequence && u == c) return glyph;
        at += n;
    }
    return -1;
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    struct fb_var_screeninfo screen;
    int fb = open("/dev/fb0", O_RDONLY);
    if (fb < 0 || ioctl(fb, FBIOGET_VSCREENINFO, &screen) != 0) { perror("sbfont: /dev/fb0"); return 1; }
    close(fb);
    unsigned w = screen.xres >= 1760 ? 16 : 12, scale = 1;
    if (screen.xres < 1200) { printf("%ux%u, kernel font kept\n", screen.xres, screen.yres); return 0; }
    if (screen.xres >= 2400) { scale = 2; w = screen.xres >= 3520 ? 16 : 12; }

    char path[256];
    snprintf(path, sizeof path, "%s/%ux%u.psf", argv[1], w * 2, w);
    int f = open(path, O_RDONLY);
    ssize_t len = f < 0 ? -1 : read(f, psf, sizeof psf);
    const uint32_t *h = (const uint32_t *)psf;
    if (len < 32 || le32toh(h[0]) != 0x864ab572 || le32toh(h[7]) != w || le32toh(h[6]) != w * 2 ||
        le32toh(h[2]) + (size_t)le32toh(h[4]) * le32toh(h[5]) > (size_t)len) {
        fprintf(stderr, "sbfont: cannot use %s\n", path);
        return 1;
    }

    unsigned W = w * scale, H = w * 2 * scale, row = (w + 7) / 8, Row = (W + 7) / 8;
    int npairs = 0, slot = 0x7f;
    for (unsigned n = 0; n < 0x5f + 0x60 + sizeof extra / sizeof *extra; n++) {
        uint32_t c = n < 0x5f ? 0x20 + n : n < 0xbf ? 0xa0 + n - 0x5f : extra[n - 0xbf];
        int g = find((size_t)len, c), to;
        if (g < 0 && c == 0x25b6) g = find((size_t)len, 0x25ba); /* the same arrow, narrower */
        if (g < 0) continue;
        if (c < 0x7f) to = (int)c;            /* ASCII keeps its own numbers */
        else {
            if (slot == GLYPHS) slot = 0;     /* 0x7f to 0xff, then 0x00 to 0x1f */
            if (slot == 0x20) break;
            to = slot++;
        }
        const uint8_t *from = psf + le32toh(h[2]) + (size_t)g * le32toh(h[5]);
        for (unsigned y = 0; y < H; y++)
            for (unsigned x = 0; x < W; x++)
                if (from[y / scale * row + x / scale / 8] & 0x80 >> (x / scale % 8))
                    out[to * H * Row + y * Row + x / 8] |= 0x80 >> (x % 8);
        pairs[npairs++] = (struct unipair){ (unsigned short)c, (unsigned short)to };
    }

    int bad = 0;
    for (int i = 2; i < argc; i++) {
        int tty = open(argv[i], O_RDWR | O_NOCTTY);
        struct console_font_op op = { .op = KD_FONT_OP_SET_TALL, .width = W, .height = H,
                                      .charcount = GLYPHS, .data = out };
        struct unimapinit init = { 0 };
        struct unimapdesc map = { (unsigned short)npairs, pairs };
        if (tty < 0 || ioctl(tty, KDFONTOP, &op) != 0 || ioctl(tty, PIO_UNIMAPCLR, &init) != 0 ||
            ioctl(tty, PIO_UNIMAP, &map) != 0) { perror(argv[i]); bad = 1; }
        if (tty >= 0) close(tty);
    }
    printf("%ux%u, text %ux%u, %u columns x %u rows\n", screen.xres,
           screen.yres, W, H, screen.xres / W, screen.yres / H);
    return bad;
}
