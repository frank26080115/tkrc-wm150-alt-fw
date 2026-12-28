@echo off
setlocal
call "%~dp0build.bat" all
if errorlevel 1 exit /b %ERRORLEVEL%
python -B "%~dp0..\..\bootloader\py_tool\fw_update.py" "%~dp0..\..\build\demos\wm150-demo.bin" %*
exit /b %ERRORLEVEL%
