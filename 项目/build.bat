@echo off
call "D:\develop\VS_BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x64 >nul 2>&1
cd /d "%~dp0"
cl /utf-8 /W4 /O2 /Fe:dnsrelay.exe dnsrelay.c ws2_32.lib /link
if %errorlevel% equ 0 (
    echo.
    echo BUILD SUCCESS
) else (
    echo.
    echo BUILD FAILED
)
