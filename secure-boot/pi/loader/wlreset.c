/* wlreset [get|off|on]: the Wi-Fi chip's power line (WL_ON). No argument: off, then on.
 *
 * The Pi 4's device tree gives Linux no control of this line: the firmware
 * raises it once at power-on. So after the loader has used the chip, the kernel
 * started by kexec would find it in a state it cannot initialise. */
#include <fcntl.h>
#include <linux/gpio.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int set(int line, int on) {
    struct gpio_v2_line_values v = { .bits = (__u64)on, .mask = 1 };
    return ioctl(line, GPIO_V2_LINE_SET_VALUES_IOCTL, &v);
}

static int fail(const char *what) {
    perror(what);
    return 1;
}

static int act(int chip, unsigned offset, int is_output, const char *what) {
    int get = !strcmp(what, "get");
    /* No flags: leave the line exactly as it is, only read it. */
    struct gpio_v2_line_request req = { .offsets = { offset }, .num_lines = 1,
        .consumer = "wlreset", .config.flags = get ? 0 : GPIO_V2_LINE_FLAG_OUTPUT };
    if (!strcmp(what, "on")) { /* already high when it becomes an output */
        req.config.num_attrs = 1;
        req.config.attrs[0].mask = 1;
        req.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
        req.config.attrs[0].attr.values = 1;
    }
    if (ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &req) != 0) return fail("wlreset: request WL_ON");
    if (!strcmp(what, "cycle")) {
        if (set(req.fd, 0) != 0) return fail("wlreset: off");
        sleep(1);
        if (set(req.fd, 1) != 0) return fail("wlreset: on");
        sleep(1);
    }
    struct gpio_v2_line_values v = { .mask = 1 };
    if (ioctl(req.fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &v) != 0) return fail("wlreset: read WL_ON");
    printf("%s %s\n", !get || is_output ? "output" : "input", v.bits & 1 ? "ON" : "OFF");
    return 0;
}

int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "cycle";
    for (int n = 0; n < 8; n++) {
        char path[32];
        snprintf(path, sizeof path, "/dev/gpiochip%d", n);
        int chip = open(path, O_RDONLY);
        if (chip < 0) continue;
        struct gpiochip_info info;
        if (ioctl(chip, GPIO_GET_CHIPINFO_IOCTL, &info) == 0) {
            for (unsigned i = 0; i < info.lines; i++) {
                struct gpio_v2_line_info line = { .offset = i };
                if (ioctl(chip, GPIO_V2_GET_LINEINFO_IOCTL, &line) == 0 && !strcmp(line.name, "WL_ON"))
                    return act(chip, i, !!(line.flags & GPIO_V2_LINE_FLAG_OUTPUT), what);
            }
        }
        close(chip);
    }
    fputs("wlreset: no line named WL_ON\n", stderr);
    return 1;
}
