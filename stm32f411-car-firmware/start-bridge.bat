@echo off
rem ===========================================================================
rem  Start the car debug bridge. TCP 8080 for the car, web console on 8000.
rem
rem  Usage: just double-click this file.
rem  Autostart: Win+R, type shell:startup, put a shortcut of this file there.
rem
rem  What it does:
rem    1. kill a leftover bridge, or 8080 stays taken and the new one fails
rem    2. run pc_web.py, log appended to tools\web_debug.log
rem
rem  KEEP THIS FILE ASCII-ONLY, and keep the comment lines free of these chars:
rem  greater-than, less-than, pipe, ampersand, caret, percent, parentheses.
rem  Why: cmd.exe reads .bat files with the OEM codepage, so UTF-8 Chinese turns
rem  into garbage; and redirection chars are parsed even inside a rem line, so
rem  the line splits and cmd then runs the rest of it as commands.
rem  Chinese docs: see README.md in this folder.
rem ===========================================================================
setlocal
cd /d "%~dp0"

echo [bridge] cleaning up old bridge process on port 8080 ...
for /f "tokens=5" %%p in ('netstat -ano ^| findstr ":8080" ^| findstr "LISTENING"') do (
    echo [bridge]   killing PID=%%p
    taskkill /f /pid %%p >nul 2>&1
)

echo [bridge] starting pc_web.py ...
echo [bridge] web console : http://127.0.0.1:8000
echo [bridge] car connects to this PC, port 8080
echo.
python "%~dp0tools\pc_web.py"
if errorlevel 1 (
    echo.
    echo [bridge] *** FAILED to start. Is python on PATH? ***
    pause
)
endlocal
