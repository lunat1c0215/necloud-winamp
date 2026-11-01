@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++17 /MT /O2 /EHsc /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX cover_cache_test.cpp ..\cover_cache.cpp ..\http_client.cpp ..\util.cpp ..\..\common\cache_store.cpp ..\..\common\config.cpp /link /OUT:cover_cache_test.exe winhttp.lib shell32.lib ole32.lib
if errorlevel 1 exit /b 1
echo BUILD_OK
