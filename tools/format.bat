@echo off
setlocal
rem Format application and demo C sources. Use --check to report changes only.
set "flags=-i"
if /i "%~1"=="--check" (
    set "flags=--dry-run --Werror"
) else if not "%~1"=="" (
    echo Usage: %~nx0 [--check] >&2
    exit /b 2
)
where /q clang-format.exe || (
    echo Add clang-format.exe to PATH. >&2
    exit /b 1
)
pushd "%~dp0.." || exit /b 1
if not exist ".clang-format" (
    echo Missing .clang-format. Refusing to format with default comment rules. >&2
    popd
    exit /b 1
)
set "result=0"
for %%R in (src inc) do (
    for %%F in (%%R\*.c %%R\*.h) do call :format "%%F"
    rem Skip generated font and splash assets.
    for /d %%D in (%%R\*) do if /i not "%%~nxD"=="data" (
        call :tree "%%D"
    )
)
popd
exit /b %result%

:tree
for /r "%~1" %%F in (*.c *.h) do call :format "%%F"
exit /b 0

:format
clang-format.exe --style=file:.clang-format %flags% "%~1" || set "result=1"
exit /b 0
