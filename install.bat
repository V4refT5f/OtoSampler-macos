@echo off
setlocal EnableExtensions
cd /d "%~dp0"

rem Usage:  install.bat    copy the built VST3 (from the dist folder) to %CommonProgramFiles%\VST3
rem Run build.bat first. This script needs Administrator rights (right click, Run as administrator).

set "SRC=%~dp0dist\Oto Sampler.vst3"
set "DST=%CommonProgramFiles%\VST3\Oto Sampler.vst3"

if not exist "%SRC%" (
    echo "%SRC%" was not found. Run build.bat first.
    goto :fail
)

net session >nul 2>&1
if errorlevel 1 (
    echo Administrator rights are required to write to "%CommonProgramFiles%\VST3".
    echo Right click install.bat and choose "Run as administrator".
    goto :fail
)

if not exist "%CommonProgramFiles%\VST3" mkdir "%CommonProgramFiles%\VST3"
if exist "%DST%" rmdir /s /q "%DST%"
xcopy "%SRC%" "%DST%\" /E /I /Y /Q >nul
if errorlevel 1 goto :fail

echo Installed: %DST%
if not defined OTO_NO_PAUSE pause
exit /b 0

:fail
echo.
echo ===== Install failed =====
if not defined OTO_NO_PAUSE pause
exit /b 1
