@echo off
rem Puts secure boot on the Pi's card:  install-card.bat E:
rem Backs up the boot drive first. Undo with restore-card.bat E:
setlocal
if "%~1"=="" (echo usage: install-card.bat E: & exit /b 2)
if not defined SB_HOME set "SB_HOME=%USERPROFILE%\.pi-secure-boot"
if not exist "%~1\kernel8.img" (echo No Raspberry Pi boot drive at %~1 & exit /b 1)
if not exist "%SB_HOME%\out\sdcard\loader.itb" (echo Run build-firmware.bat first. & exit /b 1)

findstr /b /c:"kernel=u-boot.bin" "%~1\config.txt" >nul && goto have_secure
robocopy "%~1\." "%SB_HOME%\card-backup" /MIR /XD "System Volume Information" /R:1 /W:1 /NFL /NDL /NJH /NJS >nul
if errorlevel 8 (echo Backup failed, card not changed. & exit /b 1)
echo Backed up the boot drive to %SB_HOME%\card-backup
goto build
:have_secure
if not exist "%SB_HOME%\card-backup\config.txt" (echo This card already has secure boot and there is no backup of it. & exit /b 1)

:build
call "%~dp0build-bundle.bat" "%~1\kernel8.img" --type kernel --cmdline-file "%~1\cmdline.txt" -o "%~1\payload.sbb"
if errorlevel 1 (echo Could not build the bundle, card boot files not changed. & exit /b 1)
del "%~1\bootlog.txt" "%~1\uboot-ran.txt" "%~1\uboot-refused.txt" 2>nul
robocopy "%SB_HOME%\out\sdcard" "%~1\." /E /IS /IT /R:1 /W:1 /NFL /NDL /NJH /NJS >nul
if errorlevel 8 (echo Copy failed. Run restore-card.bat %~1 & exit /b 1)
echo Secure boot is on the card. Eject it before removing.
