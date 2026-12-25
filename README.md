<div align="center">

# rpi4-ble

**Text a headless Raspberry Pi 4 from your phone.**<br>
A small Rust command service that runs only the actions you list.

![Rust](https://img.shields.io/badge/Rust-2021-DEA584?style=for-the-badge&logo=rust&logoColor=white)
![Raspberry Pi 4](https://img.shields.io/badge/Raspberry%20Pi-4-C51A4A?style=for-the-badge&logo=raspberrypi&logoColor=white)
![Bluetooth LE](https://img.shields.io/badge/Bluetooth-LE-0082FC?style=for-the-badge&logo=bluetooth&logoColor=white)
![Linux](https://img.shields.io/badge/systemd-service-30A14E?style=for-the-badge&logo=linux&logoColor=white)

<a href="media/rpi-sizzle-reel.mp4">
  <img src="media/reel-preview.gif" alt="Silent preview of the reel; click for the full video" width="100%">
</a>

**[▶ Watch the full reel](media/rpi-sizzle-reel.mp4)** (58 seconds)<br>
<sub>The secure boot and key server scenes are a concept and are not part of this code.</sub>

[How it works](#-how-it-works) · [Commands](#-commands) · [Build](#-build-and-test) · [Install](#-install-as-a-service) · [Security](#-security)

</div>

---

## 🔌 How it works

```mermaid
flowchart LR
    A["📱 Phone"] -- Bluetooth LE --> B["Receiver<br/>(not in this repo)"]
    B -- "/run/mcu-cmd/sock" --> C["🦀 mcu-cmd"]
    C --> D["GPIO and LED"]
    C --> E["Wi-Fi"]
    C --> F["Status and power"]
    C --> G["speedtest"]
    classDef phone fill:#0082FC,stroke:#0057A8,color:#ffffff
    classDef ext fill:#6E7781,stroke:#424A53,color:#ffffff,stroke-dasharray:4 3
    classDef core fill:#C51A4A,stroke:#8A1033,color:#ffffff
    classDef out fill:#2DA44E,stroke:#1A7F37,color:#ffffff
    class A phone
    class B ext
    class C core
    class D,E,F,G out
```

`mcu-cmd` reads one message per line from a local socket and sends back a one-line reply.

> [!NOTE]
> The Bluetooth receiver that feeds the socket is a separate program and is not part of this repo.

## 💬 Commands

Messages and actions are set in [`commands.conf`](commands.conf). Send `help` to list them.

| Message | What it does |
| --- | --- |
| `ping` | Replies `pong` |
| `status` | System status, including temperature in °F and uptime |
| `ip` · `wifi` | Network address and Wi-Fi connection |
| `wifi join NAME` then `wifi pass PASSWORD` | Changes network, and falls back to the old one on failure |
| `speedtest` then `speedresult` | Measures ping, download and upload against speed.cloudflare.com |
| `led on` · `led off` · `led status` | Controls GPIO 17 |
| `blink` | Blinks the onboard green LED |
| `cointoss` | `heads` or `tails` |
| `reboot` · `shutdown` | Restarts or powers off the Pi |

## 📁 Project layout

| Path | What it is |
| --- | --- |
| `src/main.rs` | The `mcu-cmd` service and its actions |
| `src/wifi.rs` | The two-message Wi-Fi change |
| `src/speed.rs` · `src/bin/speedtest.rs` | The `speedtest` program |
| `commands.conf` | Which messages are accepted |
| `media/` | The reel and its preview |

## 🛠 Build and test

```bash
cargo test
cargo build --release
```

The tests never reboot, power off or change the network.

## 🚀 Install as a service

**1. Copy the programs and the command list**

```bash
sudo install -m 755 target/release/mcu-cmd target/release/speedtest /usr/local/bin/
mkdir -p ~/.config/mcu-cmd && cp commands.conf ~/.config/mcu-cmd/
```

**2. Create `/etc/systemd/system/mcu-cmd.service`**, replacing `YOURUSER`

```ini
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
```

**3. Start it now and at every boot**

```bash
sudo systemctl daemon-reload
sudo systemctl enable --now mcu-cmd
```

<details>
<summary><b>Extra setup for reboot, shutdown and Wi-Fi changes</b></summary>

<br>

These commands need passwordless `sudo` for the service user. Changing Wi-Fi also needs this root-owned
script at `/usr/local/sbin/mcu-wifi-connect` (mode 755). It takes the password on stdin so that `sudo`
does not write it to the system log.

```sh
#!/bin/sh
set -eu
IFS= read -r password
exec nmcli --wait 30 device wifi connect "$1" password "$password" ifname wlan0 name "$2"
```

</details>

## 🔒 Security

> [!WARNING]
> There is no authentication. Anything that can reach the socket, including anyone who can send through
> your receiver, can run every listed command. Remove the ones you don't want from `commands.conf`.
