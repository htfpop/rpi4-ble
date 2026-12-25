@echo off
rem Encrypt and sign a binary for the Pi.
rem   build-bundle.bat path\to\program [--key SOURCE] [--type exec^|kernel] [-o out.sbb]
rem With no options it writes payload.sbb next to the program.
setlocal
if "%~1"=="" goto usage
call "%~dp0setup-env.bat" || exit /b 1
"%PY%" "%~dp0sbtool.py" init >nul || exit /b 1
if not "%~2"=="" goto with_options

"%PY%" "%~dp0sbtool.py" bundle "%~1" -o "%~dp1payload.sbb"
exit /b %errorlevel%

:with_options
"%PY%" "%~dp0sbtool.py" bundle %*
exit /b %errorlevel%

:usage
echo Usage: build-bundle.bat FILE [--key SOURCE] [--type exec^|kernel] [--cmdline "..."] [-o OUT]
echo SOURCE is a key file, env:NAME, hex:64digits or test-ff.
exit /b 2
