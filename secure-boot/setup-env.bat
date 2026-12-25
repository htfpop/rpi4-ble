@echo off
rem Sets PY to a Python with the needed package, creating .venv on first use.
set "PY=%~dp0.venv\Scripts\python.exe"
if exist "%PY%" exit /b 0
echo First run: setting up Python packages...
python -m venv "%~dp0.venv" || (echo Python 3 is required: https://www.python.org/downloads/ & exit /b 1)
"%PY%" -m pip install --quiet -r "%~dp0requirements.txt" || exit /b 1
exit /b 0
