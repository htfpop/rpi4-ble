# Stage 0: Raspberry Pi's kernel, rebuilt with kexec (their package leaves it off).
FROM debian:trixie AS kernel
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates git make gcc libc6-dev gcc-aarch64-linux-gnu bison flex bc libssl-dev libelf-dev kmod ccache xz-utils
RUN git init -q /tmp/linux && cd /tmp/linux \
 && git fetch -q --depth 1 https://github.com/raspberrypi/linux ba32401d1a428be5a16e4900d03ec8334f8e5a42 \
 && git checkout -q FETCH_HEAD
COPY trim.sh /tmp/
# ccache lives in a Docker cache volume, so a later recompile only redoes what changed.
# (It survives rebuilds; "docker builder prune" clears it.)
RUN --mount=type=cache,target=/ccache cd /tmp/linux \
 && export ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- CCACHE_DIR=/ccache KBUILD_BUILD_TIMESTAMP=2026-01-01 \
 && make bcm2711_defconfig && sh /tmp/trim.sh && make olddefconfig \
 && for o in KEXEC=y BRCMFMAC=m CFG80211=m VFAT_FS=. LEDS_TRIGGER_TIMER=. LEDS_GPIO=y MMC_SDHCI_IPROC=.; do grep -qx "CONFIG_$o" .config || { echo "missing $o"; exit 1; }; done \
 && make -j"$(nproc)" CC="ccache aarch64-linux-gnu-gcc" Image.gz modules dtbs \
 && ccache -s
# Separate from the compile, so a mistake here does not throw the compiled kernel away.
RUN cd /tmp/linux && export ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- \
 && make modules_install INSTALL_MOD_PATH=/opt/kernel/root INSTALL_MOD_STRIP=1 \
 && cp arch/arm64/boot/Image.gz arch/arm64/boot/dts/broadcom/bcm2711-rpi-4-b.dtb /opt/kernel/ \
 && mkdir /opt/kernel/overlays && cp arch/arm64/boot/dts/overlays/*.dtb* arch/arm64/boot/dts/overlays/README /opt/kernel/overlays/ \
 && make -s kernelrelease > /opt/kernel/version

# Stage 1 (arm64): firmware and the initramfs tree from Raspberry Pi's packages.
FROM --platform=linux/arm64 debian:trixie AS rpi
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates curl \
 && curl -fsSLo /tmp/keyring.deb https://archive.raspberrypi.com/debian/pool/main/r/raspberrypi-archive-keyring/raspberrypi-archive-keyring_2025.1+rpt1_all.deb \
 && dpkg -i /tmp/keyring.deb \
 && echo "deb [signed-by=$(dpkg -L raspberrypi-archive-keyring | grep -m1 -E 'raspberrypi-archive-keyring\.(pgp|gpg)$')] https://archive.raspberrypi.com/debian trixie main" > /etc/apt/sources.list.d/raspi.list \
 && apt-get update && apt-get install -y --no-install-recommends \
    kexec-tools firmware-brcm80211 wpasupplicant xz-utils busybox-static \
    kmod wireless-regdb gcc libc6-dev libssl-dev \
 # raspi-firmware's install script wants a real boot partition, so only unpack it.
 && cd /tmp && apt-get download raspi-firmware console-setup-linux && dpkg-deb -x raspi-firmware_*.deb / \
 && dpkg-deb -x console-setup-linux_*.deb /tmp/fonts
COPY --from=kernel /opt/kernel /opt/kernel
RUN mkdir -p /usr/lib/modules && cp -r /opt/kernel/root/lib/modules/. /usr/lib/modules/
COPY loader /tmp/loader
COPY mkroot.sh /tmp/
RUN gcc -O2 -Wall -Wextra -o /tmp/sbloader /tmp/loader/sbloader.c -lssl -lcrypto \
 && gcc -O2 -Wall -Wextra -static -o /tmp/wlreset /tmp/loader/wlreset.c \
 && gcc -O2 -Wall -Wextra -static -o /tmp/sbfont /tmp/loader/sbfont.c && bash /tmp/mkroot.sh

# Stage 2: U-Boot, cross-compiled, then everything needed to sign.
FROM debian:trixie
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates git make gcc libc6-dev gcc-aarch64-linux-gnu bison flex bc libssl-dev \
    python3 python3-dev python3-setuptools swig libgnutls28-dev uuid-dev device-tree-compiler cpio
RUN git clone --depth 1 --branch v2026.10 https://github.com/u-boot/u-boot /tmp/u-boot
COPY uboot.config /tmp/
RUN cd /tmp/u-boot && export CROSS_COMPILE=aarch64-linux-gnu- \
 && make rpi_4_defconfig && scripts/kconfig/merge_config.sh -m .config /tmp/uboot.config \
 && make olddefconfig && make -j"$(nproc)" \
 && for o in CONFIG_FIT_SIGNATURE=y CONFIG_OF_BOARD=y CONFIG_ENV_IS_NOWHERE=y CONFIG_BOOTDELAY=-2; do grep -qx "$o" .config || { echo "missing $o"; exit 1; }; done \
 && ! grep -qx -e CONFIG_ENV_IS_IN_FAT=y -e CONFIG_LEGACY_IMAGE_FORMAT=y .config \
 && mkdir -p /opt/uboot && cp u-boot.bin tools/mkimage tools/fit_check_sign /opt/uboot/
COPY --from=rpi /opt/initroot /opt/initroot
COPY --from=rpi /opt/boot /opt/boot
COPY loader.its assemble.sh /opt/pi/
CMD ["bash", "/opt/pi/assemble.sh"]
