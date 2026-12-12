@echo off
rem Morpheus menu for Windows: double-click this file, or drag a ROM zip onto it.
rem The first start downloads Python from python.org into the folder _tools. Nothing is installed in Windows.
setlocal
title Morpheus
cd /d "%~dp0"
if not exist morpheus_menu.py goto notextracted
if exist "_tools\python\python.exe" goto run
echo First use: downloading Python from python.org (about 11 MB) ...
powershell -NoProfile -Command "$ErrorActionPreference='Stop'; $ProgressPreference='SilentlyContinue'; [Net.ServicePointManager]::SecurityProtocol='Tls12'; New-Item -ItemType Directory -Force _tools | Out-Null; Invoke-WebRequest -UseBasicParsing 'https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip' -OutFile '_tools\python.zip'; if ((Get-FileHash '_tools\python.zip' -Algorithm SHA256).Hash -ne '4ACBED6DD1C744B0376E3B1CF57CE906F9DC9E95E68824584C8099A63025A3C3') { throw 'wrong checksum' }; if (Test-Path '_tools\python.new') { Remove-Item -Recurse -Force '_tools\python.new' }; Expand-Archive '_tools\python.zip' '_tools\python.new'; Rename-Item '_tools\python.new' 'python'; Remove-Item '_tools\python.zip'"
if errorlevel 1 goto nopython
:run
"_tools\python\python.exe" morpheus_menu.py %*
echo.
pause
exit /b
:nopython
echo.
echo Python could not be downloaded. Check the internet connection and start this file again.
pause
exit /b 1
:notextracted
echo Extract the whole zip into a folder first, then start this file from there.
pause
exit /b 1
