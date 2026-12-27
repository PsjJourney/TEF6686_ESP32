@echo off
REM Launch the phone web remote relay (uses the XDRGTK password from the tuner menu).
REM Example:
REM   phone_remote.bat --radio 192.168.1.50 --password 12345678
REM   phone_remote.bat                       (prompts for the password)
setlocal
set "ROOT=%~dp0"
where py >nul 2>nul
if %errorlevel%==0 (
    py -3 "%ROOT%tools\phone_remote.py" %*
) else (
    python "%ROOT%tools\phone_remote.py" %*
)
exit /b %errorlevel%
