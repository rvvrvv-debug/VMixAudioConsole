@echo off
rem Сборка демо-симулятора VMixAudioConsole (C++ / Win32, MSVC, без vMix и сети)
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

if not exist "%OUT%\obj-demo" mkdir "%OUT%\obj-demo"

echo Сборка VMixAudioConsole Demo ...
cl /nologo /std:c++20 /O2 /EHsc /MT /W3 /utf-8 /DUNICODE /D_UNICODE /DDEMO_BUILD ^
   /Fo"%OUT%\obj-demo\\" /Fe"%OUT%\VMixAudioConsole-Demo.exe" ^
   "%ROOT%main.cpp" "%ROOT%vmix_demo.cpp" "%ROOT%config.cpp" "%ROOT%log.cpp" "%ROOT%state.cpp" "%ROOT%loc.cpp" ^
   /link /SUBSYSTEM:WINDOWS /ENTRY:wWinMainCRTStartup ^
   user32.lib gdi32.lib shell32.lib ole32.lib winhttp.lib ws2_32.lib d2d1.lib dwrite.lib dwmapi.lib || (echo [ОШИБКА] сборка & exit /b 1)

echo.
echo Готово: %OUT%\VMixAudioConsole-Demo.exe
for %%f in ("%OUT%\VMixAudioConsole-Demo.exe") do echo Размер: %%~zf байт