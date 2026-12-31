@echo off
setlocal
set "arch=amd64"
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "arch=arm64"
if /i "%PROCESSOR_ARCHITEW6432%"=="ARM64" set "arch=arm64"
"%~dp0launchers\windows-%arch%.exe" %*
if errorlevel 1 pause
