@echo off
setlocal
cd /d "%~dp0"
where py >nul 2>nul
if not errorlevel 1 (
    py -3 "%~dp0OmniNetISO.py" --self-test %*
    goto :done
)
where python >nul 2>nul
if not errorlevel 1 (
    python "%~dp0OmniNetISO.py" --self-test %*
    goto :done
)
echo Python 3.10 or newer is required.
echo Install Python from https://www.python.org/downloads/windows/
:done
pause
