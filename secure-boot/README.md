# Pi 4 secure boot with a Pico W key server

A verified, encrypted boot chain for the Raspberry Pi 4. The Pi starts only a boot image signed
with your key, and it can decrypt its kernel only after you press a button on a separate Raspberry
Pi Pico W.

The Linux partition is not changed by the install, so an existing Raspberry Pi OS card keeps its
services and files.

A completed boot shows that:

- U-Boot accepted the boot image's RSA-4096 signature.
- The encrypted kernel bundle was signed with your key and has not been changed.
- The Pi and the Pico proved their identities to each other over mutual TLS.
- Someone pressed BOOTSEL on the Pico to release the decryption key.

These statements assume that U-Boot itself was not replaced, because nothing checks it. Read
[What this does not protect against](#what-this-does-not-protect-against) before relying on this.

> [!WARNING]
> The default AES key is 32 bytes of `0xFF`. It protects nothing until you
> [change it](#changing-keys).

**Contents:**
[How it boots](#how-it-boots) ·
[Requirements](#requirements) ·
[First-time setup](#first-time-setup) ·
[Existing cards](#install-on-an-existing-raspberry-pi-os-card) ·
[Bundles](#build-your-own-bundle) ·
[Keys](#changing-keys) ·
[Pico serial menu](#pico-serial-menu) ·
[LEDs](#leds) ·
[Troubleshooting](#troubleshooting) ·
[Security design](#security-design) ·
[Limits](#what-this-does-not-protect-against) ·
[Testing](#what-has-been-tested)

## How it boots

![Boot chain: U-Boot, signed loader, key release by the Pico W, decryption, Raspberry Pi OS kernel](https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/boot-chain.svg)

1. The Pi's firmware starts U-Boot from the card.
2. U-Boot checks the signature on `loader.itb` and refuses to start it if the check fails.
3. The loader joins your Wi-Fi, then checks the signature on `payload.sbb`. If the signature is
   wrong, it never contacts the Pico.
4. The loader finds the Pico and gets the AES key from it, as shown below.
5. The loader decrypts the payload in memory. A kernel is started with kexec, and a program is run
   directly.
6. For a kernel, a short check stage restarts the Wi-Fi chip if needed, then starts Raspberry Pi OS.

![Key release: the Pi finds the Pico, both authenticate, BOOTSEL is pressed, the key is sent](https://cdn.jsdelivr.net/gh/htfpop/rpi4-ble@main/docs/img/key-release.svg)

The Pi finds the Pico with a UDP broadcast, so the Pico needs no fixed address. The reply is not
trusted by itself: the TLS certificates decide whether the Pi is talking to your Pico.

## Requirements

**Hardware**

- Raspberry Pi 4 with a microSD card
- Raspberry Pi Pico W and a USB data cable
- A 2.4 GHz Wi-Fi network with a WPA2 password. Both boards must be on the same network, and it
  must let devices reach each other (guest networks often do not).
- A screen on the Pi is optional. It shows each step of the boot.

**Windows PC**

- Python 3. The scripts create their own virtual environment on first use.
- Docker Desktop
- A microSD card reader
- PuTTY or another serial terminal, only for the [Pico serial menu](#pico-serial-menu)

The boot files are built for the Pi 4, and the firmware for the Pico W. Other boards are not
supported.

## First-time setup

Run the commands from this folder.

1. Start Docker Desktop.
2. Run the build script:

   ```bat
   build-firmware.bat
   ```

   The first time, it creates your keys, opens `wifi.conf` and stops.
3. Enter the network name after `SSID=` and the password after `PASSWORD=`. Set `COUNTRY` to your
   two-letter country code if you are not in the US. Save the file.
4. Run `build-firmware.bat` again. The first full build compiles a Linux kernel, which takes about
   20 minutes. Later builds reuse the result.
5. **Flash the Pico.** Hold BOOTSEL while plugging it into the PC, then drag `keypico.uf2` from
   `%USERPROFILE%\.pi-secure-boot\out` onto the `RPI-RP2` drive. Unplug it and power it normally.
6. **Prepare the Pi's card.** Choose one:
   - To keep your current system, follow
     [Install on an existing Raspberry Pi OS card](#install-on-an-existing-raspberry-pi-os-card).
   - To try the chain alone, drag `examples\hello.sh` onto `build-bundle.bat`. Copy everything
     inside `out\sdcard`, and the new `examples\payload.sbb`, to an empty FAT32 card.
7. Power the Pi. When the Pico double-blinks, press BOOTSEL.

Your keys, `wifi.conf` and the build output are in `%USERPROFILE%\.pi-secure-boot`, outside the
repository. Set the `SB_HOME` environment variable to use another folder. Keep this folder private
and backed up.

## Install on an existing Raspberry Pi OS card

This encrypts the card's own 64-bit kernel (`kernel8.img`) and boots it through the secure chain.
Your services start as before. Only the kernel is encrypted. The Linux partition is neither
encrypted nor checked.

### Before you start

- **`config.txt` is replaced.** Its overlays and settings, such as display drivers, audio or USB
  serial, no longer apply. The original is in the backup.
- **There is one backup folder.** Installing on a second card overwrites the first card's backup.
  Copy `card-backup` somewhere else first.
- **The installer uses `aes.key`.** It has no `--key` option, so the Pico must be built with the
  same key.

### Install

1. Complete steps 1 to 5 of [First-time setup](#first-time-setup).
2. Shut the Pi down and put its card in the PC. If Windows offers to format a drive, say no.
3. Run the installer with the drive letter of the card's boot drive:

   ```bat
   install-card.bat E:
   ```

   It backs up the boot drive to `%USERPROFILE%\.pi-secure-boot\card-backup`, builds the encrypted
   bundle, then copies the secure boot files onto the card. If the backup or the bundle fails, the
   card's boot files are not changed.
4. Eject the card, boot the Pi, and press BOOTSEL when the Pico double-blinks.
5. On the Pi, hold kernel and firmware updates:

   ```bash
   sudo apt-mark hold raspi-firmware linux-image-rpi-v8
   ```

   An update overwrites the signed `.dtb` file, and the Pi then refuses to boot.

### Update the kernel later

This procedure has not been tested yet, so keep a copy of `card-backup` first.

1. On the Pi, run `sudo apt-mark unhold raspi-firmware linux-image-rpi-v8`, update, then hold the
   packages again.
2. Shut down before the Pi restarts, and put the card in the PC.
3. Run `install-card.bat E:` again. It encrypts the new kernel and restores the signed files. The
   original backup is kept.

### Undo

```bat
restore-card.bat E:
```

This copies the backed-up boot files over the current ones, and the Pi boots normally again.

- Files that secure boot added, such as `u-boot.bin` and `payload.sbb`, stay on the card unused.
  You can delete them.
- The backup holds the kernel from before the first install. If you updated the kernel since, it may
  no longer match the modules on the Linux partition.
- Files added by the optional [TV mirror](#optional-ssh-sessions-on-the-tv) are not removed.

### Optional: SSH sessions on the TV

Create an empty file named `tvmirror.on` on the boot drive. At the next secure boot, the loader adds
services to your Raspberry Pi OS that:

- copy every interactive SSH session to the TV
- show a "secure boot passed" banner at login, after a secure boot only
- size the console text to the screen
- write the network state to `netdiag.txt` on the boot drive

Anyone who can see the TV can read the sessions. Passwords that are not echoed do not appear.

<details>
<summary>Files it adds, and how to remove them</summary>

| Files | Purpose |
|---|---|
| `/etc/systemd/system/tvmirror.service`<br>`/etc/profile.d/zz-tvmirror.sh` | Copies SSH sessions to the TV |
| `/etc/systemd/system/secureboot-netdiag.service`<br>`/etc/secureboot-wifi.sh` | Writes `netdiag.txt` |
| `/etc/systemd/system/secureboot-banner.service`<br>`/etc/secureboot-banner.sh` | Shows the login banner |
| `/etc/systemd/system/secureboot-font.service`<br>`/usr/local/lib/secureboot/` | Sizes the console text |

To remove it, delete `tvmirror.on` first, because the loader adds the files again on every boot while
it exists. Then delete the files above and the four service links in
`/etc/systemd/system/multi-user.target.wants`.

</details>

## Build your own bundle

A bundle (`payload.sbb`) is an encrypted, signed program or kernel. To replace the one on the card,
copy the new file over it. The boot files and the Pico do not need rebuilding.

```bat
build-bundle.bat C:\path\to\program
build-bundle.bat C:\path\to\program --key C:\path\to\prod.key -o C:\path\to\payload.sbb
```

With no options, `payload.sbb` is written next to the program. With any option, it is written to
the current folder unless you give `-o`.

| Type | What it runs |
|---|---|
| `exec` (default) | A 64-bit ARM Linux program or a shell script, run as root from memory on one core. The loader has very few libraries, so link programs statically. The Pi stays idle after the program ends. |
| `kernel` | A Linux kernel started with kexec, using all four cores. It needs a command line that names the root partition. |

`install-card.bat` builds the kernel type for you. To do it by hand:

```bat
build-bundle.bat E:\kernel8.img --type kernel --cmdline-file E:\cmdline.txt -o E:\payload.sbb
```

Only the stock Raspberry Pi kernel has been tested as a kernel payload.

<details>
<summary>All bundle options</summary>

| Option | Meaning |
|---|---|
| `--key SOURCE` | The AES key: a file (32 bytes or 64 hex digits), `env:NAME`, `hex:DIGITS` or `test-ff`. Default: `aes.key` in the key folder. |
| `--type exec` or `--type kernel` | The payload type |
| `--cmdline "..."` | Kernel command line, at most 2048 bytes |
| `--cmdline-file FILE` | Reads the kernel command line from a file |
| `--sign-key FILE` | RSA-4096 private key (PEM). Default: `sign.key` in the key folder. The loader accepts only the key it was built with. |
| `-o FILE` | Output file |

A payload can be up to 512 MiB. To check a bundle against your keys:

```bat
.venv\Scripts\python sbtool.py verify payload.sbb
```

</details>

<details>
<summary>Bundle format</summary>

All numbers are little-endian.

| Offset | Size | Content |
|---|---|---|
| 0 | 4 | `SBB1` |
| 4 | 1 | Format version (1) |
| 5 | 1 | Type (1 = exec, 2 = kernel) |
| 6 | 2 | Length of the kernel command line |
| 8 | 12 | AES-GCM nonce, random for each build |
| 20 | 8 | Length of the ciphertext |
| 28 | varies | Command line, then ciphertext |
| after the ciphertext | 16 | GCM tag |
| last | 512 | RSA-4096 PSS signature over everything before it |

The header and command line are not encrypted, but the GCM tag and the signature both cover them.

</details>

## Changing keys

All keys are in `%USERPROFILE%\.pi-secure-boot`. The scripts create missing keys and never replace
existing ones.

| To change | Do this | Then |
|---|---|---|
| AES key | Put the new key in `aes.key` as 64 hex digits or 32 raw bytes | Run `build-firmware.bat`, reflash the Pico, rebuild every bundle |
| Signing key | Delete `sign.key` and `sign.crt` together | Run `build-firmware.bat`, recopy the card files, rebuild every bundle |
| TLS certificates | Delete `pico.key` and `pi.key` | Run `build-firmware.bat`, reflash the Pico, recopy the card files |

To recopy the card files and rebuild the bundle on a Raspberry Pi OS card in one step, run
`install-card.bat E:` again.

To write a random AES key, run this in PowerShell from this folder:

```powershell
.venv\Scripts\python -c "import secrets, pathlib; (pathlib.Path.home() / '.pi-secure-boot' / 'aes.key').write_text(secrets.token_hex(32))"
```

To keep the AES key elsewhere, pass the same `--key` to `build-firmware.bat` and `build-bundle.bat`.
`install-card.bat` always uses `aes.key`.

## Pico serial menu

The Pico logs over its USB cable and has a menu for its Wi-Fi settings. With it plugged into the PC,
find its port and open it (PowerShell; replace `COM5` with yours):

```powershell
Get-PnpDevice -Class Ports -PresentOnly
putty -serial COM5 -sercfg 115200,8,n,1,N
```

Press Enter for the menu:

```text
1) Choose a network from a list
2) Type a network name
3) Change the password
4) Save and restart
5) Forget saved settings
6) Network status and device info
7) Ping an address
0) Cancel changes
```

- **Saving and forgetting** need BOOTSEL held while you press Enter, so software on the PC cannot do
  either alone.
- **Saved settings** replace the ones from `wifi.conf` and survive flashing a new `.uf2`. Forgetting
  them returns to what `wifi.conf` had when the firmware was built.
- **The Pi is not affected.** Its Wi-Fi comes from `wifi.conf`. After changing that file, run
  `build-firmware.bat` and recopy the card files.
- **BOOTSEL does not release the key** while you are partway through the menu or have an unsaved
  change. An idle menu is cancelled after two minutes.
- **Option 6** shows the network name, Wi-Fi state, IP and MAC addresses, gateway, signal, counts of
  connections, keys sent and failures, board ID, build date and uptime. It never shows a password or
  key.
- **Option 7** sends four pings to an address you type, or to the router if you press Enter. The Pico
  also answers pings, so `ping <pico-ip>` from a PC checks that it is reachable.

## LEDs

| Moment | Pi 4 (green) | Pico W |
|---|---|---|
| Joining Wi-Fi, or the Pico waiting for the Pi | Blinking | Slow blink |
| Waiting for your press | Blinking | Double blink |
| Key sent and payload opened | Steady | Steady |
| Failure | Off | Rapid blink |

The Pi's LED starts blinking when the loader runs. After a kernel payload starts, Raspberry Pi OS
controls it again.

There is no time limit for the press: both boards wait. Press BOOTSEL only when you are booting the
Pi yourself, because a request left waiting stays armed.

## Troubleshooting

Put the card in a PC and look at the boot drive. These files hold no keys or passwords, but they can
contain your network name and addresses, so check them before sharing.

| File | Written by | What it tells you |
|---|---|---|
| `uboot-ran.txt` | U-Boot, on every boot | U-Boot started |
| `uboot-refused.txt` | U-Boot, on failure | The boot image or `.dtb` was missing, damaged or not signed with your key |
| `bootlog.txt` | The loader | How far the boot got, and why it stopped |
| `wifidebug.txt` | The check stage, kernel payloads only | Wi-Fi chip state and all kernel messages |
| `netdiag.txt` | Raspberry Pi OS, only with `tvmirror.on` | Network state when the system starts and 30 seconds later |

Files from earlier boots stay on the card. Delete them, then boot once more to get a clear picture.

### The Pi does not start

| What you find | Meaning |
|---|---|
| None of the files | U-Boot did not start. Check that all of `out\sdcard` was copied. |
| `uboot-ran.txt` only | It stopped after U-Boot started and before the loader. |
| `uboot-refused.txt` | U-Boot refused the image. After a system update, run `install-card.bat` again. |
| `bootlog.txt` | Read its last lines and use the table below. |

| Message in `bootlog.txt` | What to do |
|---|---|
| `could not join` | Check the name and password in `wifi.conf`, rebuild and recopy the card files. |
| `no key server answered` | Check that the Pico is powered and on the same network. The Pi stops looking after about a minute. |
| `TLS handshake failed` | The Pico and the card were built from different keys. Rebuild both. |
| `BAD SIGNATURE` | `payload.sbb` was changed or signed with another key. Rebuild it. |
| `wrong key` | The Pico's AES key is not the one the bundle was built with. |

To go back to a normal boot, run `restore-card.bat E:`.

### The Pico does not join Wi-Fi

Open the [serial menu](#pico-serial-menu) and choose option 6. If you changed `wifi.conf` and
reflashed but the Pico still uses the old network, it has saved settings. Clear them with option 5.

### Wi-Fi is missing after a secure boot

The Wi-Fi chip loses power when the loader hands over to the decrypted kernel. This is expected. A
check stage inside that kernel (`pi/loader/stage2`) turns the chip back on before Raspberry Pi OS
starts, and makes up to two attempts.

`wifidebug.txt` records the chip's power, clocks, pins and controller state, what changed since the
loader used it, and the result of each attempt. For the state after Raspberry Pi OS starts, create
`tvmirror.on` and read `netdiag.txt`.

### Text size on a TV

The console text is sized to the screen in the loader, in the check stage and, with `tvmirror.on`, in
Raspberry Pi OS. A 1080p or 4K screen shows 120 characters a line. Screens narrower than 1200 pixels
keep the kernel's standard font.

`config.txt` asks for a 1080p TV picture without a black border. If the picture is wrong for your
screen, remove the `hdmi_` lines to let the firmware choose. Keep `enable_uart=1`, because U-Boot
hangs on a Pi 4 without it.

## Security design

| Stage | Protection | Where it is checked |
|---|---|---|
| U-Boot, firmware files, `config.txt`, `.dtb` | None | Nowhere |
| Boot image (`loader.itb`: kernel and loader) | RSA-4096 signature, SHA-256 hashes | U-Boot on the Pi, using the public key in the `.dtb` |
| U-Boot settings | Built in; no saved environment and no boot prompt | Fixed when U-Boot is built |
| Bundle signature | RSA-4096 PSS with SHA-256 | Loader, before it contacts the Pico |
| Pico's identity | ECDSA P-256 certificate, exact match required | Loader, during and just after the TLS handshake |
| Pi's identity | ECDSA P-256 certificate, `pi.crt` is the only trusted one | Pico, during the TLS handshake |
| Key transfer | TLS 1.2, ephemeral ECDH, AES-GCM | Both boards |
| Key release | BOOTSEL press; a button already held does not count | Pico |
| Payload | AES-256-GCM | Loader; nothing starts unless the tag is valid |

Neither board has a clock at boot, so certificate dates are not enforced.

The Pico listens on TCP port 8443 for TLS and UDP port 8444 for discovery. It serves one connection
at a time, and a new connection replaces the earlier one.

## What this does not protect against

This project is not tamper-proof, has no hardware root of trust and holds no security certification.

- **Someone who changes the card's `u-boot.bin` or `.dtb`.** Nothing checks U-Boot or the public key
  it uses. Closing that gap needs the Pi 4's one-time-programmable secure boot fuses, which cannot be
  undone. This project does not burn them.
- **Someone who changes the Linux partition.** Only the kernel is encrypted and checked. Programs,
  settings and files on the Linux partition are not.
- **Someone who copies the card.** It holds the Wi-Fi password and the Pi's TLS key, so they can ask
  the Pico for the AES key. They still need you to press BOOTSEL: press it only when you are booting
  your own Pi.
- **Someone who reads the kernel from the card.** `install-card.bat` leaves the original, unencrypted
  `kernel8.img` in place. The loader compares it with the decrypted kernel but does not boot it.
- **Someone who has the Pico.** The AES key, TLS key and Wi-Fi password are in its flash and can be
  read over USB.
- **Someone who can read your PC's key folder.** The keys, the Wi-Fi password and the Pico firmware
  are stored there without encryption.
- **An older bundle.** Any bundle signed with your key is accepted. There is no rollback protection.
- **The payload once running.** The decrypted program is in the Pi's memory.

The login banner and the on-screen results are for information. They are not proof to someone who
does not trust the card.

## What has been tested

| Tested | Where |
|---|---|
| The full boot, from U-Boot through the BOOTSEL press to the decrypted stock Raspberry Pi kernel | Real Pi 4 and Pico W |
| Wi-Fi, SSH, and the Bluetooth and Remote Desktop services running afterwards | Real Pi 4 and Pico W |
| U-Boot refusing an unsigned or damaged image | Emulator only (QEMU `raspi4b`) |
| Console text sizes from 800x480 to 4K | Emulator only |
| Building, signing, decrypting and rejecting bundles | 20 unit tests, all passing |

## Running the tests

Run these from this folder. The Python environment exists after you have run any build script once.

```bat
.venv\Scripts\python -m pytest tests\test_sbtool.py
```

Every run of `build-firmware.bat` also checks that the signed boot image verifies and that an
unsigned copy does not.

<details>
<summary>Loader and Pico menu tests (Linux)</summary>

`tests/mock_pico_e2e.py` runs the Pi's loader against a stand-in Pico. It covers a good bundle, a
changed bundle, another signer, a wrong key, an impostor Pico and a client without the Pi's key. It
needs GCC, the OpenSSL development files and `python3-cryptography`.

```bash
gcc -O2 -o /tmp/sbloader pi/loader/sbloader.c -lssl -lcrypto
python3 tests/mock_pico_e2e.py /tmp/sbloader
```

`tests/wifi_setup_test.c` tests the Pico's Wi-Fi menu without a Pico:

```bash
gcc -I pico tests/wifi_setup_test.c pico/wifi_setup.c -o /tmp/wifi_setup_test && /tmp/wifi_setup_test
```

</details>

<details>
<summary>What the build uses</summary>

- Raspberry Pi's Linux kernel at a fixed commit, rebuilt with kexec, which their package leaves off.
  It runs only the loader. Your own kernel is not modified.
- U-Boot v2026.10
- Pico SDK 2.2.0
- `ccache` in a Docker cache, which speeds up kernel recompiles. `docker builder prune` clears it.

</details>

## License

Free for noncommercial use, with commercial licenses for sale. See the [main README](../README.md#license).
