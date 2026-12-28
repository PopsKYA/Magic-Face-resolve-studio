@echo off
setlocal
title Remove Resolve effects
set "SELF=%~f0"
net session >nul 2>&1
if errorlevel 1 (
  echo Windows will ask for permission to remove the effects.
  powershell -NoProfile -Command "Start-Process -FilePath $env:SELF -Verb RunAs"
  exit /b
)
set "BUNDLE=%CommonProgramFiles%\OFX\Plugins\Companion.ofx.bundle"
set "VBUNDLE=%CommonProgramFiles%\VST3\Voice Isolator.vst3"
if exist "%BUNDLE%" rmdir /s /q "%BUNDLE%"
if exist "%VBUNDLE%" rmdir /s /q "%VBUNDLE%"
set "LEFT="
if exist "%BUNDLE%" set "LEFT=1"
if exist "%VBUNDLE%" set "LEFT=1"
if defined LEFT (
  echo.
  echo  An effect file is in use. Close DaVinci Resolve, then run this again.
) else (
  echo.
  echo  Removed. The three apps are untouched.
)
echo.
pause
