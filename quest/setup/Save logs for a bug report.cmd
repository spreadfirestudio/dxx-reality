@echo off
rem DXX-Reality: gathers the game's logs from the headset into a zip on the
rem Desktop, for a bug report (files\setup.ps1 -SaveLogs).
setlocal
title DXX-Reality: save logs for a bug report
cd /d "%~dp0"
if not exist "%~dp0files\setup.ps1" goto notextracted
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if not exist "%PS%" set "PS=powershell.exe"
"%PS%" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0files\setup.ps1" -SaveLogs -FromLauncher %*
echo.
pause
exit /b

:notextracted
echo.
echo  This can't find setup's files.
echo.
echo  Please extract the whole zip first: right-click the zip, choose
echo  "Extract All...", then open the extracted folder and run this there.
echo.
pause
exit /b 1
