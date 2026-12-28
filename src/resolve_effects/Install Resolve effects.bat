@echo off
setlocal
title Install Resolve effects
rem Puts the Magic Face and Capt Captions effects where DaVinci Resolve looks for Open FX plugins,
rem and the Voice Isolator effect where it looks for VST3 audio plugins, and tells them where the
rem three app folders are. Run it again if you move the folders.

set "SELF=%~f0"
net session >nul 2>&1
if errorlevel 1 (
  echo Windows will ask for permission to install the effects.
  powershell -NoProfile -Command "Start-Process -FilePath $env:SELF -Verb RunAs"
  exit /b
)

set "HERE=%~dp0"
for %%I in ("%HERE%..") do set "ROOT=%%~fI"
set "DEST=%CommonProgramFiles%\OFX\Plugins\Companion.ofx.bundle\Contents\Win64"
set "VDEST=%CommonProgramFiles%\VST3\Voice Isolator.vst3\Contents\x86_64-win"

if not exist "%ROOT%\Magic Face\app\fx_server.py" goto :missing
if not exist "%ROOT%\Capt Captions\app\fx_server.py" goto :missing
if not exist "%ROOT%\Voice Isolator\app\fx_server.py" goto :missing
if not exist "%HERE%Companion.ofx" goto :missing
if not exist "%HERE%Voice Isolator.vst3" goto :missing

if not exist "%DEST%" mkdir "%DEST%"
fc /b "%HERE%Companion.ofx" "%DEST%\Companion.ofx" >nul 2>&1
if errorlevel 1 (
  copy /y "%HERE%Companion.ofx" "%DEST%\Companion.ofx" >nul
  if errorlevel 1 goto :locked
)
powershell -NoProfile -Command "[IO.File]::WriteAllLines($env:DEST + '\engines.txt', @(($env:ROOT + '\Magic Face'), ($env:ROOT + '\Capt Captions')))"
if errorlevel 1 goto :failed

if not exist "%VDEST%" mkdir "%VDEST%"
fc /b "%HERE%Voice Isolator.vst3" "%VDEST%\Voice Isolator.vst3" >nul 2>&1
if errorlevel 1 (
  copy /y "%HERE%Voice Isolator.vst3" "%VDEST%\Voice Isolator.vst3" >nul
  if errorlevel 1 goto :locked
)
powershell -NoProfile -Command "[IO.File]::WriteAllLines($env:VDEST + '\engines.txt', @(($env:ROOT + '\Voice Isolator')))"
if errorlevel 1 goto :failed

echo.
echo  Installed.
echo.
echo  Close DaVinci Resolve if it is open, then start it again.
echo.
echo  Picture effects, in the Effects panel under Open FX ^> Companion Apps:
echo      Magic Face       Capt Captions
echo  Sound effect, in the Effects panel under Audio FX ^> VST Effects:
echo      Voice Isolator
echo.
pause
exit /b 0

:missing
echo.
echo  Some files are missing. This folder must sit next to the three app folders,
echo  like this:
echo      Magic Face\    Voice Isolator\    Capt Captions\    Resolve Effects\
echo.
pause
exit /b 1

:locked
echo.
echo  The effect file is in use. Close DaVinci Resolve, then run this again.
echo.
pause
exit /b 1

:failed
echo.
echo  The install did not finish. Close DaVinci Resolve, then run this again.
echo.
pause
exit /b 1
