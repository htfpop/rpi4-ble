/* wlreset: switch the Wi-Fi chip off and on again (the WL_ON line).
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

int main(void) {
    for (int n = 0; n < 8; n++) {
        char path[32];
        snprintf(path, sizeof path, "/dev/gpiochip%d", n);
        int chip = open(path, O_RDONLY);
        if (chip < 0) continue;
        struct gpiochip_info info;
        if (ioctl(chip, GPIO_GET_CHIPINFO_IOCTL, &info) != 0) { close(chip); continue; }
        for (unsigned i = 0; i < info.lines; i++) {
            struct gpio_v2_line_info line = { .offset = i };
            if (ioctl(chip, GPIO_V2_GET_LINEINFO_IOCTL, &line) != 0 || strcmp(line.name, "WL_ON"))
                continue;
            struct gpio_v2_line_request req = { .offsets = { i }, .num_lines = 1,
                .consumer = "wlreset", .config.flags = GPIO_V2_LINE_FLAG_OUTPUT };
            if (ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &req) != 0) { perror("wlreset: WL_ON"); return 1; }
            /* Off long enough to forget everything, then on, as at power-on. */
            if (set(req.fd, 0) != 0) { perror("wlreset: off"); return 1; }
            sleep(1);
            if (set(req.fd, 1) != 0) { perror("wlreset: on"); return 1; }
            sleep(1);
            printf("WL_ON cycled (%s line %u)\n", path, i);
            return 0;
        }
        close(chip);
    }
    fputs("wlreset: no line named WL_ON\n", stderr);
    return 1;
}
