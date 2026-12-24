@echo off
rem DXX-Reality: copies the screenshots taken in the game from the headset
rem to the Pictures folder (files\setup.ps1 -CopyScreenshots).
setlocal
title DXX-Reality: copy screenshots from the headset
cd /d "%~dp0"
if not exist "%~dp0files\setup.ps1" goto notextracted
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if not exist "%PS%" set "PS=powershell.exe"
"%PS%" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0files\setup.ps1" -CopyScreenshots -FromLauncher %*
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
