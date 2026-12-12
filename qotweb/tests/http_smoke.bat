@echo off
rem ===========================================================================
rem qotweb HTTP smoke orchestrator (qotc only, no Python)
rem   1. switch to repository root
rem   2. refuse to run when the port is taken (LISTENING only)
rem   3. wipe the sample session store so counter assertions start at 1
rem   4. start the qotc server in background (its output goes to a log file, so
rem      the client's own stdout ends with its OK line)
rem   5. run the qotc client, then wait until the server exits on its duration
rem   6. on client failure, dump the server log for diagnosis
rem ===========================================================================
setlocal
chcp 65001 >nul

cd /d "%~dp0..\.."
if errorlevel 1 (
    echo FAIL: cannot enter repository root from %~dp0
    exit /b 1
)

set "PORT=18765"
if not "%QOTWEB_SMOKE_PORT%"=="" set "PORT=%QOTWEB_SMOKE_PORT%"

rem --- port conflict check (TIME_WAIT is harmless, only LISTENING blocks us) ---
netstat -ano | findstr ":%PORT%" | findstr /I "LISTENING" >nul
if not errorlevel 1 (
    echo FAIL: port %PORT% is already in use. Set QOTWEB_SMOKE_PORT to another port.
    exit /b 1
)

rem --- fresh session store (counter assertions assume an empty store) ---
if exist "qotweb\examples\hello\data\sessions" rmdir /s /q "qotweb\examples\hello\data\sessions"

set "SRVLOG=qotweb\tests\.srv_smoke.log"
if exist "%SRVLOG%" del /q "%SRVLOG%"

set "QOTWEB_PORT=%PORT%"
set "QOTWEB_DURATION_MS=6000"
set "QOTWEB_SMOKE_PORT=%PORT%"

rem --- start the sample server in background; stdout/stderr goes to SRVLOG ---
start /b "" "qotc\qotc.exe" run "qotweb\examples\hello\main.qot" > "%SRVLOG%" 2>&1

rem --- run the QOT client (its stdout is the authoritative result) ---
"qotc\qotc.exe" run "qotweb\tests\http_smoke.qot"
set "RC=%ERRORLEVEL%"

rem --- wait until the server closes its listening port (max ~15s) ---
set "LEFT=15"
:wait_loop
if "%LEFT%"=="0" goto wait_done
netstat -ano | findstr ":%PORT%" | findstr /I "LISTENING" >nul
if errorlevel 1 goto wait_done
ping -n 2 127.0.0.1 >nul
set /a LEFT=LEFT-1
goto wait_loop
:wait_done

rem --- give the server a moment to flush its summary, then clean up ---
ping -n 2 127.0.0.1 >nul

if not "%RC%"=="0" (
    echo.
    echo --- server log ---
    if exist "%SRVLOG%" type "%SRVLOG%"
    echo --- end server log ---
)

if exist "%SRVLOG%" del /q "%SRVLOG%" 2>nul
if exist "qotweb\examples\hello\data\sessions" rmdir /s /q "qotweb\examples\hello\data\sessions" 2>nul

exit /b %RC%
