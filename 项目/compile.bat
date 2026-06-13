@echo off
chcp 65001 >nul 2>&1
call "D:\develop\VS_BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x64 >nul 2>&1
cd /d "%~dp0"
cl /utf-8 /W4 /O2 /Fe:dnsrelay.exe dnsrelay.c ws2_32.lib /link
if %errorlevel% equ 0 (
    echo BUILD SUCCESS
) else (
    echo BUILD FAILED
)
