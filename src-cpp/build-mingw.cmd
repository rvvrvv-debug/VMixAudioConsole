@echo off
rem Сборка VMixAudioConsole портативным MinGW-w64 (C:\Tools\w64devkit)
setlocal DisableDelayedExpansion
chcp 65001 >nul

set "ROOT=%~dp0"
set "GPP="
set "STRIP="
if exist "C:\Tools\w64devkit\bin\g++.exe" (
    set "GPP=C:\Tools\w64devkit\bin\g++.exe"
    set "STRIP=C:\Tools\w64devkit\bin\strip.exe"
) else (
    for %%g in (g++.exe) do if exist "%%~$PATH:g" set "GPP=%%~$PATH:g"
    for %%s in (strip.exe) do if exist "%%~$PATH:s" set "STRIP=%%~$PATH:s"
)
if not defined GPP (
    echo [ОШИБКА] не найден g++ ^(установите w64devkit в C:\Tools\w64devkit или добавьте MinGW в PATH^)
    exit /b 1
)

set "OUT=%ROOT%..\dist"
if not exist "%OUT%" mkdir "%OUT%"
set "TMP=%ROOT%..\.tmp"
set "TEMP=%TMP%"
if not exist "%TMP%" mkdir "%TMP%"

echo Сборка VMixAudioConsole (MinGW) ...
"%GPP%" -municode -mwindows -O2 -s -std=c++20 -DUNICODE -D_UNICODE ^
    "%ROOT%main.cpp" "%ROOT%vmix.cpp" "%ROOT%config.cpp" "%ROOT%log.cpp" "%ROOT%state.cpp" "%ROOT%loc.cpp" ^
    -o "%OUT%\VMixAudioConsole.exe" ^
    -ld2d1 -ldwrite -lwinhttp -lws2_32 -lole32 -lgdi32 -luser32 -lshell32 -ldwmapi || (echo [ОШИБКА] сборка & exit /b 1)

if exist "%STRIP%" "%STRIP%" "%OUT%\VMixAudioConsole.exe" 2>nul
for %%f in ("%OUT%\VMixAudioConsole.exe") do echo Готово: %%f  ^(%%~zf байт^)
