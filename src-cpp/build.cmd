@echo off
rem Сборка VMixAudioConsole (C++ / Win32, MSVC)
rem   build.cmd          — релиз
rem   build.cmd diag     — с отладочными журналами (dev=1 в ini)
setlocal DisableDelayedExpansion
chcp 65001 >nul

set "ROOT=%~dp0"
set "OUT=%ROOT%..\dist"
if not exist "%OUT%" mkdir "%OUT%"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [ОШИБКА] не найден vswhere.exe. Установите Visual Studio с рабочей нагрузкой C++.
    exit /b 1
)
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH (
    echo [ОШИБКА] не найдены средства сборки C++ ^(MSVC^).
    exit /b 1
)
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul || (echo [ОШИБКА] vcvars64 не запустился & exit /b 1)

if not exist "%OUT%\obj" mkdir "%OUT%\obj"

echo Сборка VMixAudioConsole ...
cl /nologo /std:c++20 /O2 /EHsc /MT /W3 /utf-8 /DUNICODE /D_UNICODE ^
   /Fo"%OUT%\obj\\" /Fe"%OUT%\VMixAudioConsole.exe" ^
   "%ROOT%main.cpp" "%ROOT%vmix.cpp" "%ROOT%config.cpp" "%ROOT%log.cpp" "%ROOT%state.cpp" "%ROOT%loc.cpp" ^
   /link /SUBSYSTEM:WINDOWS /ENTRY:wWinMainCRTStartup ^
   user32.lib gdi32.lib shell32.lib ole32.lib winhttp.lib ws2_32.lib d2d1.lib dwrite.lib dwmapi.lib || (echo [ОШИБКА] сборка & exit /b 1)

echo.
echo Готово: %OUT%\VMixAudioConsole.exe
for %%f in ("%OUT%\VMixAudioConsole.exe") do echo Размер: %%~zf байт
