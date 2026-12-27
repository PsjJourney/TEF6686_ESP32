@echo off
REM Flash TEF6686_ESP32 firmware: build (if needed), verify size, then upload.
REM Usage:
REM   flash.bat                       build + flash dp666 (auto-detect COM port)
REM   flash.bat COM3                  build + flash dp666 to COM3
REM   flash.bat attaky                build + flash attaky
REM   flash.bat attaky COM5 -m        build + flash + open serial monitor
REM   flash.bat --upload-only COM3    flash the existing firmware.bin, no rebuild
setlocal
set "ROOT=%~dp0"
set "FIRST=%~1"
set "TARGET=dp666"
if not "%FIRST%"=="" (
    if /I not "%FIRST:~0,3%"=="COM" (
        if not "%FIRST:~0,5%"=="/dev/" (
            if not "%FIRST:~0,1%"=="-" set "TARGET=%FIRST%"
        )
    )
)
where py >nul 2>nul
if %errorlevel%==0 (
    py -3 "%ROOT%tools\build.py" %TARGET% %* --upload
) else (
    python "%ROOT%tools\build.py" %TARGET% %* --upload
)
exit /b %errorlevel%
