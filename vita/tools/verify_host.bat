@echo off
rem Host-side verification helpers for YMVita (not part of the VPK build).
rem Requires Visual Studio 2022 Community (cl.exe). Adjust the path if needed.
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0.."
if not exist build mkdir build

echo === building config test ===
cl /nologo /std:c11 /W3 /D_CRT_SECURE_NO_WARNINGS /I tools\hostshim /I src /Fo:build\ /Fe:build\test_config.exe tools\test_config.c src\config.c
if errorlevel 1 goto :fail

echo === building UI preview ===
cl /nologo /std:c11 /W3 /I src /Fo:build\ /Fe:build\preview.exe tools\preview.c src\render.c src\ui.c
if errorlevel 1 goto :fail

echo === running config test ===
build\test_config.exe
if errorlevel 1 goto :fail

echo === rendering UI frames ===
build\preview.exe build

echo === converting to PNG + achromatic checks ===
python tools\preview.py
if errorlevel 1 goto :fail

echo === ALL HOST CHECKS PASSED ===
exit /b 0

:fail
echo === HOST CHECK FAILED ===
exit /b 1
