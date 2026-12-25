# rp4-ble

[![Silent preview of the reel; click for the full video](media/reel-preview.gif)](media/rpi-sizzle-reel.mp4)

A small Rust command service for a headless Raspberry Pi 4, driven by short text messages from a phone.

**[Watch the reel](media/rpi-sizzle-reel.mp4)** (58 seconds). Its secure boot and key server scenes are a concept and are not part of this code.

## What's here

| Path | What it is |
| --- | --- |
| `src/main.rs` | `mcu-cmd`: reads one message per line from `/run/mcu-cmd/sock` and replies |
| `src/wifi.rs` | Changing Wi-Fi in two messages, falling back to the old network on failure |
| `src/speed.rs`, `src/bin/speedtest.rs` | `speedtest`: ping, download and upload against speed.cloudflare.com |
| `commands.conf` | The messages it accepts and what each one does |

Only the actions listed in `commands.conf` can run. Send `help` for the list.

The Bluetooth receiver that feeds the socket is a separate program and is not part of this repo.

## Build and test

    cargo test
    cargo build --release

The tests never reboot, power off or change the network.

## Install as a service

    sudo install -m 755 target/release/mcu-cmd target/release/speedtest /usr/local/bin/
    mkdir -p ~/.config/mcu-cmd && cp commands.conf ~/.config/mcu-cmd/

Create `/etc/systemd/system/mcu-cmd.service`, replacing `YOURUSER`:

    [Unit]
    Description=Run configured commands sent from the phone

    [Service]
    User=YOURUSER
    SupplementaryGroups=gpio
    RuntimeDirectory=mcu-cmd
    ExecStartPre=+/bin/sh -c 'cd /sys/class/leds/ACT && chgrp gpio brightness trigger && chmod g+w brightness trigger'
    ExecStart=/usr/local/bin/mcu-cmd
    Restart=always
    RestartSec=3

    [Install]
    WantedBy=multi-user.target

Then:

    sudo systemctl daemon-reload
    sudo systemctl enable --now mcu-cmd

`reboot`, `shutdown` and the Wi-Fi commands need passwordless `sudo` for that user. Changing Wi-Fi also
needs this root-owned script at `/usr/local/sbin/mcu-wifi-connect` (mode 755). It takes the password on
stdin so that `sudo` does not write it to the system log.

    #!/bin/sh
    set -eu
    IFS= read -r password
    exec nmcli --wait 30 device wifi connect "$1" password "$password" ifname wlan0 name "$2"

## Security

There is no authentication. Anything that can reach the socket, including anyone who can send through
your receiver, can run every listed command. Remove the ones you don't want from `commands.conf`.
