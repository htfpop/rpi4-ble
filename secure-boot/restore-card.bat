@echo off
rem Puts the card's boot drive back the way install-card.bat found it:  restore-card.bat E:
setlocal
if "%~1"=="" (echo usage: restore-card.bat E: & exit /b 2)
if not defined SB_HOME set "SB_HOME=%USERPROFILE%\.pi-secure-boot"
if not exist "%~1\cmdline.txt" (echo No Raspberry Pi boot drive at %~1 & exit /b 1)
if not exist "%SB_HOME%\card-backup\config.txt" (echo No backup in %SB_HOME%\card-backup & exit /b 1)
robocopy "%SB_HOME%\card-backup" "%~1\." /E /IS /IT /R:1 /W:1 /NFL /NDL /NJH /NJS >nul
if errorlevel 8 (echo Restore failed. & exit /b 1)
echo Restored. Eject the card before removing.
