@echo off
rem DXX-Reality setup: runs files\setup.ps1 with Windows PowerShell.
rem The script is plain text; open it in Notepad to see what it does.
setlocal
title DXX-Reality setup
cd /d "%~dp0"
if not exist "%~dp0files\setup.ps1" goto notextracted
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if not exist "%PS%" set "PS=powershell.exe"
"%PS%" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0files\setup.ps1" -FromLauncher %*
echo.
pause
exit /b

:notextracted
echo.
echo  DXX-Reality setup can't find its files.
echo.
echo  Please extract the whole zip first: right-click the zip, choose
echo  "Extract All...", then open the extracted folder and run Setup there.
echo.
pause
exit /b 1
