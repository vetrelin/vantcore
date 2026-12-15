@echo off
cd /d "%~dp0"
mingw32-make run
if errorlevel 1 pause
