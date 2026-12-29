@echo off
setlocal
pushd "%~dp0" || exit /b 1

rem Rebuild both images. Use the same application for SWD and USB updates.
call bootloader\make_all.bat -B -j4 BUILD_DIR=build all
if errorlevel 1 goto :failed
call build.bat -B -j4 BUILD_DIR=build release-app
if errorlevel 1 goto :failed
python -B tools\binary_fw_file_merge.py -b bootloader\build\hid_bootloader.bin -a build\wm150-release.bin -o build\fw-wm150-bootld-and-app.hex
if errorlevel 1 goto :failed

if not exist "release\" mkdir "release"
if errorlevel 1 goto :failed
copy /b /y "build\fw-wm150-bootld-and-app.hex" "release\fw-wm150-bootld-and-app.hex" >nul || goto :failed
copy /b /y "build\wm150-release.bin" "release\fw-wm150-app.bin" >nul || goto :failed
copy /b /y "release\fw-wm150-app.bin" "release\app.upg" >nul || goto :failed
copy /b /y "bootloader\py_tool\fw_update.py" "release\fw_update.py" >nul || goto :failed
copy /b /y "tools\usb_stream_rx.py" "release\usb_stream_rx.py" >nul || goto :failed
echo Release written to "%CD%\release"
echo Original ToolkitRC loader compatibility has not been verified on hardware.
popd
exit /b 0

:failed
echo Release generation failed. Check the errors above. >&2
popd
exit /b 1
