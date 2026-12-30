@echo off
rem Builds the RAR tests with Visual Studio 2010's PC compiler: unpack_new.exe
rem and unpack_old.exe, dmc_unrar with rar30_fast.h and as it was before it
rem (build\old.c, which run_test.py takes from Git), and all.exe, the folder
rem games' RarUnpackAll. run_test.py calls this, then runs them.
setlocal
cd /d "%~dp0"
call "%ProgramFiles(x86)%\Microsoft Visual Studio 10.0\VC\vcvarsall.bat" x86 >nul
set FLAGS=/nologo /O2 /EHsc /W3 /wd4244 /wd4800 /wd4146 /wd4267 /D_CRT_SECURE_NO_WARNINGS /DNDEBUG
cl %FLAGS% /DDMC_UNRAR_SOURCE="\"../../dmc_unrar/dmc_unrar.c\"" /Fobuild\new.obj /Febuild\unpack_new.exe unpack.cpp
if errorlevel 1 exit /b 1
cl %FLAGS% /DDMC_UNRAR_SOURCE="\"build/old.c\"" /Fobuild\old.obj /Febuild\unpack_old.exe unpack.cpp
if errorlevel 1 exit /b 1
if not exist build\all mkdir build\all
cl %FLAGS% /I..\test_god\pc /I..\..\SSL /Fobuild\all\ /Febuild\all.exe all.cpp ..\..\src\RarUnpack.cpp ..\..\src\RarHeaders.cpp ^
    ..\..\src\GodConvert.cpp ..\..\SSL\hash\sha1.c ..\..\SSL\codec\dec32be.c ..\..\SSL\codec\enc32be.c
