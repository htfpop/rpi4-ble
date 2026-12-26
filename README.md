<div align="center">

# rpi4-ble

**Run a Raspberry Pi 4 from your phone. Start it only when a person approves.**

Text commands over Bluetooth to a headless Pi, with an optional boot chain that checks signatures,<br>
waits for someone to press a button on a second board, and only then decrypts the kernel.

![Raspberry Pi 4](https://img.shields.io/badge/Raspberry%20Pi-4-C51A4A?style=for-the-badge&logo=raspberrypi&logoColor=white)
![Pico W](https://img.shields.io/badge/Pico-W-C51A4A?style=for-the-badge&logo=raspberrypi&logoColor=white)
![Rust](https://img.shields.io/badge/Rust-2021-DEA584?style=for-the-badge&logo=rust&logoColor=white)
![Bluetooth LE](https://img.shields.io/badge/Bluetooth-LE-0082FC?style=for-the-badge&logo=bluetooth&logoColor=white)
![RSA-4096](https://img.shields.io/badge/Signed-RSA--4096-30A14E?style=for-the-badge)
![AES-256-GCM](https://img.shields.io/badge/Encrypted-AES--256--GCM-30A14E?style=for-the-badge)

<a href="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/media/rpi-sizzle-reel-web.mp4">
  <img src="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/media/reel-preview.gif" alt="Silent preview of the 90 second film; click for the full video" width="100%">
</a>

**[Watch the 90 second film](https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/media/rpi-sizzle-reel-web.mp4)** · [Full quality download](https://github.com/htfpop/rpi4-ble/raw/main/media/rpi-sizzle-reel.mp4) (69 MB)<br>
<sub>Simulated visuals with example values. The Bluetooth and secure boot code it shows is in this repository.</sub>

[What it does](#what-it-does) · [How it works](#how-it-works) · [Secure boot](#secure-boot) · [Quick start](#quick-start) · [Commands](#commands) · [Status](#status) · [Limits](#security-limits) · [Use it in a product](#using-this-in-a-product) · [License](#license)

</div>

---

## What it does

<table>
<tr>
<td width="50%" valign="top">
<img src="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/phone.jpg" alt="A phone sends led on over Bluetooth, gets the reply GPIO17 high, and the light on the Pi turns on" width="100%">
<h3>Control it from your phone</h3>
Send <code>status</code>, <code>ip</code> or <code>led on</code> from any Bluetooth LE terminal app and read the reply on the same screen. This needs no network, monitor or keyboard.
</td>
<td width="50%" valign="top">
<img src="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/allowlist.jpg" alt="The message format disk is rejected in red beside the list of allowed commands" width="100%">
<h3>Only the commands you list</h3>
Each message is matched against a short text file. Anything else gets <code>unknown command, send help</code>. A message never reaches a shell.
</td>
</tr>
<tr>
<td width="50%" valign="top">
<img src="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/signature.jpg" alt="Two rows of bytes, with the one changed byte in red. Change one byte. It stops." width="100%">
<h3>Signed, or it does not start</h3>
U-Boot checks an RSA-4096 signature on the boot image before running it. Change one byte and the boot stops.
</td>
<td width="50%" valign="top">
<img src="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/key-press.jpg" alt="A finger presses the BOOTSEL button on the Pico W. No press, no key." width="100%">
<h3>A person approves every start</h3>
The Pi boots from an encrypted kernel. A Pico W holds the key and releases it only after someone presses its button.
</td>
</tr>
<tr>
<td width="50%" valign="top">
<img src="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/decrypt.jpg" alt="Black encrypted tiles turn into red decrypted ones. Decrypting in memory." width="100%">
<h3>Decrypted in memory</h3>
The loader checks the kernel's signature and its AES-256-GCM tag, then starts it. If either check fails, nothing runs.
</td>
<td width="50%" valign="top">
<img src="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/remote-desktop.jpg" alt="Hands typing on a laptop that shows the Pi's desktop, with the Pi 4 beside it" width="100%">
<h3>Your normal system afterwards</h3>
Raspberry Pi OS starts as usual, with your files and services. Add <code>xrdp</code> to use its desktop from a laptop.
</td>
</tr>
</table>

**Where it fits:** headless equipment in a lab or workshop, demonstrations of verified boot with human approval, and teaching how signing, mutual TLS and encryption work together on hardware you can hold.

## How it works

<img src="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/architecture.svg" alt="A phone sends a message over Bluetooth LE to ble-messages (Python), which passes it through a local socket to mcu-cmd (Rust). Only messages listed in commands.conf run an action: GPIO and LED, Wi-Fi, status, power or speed test." width="100%">

- **[`ble-messages.py`](ble-messages.py)** receives each message over the Nordic UART Service and sends back a one-line reply.
- **[`mcu-cmd`](src/main.rs)** is a Rust service with no third-party crates. It listens on a local socket that only its own user can open, and runs a fixed set of built-in actions.
- **[`commands.conf`](commands.conf)** links each message to an action. Edits apply to the next message, with no restart.

Both services start at boot and restart if they fail. Wi-Fi passwords are kept out of the logs.

## Secure boot

Optional, and separate from the Bluetooth part. Your Raspberry Pi OS keeps its files and services. The boot settings in `config.txt` are replaced, and the installer backs up the originals first.

<img src="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/boot-chain.svg" alt="Secure boot in five stages: U-Boot, which is not itself checked, verifies the loader; the loader verifies the payload; a person presses BOOTSEL on the Pico W to release the key; the payload is decrypted in memory; the normal Raspberry Pi OS kernel starts." width="100%">

| Stage | Protection |
| --- | --- |
| Boot image | SHA-256 and RSA-4096 signature, checked by U-Boot |
| Link between the boards | Mutual TLS 1.2 with pinned ECDSA P-256 certificates |
| Key release | A press of BOOTSEL on the Pico W, with no time limit |
| Kernel | AES-256-GCM, signed with RSA-4096, decrypted in memory |

The screen shows each step as it happens: which board the Pi connected to, which certificate it accepted, and the kernel's bytes before and after decryption.

<img src="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/boot-loader.png" alt="Boot loader output: the kernel is decrypted, recognised as Linux, and every check has passed" width="100%">

<div align="center"><sub>Loader output, drawn from a sample run.</sub></div>

**[Read the secure boot guide](secure-boot/README.md)** for setup, building your own signed bundle, and [what it does not protect against](secure-boot/README.md#what-this-does-not-protect-against).

## Quick start

**You need** a Raspberry Pi 4 with Raspberry Pi OS (Trixie), [Rust](https://rustup.rs), and a phone with a Bluetooth LE terminal app such as nRF Connect. Secure boot also needs a Pico W and a Windows PC with Docker Desktop.

1. On the Pi, as your normal user:

   ```bash
   git clone https://github.com/htfpop/rpi4-ble.git
   cd rpi4-ble
   bash install.sh
   ```

   This installs the Bluetooth packages, runs the tests, builds both programs and starts two services, [`ble-messages`](ble-messages.service) and [`mcu-cmd`](mcu-cmd.service).

2. In the phone app, connect to `ckl_rpi`. To use your own name, change `NAME` in `ble-messages.py` before you install.

3. Turn on notifications for the TX characteristic (`6e400003-...`), then write `ping` to RX (`6e400002-...`). The Pi replies `pong`.

`reboot`, `shutdown` and the Wi-Fi commands need passwordless `sudo` for your user. An existing `~/.config/mcu-cmd/commands.conf` is kept when you install again.

## Commands

| Send | What happens |
| --- | --- |
| `help` | Lists the commands |
| `status` | CPU temperature (°F), uptime, load and free memory |
| `ip` · `wifi` | Network address, or Wi-Fi name and signal |
| `wifi join NAME`, then `wifi pass PASSWORD` | Changes network, and returns to the old one if that fails |
| `speedtest`, then `speedresult` | Measures ping, download and upload |
| `led on` · `led off` · `led status` | Controls GPIO 17 |
| `blink` | Blinks the green light on the board |
| `reboot` · `shutdown` | Restarts or powers off the Pi |
| `ping` · `cointoss` | `pong`, and heads or tails |

Add your own in one line. GPIO 2 to 27 can be set high, set low or read, and `say` returns fixed text:

```ini
relay on = gpio_high 22
door = gpio_read 5
site = say Rack 4, north wall
```

## Status

| Part | Tested |
| --- | --- |
| Bluetooth commands | On a real Pi 4 |
| Full secure boot, from signature check to the decrypted kernel | On a real Pi 4 and Pico W |
| Wi-Fi, SSH, Bluetooth and Remote Desktop services after a secure boot | On the same Pi 4. Remote Desktop uses `xrdp`, which you install yourself |
| Refusing an unsigned or damaged boot image | Emulator only |
| `wifi join` onto a different network | Unit tests only |
| `install.sh` on a fresh card | Not yet tested |

This is a working prototype. It has had no outside security review.

## Security limits

> [!WARNING]
> **Bluetooth has no pairing or password.** Anyone in range can send every command you list, including
> `reboot`, `shutdown` and Wi-Fi changes, and Wi-Fi passwords sent this way are not encrypted. Remove the
> commands you do not want from `commands.conf`.

> [!IMPORTANT]
> **Secure boot starts at U-Boot, and nothing checks U-Boot itself.** That would need the Pi's one-time
> fuses, which this project does not burn. Only the kernel is encrypted and checked, not your files or
> programs, and the installer leaves the original unencrypted kernel on the card. The default AES key is
> a placeholder that you must replace.

## Project layout

| Path | Contents |
| --- | --- |
| [`ble-messages.py`](ble-messages.py) | Bluetooth receiver |
| [`src/`](src) | The `mcu-cmd` service, Wi-Fi changes and speed test |
| [`commands.conf`](commands.conf) | The commands you allow |
| [`install.sh`](install.sh) | Setup for both services |
| [`secure-boot/`](secure-boot) | Signed boot image, Pico W key server and Windows bundle tool |
| [`media/`](media) | The film and its preview |

Run the tests on the Pi with `cargo test`. They never reboot it, power it off or change its network.

## Using this in a product

<img src="https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/hero.jpg" alt="A Raspberry Pi 4 and a Pico W, status lights green, on a dark surface" width="100%">

Want this on your own hardware, with your own keys, commands or approval step? [Open an issue](https://github.com/htfpop/rpi4-ble/issues/new) and describe what you are building. Issues are public, so leave out anything confidential.

## License

Free for noncommercial use under the [PolyForm Noncommercial License 1.0.0](LICENSE.md). That covers hobby projects, personal study, schools, charities and government.

**Companies can buy a commercial license.** To use this in a product, a service or your business, [open an issue](https://github.com/htfpop/rpi4-ble/issues/new) to ask for terms.

Keep the [`NOTICE`](NOTICE) line with any copy you share. The [third-party parts](THIRD-PARTY-NOTICES.md) keep their own licenses.

<sub>Raspberry Pi is a trademark of Raspberry Pi Ltd. This project is independent and is not endorsed by Raspberry Pi Ltd.</sub>
