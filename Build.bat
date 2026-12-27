@echo off
rem Builds the three app folders into "dist". Needs Windows 10 or 11 and an internet connection.
setlocal
cd /d "%~dp0"
set PYURL=https://github.com/astral-sh/python-build-standalone/releases/download/20260718/cpython-3.12.13%%2B20260718-x86_64-pc-windows-msvc-install_only_stripped.tar.gz
set PYSHA=0d422a1439ec308e03f47df551bc30f5994727c456e414b026d202bcda9b7c1c
if not exist build\cache mkdir build\cache
if exist build\cache\python\python.exe goto havepy
echo Getting a private copy of Python...
curl.exe -L --fail -o build\cache\python.tar.gz "%PYURL%"
if errorlevel 1 goto fail
set GOT=
for /f %%h in ('certutil -hashfile build\cache\python.tar.gz SHA256 ^| findstr /v /c:"hash" /c:"CertUtil"') do set GOT=%%h
if /i not "%GOT%"=="%PYSHA%" echo STOP: the Python download does not match its known fingerprint.& goto fail
tar.exe -xzf build\cache\python.tar.gz -C build\cache
if errorlevel 1 goto fail
:havepy
build\cache\python\python.exe -I -B build\build.py %*
if errorlevel 1 goto fail
echo.
echo Finished. To free space you can delete the build\cache folder.
exit /b 0
:fail
echo.
echo The build did not finish.
exit /b 1
