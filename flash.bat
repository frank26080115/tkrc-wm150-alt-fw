@echo off
setlocal
if not "%~2"=="" (
    echo Usage: flash.bat [application.bin] >&2
    exit /b 2
)

rem Resolve explicit images relative to the caller before changing directories.
set "IMAGE=%~f1"
pushd "%~dp0" || exit /b 1
if defined IMAGE goto :upload

call build.bat all
if errorlevel 1 goto :done
set "IMAGE=build\wm150.bin"

:upload
python -B "bootloader\py_tool\fw_update.py" "%IMAGE%"

:done
set "RESULT=%ERRORLEVEL%"
popd
exit /b %RESULT%
