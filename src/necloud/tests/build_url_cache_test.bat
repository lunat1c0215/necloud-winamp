@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++17 /MT /O2 /EHsc /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX url_cache_test.cpp ..\..\common\url_cache.cpp /link /OUT:url_cache_test.exe
if errorlevel 1 exit /b 1
echo BUILD_OK
