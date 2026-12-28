@echo off
setlocal
call "%~dp0..\..\build.bat" -f src/demos/Makefile %*
exit /b %ERRORLEVEL%
