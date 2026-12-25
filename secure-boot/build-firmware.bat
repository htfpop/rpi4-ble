@echo off
rem Build the Pico W firmware and the Pi's SD card files. Needs Docker Desktop running.
rem   build-firmware.bat [--key SOURCE]
rem Run again after changing the AES key or the Wi-Fi settings.
setlocal
set "HOME_DIR=%USERPROFILE%\.pi-secure-boot"
if defined SB_HOME set "HOME_DIR=%SB_HOME%"
set "OUT=%HOME_DIR%\out"

call "%~dp0setup-env.bat" || exit /b 1
"%PY%" "%~dp0sbtool.py" init || exit /b 1
findstr /r /c:"^SSID=." "%HOME_DIR%\wifi.conf" >nul || goto need_wifi
"%PY%" "%~dp0sbtool.py" pico-header %* || exit /b 1

docker info >nul 2>&1 || (echo error: start Docker Desktop first & exit /b 1)
if not exist "%OUT%" mkdir "%OUT%"
echo Building the Pico W firmware...
docker build -q -t sb-pico "%~dp0pico" >nul || exit /b 1
docker run --rm -v "%~dp0pico:/src:ro" -v "%HOME_DIR%:/keys:ro" -v "%OUT%:/out" sb-pico sh /src/build.sh || exit /b 1
echo Building the Pi boot files (the first run takes a while)...
docker build -t sb-pi "%~dp0pi" || exit /b 1
docker run --rm -v "%HOME_DIR%:/keys:ro" -v "%OUT%:/out" sb-pi || exit /b 1

echo.
echo Done. Pico: %OUT%\keypico.uf2
echo       Pi:   copy everything in %OUT%\sdcard to a FAT32 card, then add payload.sbb
exit /b 0

:need_wifi
echo Fill in SSID and PASSWORD in "%HOME_DIR%\wifi.conf", save, then run this again.
start "" notepad "%HOME_DIR%\wifi.conf"
exit /b 1
