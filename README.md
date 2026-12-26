<div align="center">

# rpi4-ble

**Text a headless Raspberry Pi 4 from your phone.**<br>
A Bluetooth receiver and a Rust command service that runs only the actions you list.

![Rust](https://img.shields.io/badge/Rust-2021-DEA584?style=for-the-badge&logo=rust&logoColor=white)
![Raspberry Pi 4](https://img.shields.io/badge/Raspberry%20Pi-4-C51A4A?style=for-the-badge&logo=raspberrypi&logoColor=white)
![Bluetooth LE](https://img.shields.io/badge/Bluetooth-LE-0082FC?style=for-the-badge&logo=bluetooth&logoColor=white)
![Linux](https://img.shields.io/badge/systemd-service-30A14E?style=for-the-badge&logo=linux&logoColor=white)

<a href="media/rpi-sizzle-reel.mp4">
  <img src="media/reel-preview.gif" alt="Silent preview of the reel; click for the full video" width="100%">
</a>

**[Watch the full reel](media/rpi-sizzle-reel.mp4)** (90 seconds)<br>
<sub>Simulated visuals with example values. The secure boot it shows is in <a href="secure-boot/">secure-boot/</a>.</sub>

[How it works](#how-it-works) · [Commands](#commands) · [Build](#build-and-test) · [Install](#install-as-a-service) · [Connect](#connect-from-your-phone) · [Secure boot](#secure-boot) · [Security](#security)

</div>

---

## How it works

```mermaid
flowchart LR
    A["Phone"] -- Bluetooth LE --> B["ble-messages<br/>(Python)"]
    B -- "/run/mcu-cmd/sock" --> C["mcu-cmd"]
    C --> D["GPIO and LED"]
    C --> E["Wi-Fi"]
    C --> F["Status and power"]
    C --> G["speedtest"]
    classDef phone fill:#0082FC,stroke:#0057A8,color:#ffffff
    classDef ext fill:#3776AB,stroke:#27537A,color:#ffffff
    classDef core fill:#C51A4A,stroke:#8A1033,color:#ffffff
    classDef out fill:#2DA44E,stroke:#1A7F37,color:#ffffff
    class A phone
    class B ext
    class C core
    class D,E,F,G out
```

`ble-messages.py` passes each message to `mcu-cmd` through a local socket, and sends the one-line reply back to the phone.

## Commands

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

## Project layout

| Path | What it is |
| --- | --- |
| `ble-messages.py` | The Bluetooth receiver (Nordic UART Service) |
| `src/main.rs` | The `mcu-cmd` service and its actions |
| `src/wifi.rs` | The two-message Wi-Fi change |
| `src/speed.rs` · `src/bin/speedtest.rs` | The `speedtest` program |
| `commands.conf` | Which messages are accepted |
| `install.sh` · `*.service` | Setup and the two systemd services |
| `mcu-wifi-connect` | Root helper that changes Wi-Fi without logging the password |
| `secure-boot/` | Optional verified boot with a Pico W key server |
| `media/` | The reel and its preview |

## Build and test

```bash
cargo test
cargo build --release
```

The tests never reboot, power off or change the network.

## Install as a service

Needs Raspberry Pi OS (Trixie), Rust from [rustup](https://rustup.rs) and `sudo`. On the Pi:

```bash
git clone https://github.com/htfpop/rpi4-ble.git
cd rpi4-ble
bash install.sh
```

`install.sh` installs the Bluetooth packages, runs the tests, builds both programs and sets up two services
that start at every boot:

| Service | What it runs |
| --- | --- |
| [`ble-messages`](ble-messages.service) | The Bluetooth receiver, advertised as `ckl_rpi` |
| [`mcu-cmd`](mcu-cmd.service) | The Rust command service |

It keeps an existing `~/.config/mcu-cmd/commands.conf`. `reboot`, `shutdown` and the Wi-Fi commands need
passwordless `sudo` for your user.

## Connect from your phone

In a BLE terminal app such as nRF Connect, connect to `ckl_rpi`, turn on notifications for the
Nordic UART TX characteristic (`6e400003-...`) and write messages to RX (`6e400002-...`).

Messages are logged to `~/ble-messages.log`, with Wi-Fi passwords hidden.

## Secure boot

[secure-boot/](secure-boot/) makes the Pi 4 start only a signed boot system, then boot its
encrypted kernel after a Pico W releases the key on a button press. It is optional and runs on a
real Pi 4 and Pico W. Read [what it does not protect against](secure-boot/README.md#what-this-does-not-protect-against) first.

## Security

> [!WARNING]
> There is no pairing, encryption or password. Anyone within Bluetooth range can run every listed command,
> including `reboot`, `shutdown` and changing the Wi-Fi network. Remove the ones you don't want from
> `commands.conf`.
