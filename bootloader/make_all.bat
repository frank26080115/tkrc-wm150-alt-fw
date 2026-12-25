@echo off
setlocal
pushd "%~dp0" || exit /b 1

if not defined STM32CUBEIDE_DIR set "STM32CUBEIDE_DIR=C:\ST\STM32CubeIDE_1.14.1\STM32CubeIDE"
where /q arm-none-eabi-gcc.exe || call :find_tool gnu-tools-for-stm32 arm-none-eabi-gcc
where /q make.exe || call :find_tool make make

make.exe %*
set "result=%ERRORLEVEL%"
popd
exit /b %result%

:find_tool
for /d %%D in ("%STM32CUBEIDE_DIR%\plugins\com.st.stm32cube.ide.mcu.externaltools.%~1.*") do (
    if exist "%%~fD\tools\bin\%~2.exe" (
        set "PATH=%%~fD\tools\bin;%PATH%"
        exit /b 0
    )
)
exit /b 1
