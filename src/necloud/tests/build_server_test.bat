@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++17 /MT /O2 /EHsc /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX server_test.cpp ..\crypto.cpp ..\http_client.cpp ..\id3.cpp ..\netease.cpp ..\server.cpp ..\util.cpp ..\..\common\cache_store.cpp ..\..\common\config.cpp ..\..\common\url_cache.cpp ..\..\third_party\cjson\cJSON.c /link /OUT:server_test.exe bcrypt.lib winhttp.lib ws2_32.lib shell32.lib ole32.lib
if errorlevel 1 exit /b 1
echo BUILD_OK
