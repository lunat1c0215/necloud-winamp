@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1
cl /nologo /LD /MT /O2 /EHsc /utf-8 gen_nesnap.cpp /link /OUT:gen_nesnap.dll user32.lib gdi32.lib
if errorlevel 1 exit /b 1
echo BUILD_OK
