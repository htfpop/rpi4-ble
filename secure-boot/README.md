# Pi 4 secure boot with a Pico W key server

The Pi 4 boots U-Boot, which starts only an image signed with your key. That image joins
Wi-Fi, connects to the Pico W over mutual TLS, and waits for you to press BOOTSEL. The Pico
then releases the AES key, and the Pi decrypts `payload.sbb` and runs it.

- Payload: AES-256-GCM, signed with RSA-4096 (PSS, SHA-256)
- Boot image: SHA-256 and RSA-4096, checked by U-Boot
- TLS 1.2 with ECDSA P-256 certificates, each side pinned to the other

## Day to day: build a bundle

    build-bundle.bat C:\path\to\program
    build-bundle.bat C:\path\to\program --key C:\path\to\prod.key -o payload.sbb

Copy `payload.sbb` onto the Pi's card. No rebuild is needed.

`--key` takes a file (32 bytes or 64 hex digits), `env:NAME`, `hex:...` or `test-ff`.
Without it, `aes.key` in your key folder is used.

There are two payload types:

- `exec` (default): a 64-bit ARM Linux program or shell script, run as root from memory on one
  core. The loader has very few libraries, so link programs statically.
- `kernel`: an OS kernel started with kexec. It gets all four cores.

## Keep your current Raspberry Pi OS

The payload is your Pi's own kernel, so your services (Bluetooth commands, Remote Desktop)
start as before. Only the boot system and kernel are checked and encrypted: the Linux
partition stays as it is.

1. Run `build-firmware.bat` and flash the Pico (see First time).
2. Shut the Pi down and put its card in the PC. If Windows offers to format a drive, say no.
3. From this folder, with your card's drive letter:

       install-card.bat E:

   It backs up the boot drive to `%USERPROFILE%\.pi-secure-boot\card-backup`, encrypts the
   card's own kernel and copies the secure boot files on.
4. Eject, boot the Pi, and press BOOTSEL when the Pico double-blinks.

To go back: `restore-card.bat E:`. If the Pi does not start, `bootlog.txt` on the boot drive
says how far it got. No `bootlog.txt` but a `uboot-ran.txt` means it stopped before the loader.

### Text size on a TV

`config.txt` asks for a full 1080p TV picture without a black border. Remove its `hdmi_` lines to let
the firmware choose. `sbfont` then sizes the console text to the screen, about 110 to 120 characters
a line at any resolution, in the loader, the check stage and (with `tvmirror.on`) the system.

### If Wi-Fi is missing after a secure boot

The decrypted kernel first runs a small check stage (`pi/loader/stage2`). It shows the Wi-Fi
chip's power, clocks, pins and controller state, what changed since the loader used it, and tries
to restart the chip. `wifidebug.txt` on the boot drive keeps all of it, with the kernel messages.

### SSH sessions on the TV (optional)

Create an empty file named `tvmirror.on` on the boot drive. Before starting your kernel, the
loader then adds six files to your Raspberry Pi OS: `tvmirror.service`, `zz-tvmirror.sh`
(in `/etc/profile.d`), `secureboot-netdiag.service` and `/etc/secureboot-wifi.sh`, which records
whether Wi-Fi came up, and `secureboot-banner.service` with
`/etc/secureboot-banner.sh`, which puts a "secure boot passed" banner on the login screen after a
secure boot only. Every interactive SSH session is then
copied to the TV, and `netdiag.txt` on the boot drive records the network state a minute after
each boot. To remove it, delete `tvmirror.on` and those six files (and the two links in
`multi-user.target.wants`).

- **Hold Pi updates.** An update to the kernel or firmware overwrites the signed `.dtb`, and the
  Pi then refuses to boot. On the Pi: `sudo apt-mark hold raspi-firmware linux-image-rpi-v8`.
  After an update, copy the `sdcard` files again and rebuild the bundle.
- Your own `config.txt` lines are replaced (for example USB serial over USB-C).

## First time

1. Start Docker Desktop.
2. Run `build-firmware.bat`. It creates your keys and opens `wifi.conf`. Enter your 2.4 GHz
   network, save, and run it again. The first run takes a while.
3. **Pico:** hold BOOTSEL while plugging it in, then drag `keypico.uf2` onto the `RPI-RP2` drive.
   Unplug and power it normally.
4. **Pi:** to keep your current system, follow the section above. To try the chain alone, copy
   everything inside `out\sdcard` and a `payload.sbb` to a FAT32 card.
5. When the Pico double-blinks, press BOOTSEL.

Keys and build output are in `%USERPROFILE%\.pi-secure-boot`, outside OneDrive.

For a first try, use `examples\hello.sh` as the payload: drag it onto `build-bundle.bat`.

## Pico serial log

The Pico logs over its USB cable. With it plugged into the PC, find the port and open it
(PowerShell; replace `COM5` with yours):

    Get-PnpDevice -Class Ports -PresentOnly
    putty -serial COM5 -sercfg 115200,8,n,1,N

## Change the Pico's Wi-Fi over serial

In the serial terminal, press Enter for a menu (no rebuild needed; 2.4 GHz, WPA2):

    1) Choose a network from a list
    2) Type a network name
    3) Change the password
    4) Save and restart
    5) Forget saved settings
    6) Network status and device info
    7) Ping an address
    0) Cancel changes

Option 6 shows the Wi-Fi state, IP, gateway, signal and MAC address, how many connections, keys
and failures there have been, the board ID, build date and uptime. No password or key is shown.

Option 7 sends four pings to an address you type (Enter for the router). The Pico also answers
pings, so `ping <its IP>` from a PC checks that it is reachable.

Saving and forgetting need BOOTSEL held while you press Enter. The password shows as `*`.
Saved settings survive flashing a new `.uf2`; forgetting goes back to what `wifi.conf` had at
build time. While a change is unsaved, BOOTSEL does not release the key, and an idle menu is
dropped after two minutes. The Pi's Wi-Fi still comes from `wifi.conf`.

## LEDs

| Moment | Pi 4 (green) | Pico W |
|---|---|---|
| Starting, joining Wi-Fi | blinking | slow blink |
| Waiting for your press | blinking | double blink |
| Success | steady | steady |
| Failure | off | rapid blink |

There is no time limit for the press: both boards wait. Press it only when you are booting the
Pi yourself, because a request left waiting stays armed.

## Changing keys

- **AES key:** put the new key in `aes.key` (or pass `--key` to both scripts), run
  `build-firmware.bat`, reflash the Pico, and rebuild your bundles.
- **Signing key or certificates:** delete the files in the key folder, run
  `build-firmware.bat`, then reflash the Pico and recopy the card.

The default AES key is 32 bytes of `0xFF`. It protects nothing until you change it.

## What this does not protect against

- **Someone who swaps the card's `u-boot.bin` or `.dtb`.** Nothing checks U-Boot or the public
  key it uses. Closing that
  needs the Pi 4's one-time-programmable secure boot fuses, which cannot be undone. Not done here.
- **Someone who copies the card.** It holds the Wi-Fi password and the Pi's TLS key, so they
  can ask the Pico for the AES key. They still need you to press BOOTSEL: press it only when
  you are booting your own Pi.
- **Someone who has the Pico.** The AES key is in its flash and can be read over USB.
- **The payload once running.** The decrypted program is in the Pi's memory.

## Tested so far

In an emulator (QEMU raspi4b): U-Boot starts the signed image and refuses a damaged one, and the
loader hands off with kexec to the stock Raspberry Pi kernel, which mounts its root partition with
all four cores. Wi-Fi and the Pico steps were faked there. The loader's TLS and decryption pass
against a stand-in Pico. Nothing has run on a real Pi 4 or Pico W yet, so Wi-Fi, the LEDs, the
BOOTSEL button, the link between the two boards, Bluetooth and Remote Desktop are unproven.

The loader uses Raspberry Pi's kernel rebuilt with kexec. The first build compiles it (about 20
minutes); Docker keeps the result, and `ccache` speeds up recompiles.

## Tests

    .venv\Scripts\python -m pytest tests\test_sbtool.py

`tests/mock_pico_e2e.py` checks the Pi's loader against a stand-in Pico (run it in Linux).
`build-firmware.bat` also checks that the signed image verifies and an unsigned copy does not.
