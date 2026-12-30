@echo off
rem Builds test_god.exe with Visual Studio 2010's PC compiler and runs it in
rem the folder given: on discs of its own making, or the images named after it.
rem
rem   build_and_run.bat C:\somewhere\work
rem   build_and_run.bat C:\somewhere\work "C:\somewhere\A Game.iso"
setlocal
cd /d "%~dp0"
call "%ProgramFiles(x86)%\Microsoft Visual Studio 10.0\VC\vcvarsall.bat" x86 >nul
if not exist build mkdir build
cl /nologo /O2 /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS /Ipc /I..\..\SSL /I..\..\src /Fobuild\ /Febuild\test_god.exe ^
    test_god.cpp ..\..\src\GodConvert.cpp ..\..\SSL\hash\sha1.c ..\..\SSL\codec\dec32be.c ..\..\SSL\codec\enc32be.c
if errorlevel 1 exit /b 1
if "%~1"=="" (build\test_god.exe) else (build\test_god.exe %*)
