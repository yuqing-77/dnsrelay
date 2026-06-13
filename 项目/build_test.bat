@echo off
call "D:\develop\VS_BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x64 >nul 2>&1
cd /d "%~dp0"
cl.exe /utf-8 /W4 /O2 /Fe:test_dns.exe test_dns.c ws2_32.lib /link
