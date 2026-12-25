#!/bin/bash
# Run on the Pi as your normal user (not with sudo): bash install.sh
set -euo pipefail
cd "$(dirname "$0")"
export PATH="$HOME/.cargo/bin:$PATH"

sudo apt-get install -y bluez python3-dbus python3-gi iw
cargo test --quiet
cargo build --release --quiet

sudo install -m 755 target/release/mcu-cmd target/release/speedtest ble-messages.py /usr/local/bin/
sudo install -o root -g root -m 755 mcu-wifi-connect /usr/local/sbin/mcu-wifi-connect
mkdir -p ~/.config/mcu-cmd
[ -e ~/.config/mcu-cmd/commands.conf ] || cp commands.conf ~/.config/mcu-cmd/

for unit in mcu-cmd ble-messages; do
  sed "s/YOURUSER/$(id -un)/" "$unit.service" | sudo tee "/etc/systemd/system/$unit.service" >/dev/null
done
sudo systemctl daemon-reload
sudo systemctl enable bluetooth mcu-cmd ble-messages
sudo systemctl restart mcu-cmd ble-messages
systemctl is-active mcu-cmd ble-messages
