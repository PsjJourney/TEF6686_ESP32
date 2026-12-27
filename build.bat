@echo off
REM Convenience wrapper for tools/build.py on Windows.
REM Examples:
REM   build.bat                 build all environments
REM   build.bat dp666           build one environment
REM   build.bat attaky --upload --monitor
setlocal
set "ROOT=%~dp0"
where py >nul 2>nul
if %errorlevel%==0 (
    py -3 "%ROOT%tools\build.py" %*
) else (
    python "%ROOT%tools\build.py" %*
)
exit /b %errorlevel%
