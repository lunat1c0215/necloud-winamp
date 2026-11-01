@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++17 /MT /O2 /EHsc /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX log_selftest.cpp ..\src\necloud\util.cpp /link /OUT:log_selftest.exe shell32.lib ole32.lib
if errorlevel 1 exit /b 1
echo BUILD_OK
