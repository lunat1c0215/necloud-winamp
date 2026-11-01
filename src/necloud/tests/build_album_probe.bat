@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++17 /MT /O2 /EHsc /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX album_probe.cpp ..\crypto.cpp ..\http_client.cpp ..\netease.cpp ..\util.cpp ..\session.cpp ..\..\common\cache_store.cpp ..\..\common\config.cpp ..\..\common\url_cache.cpp ..\..\third_party\cjson\cJSON.c /link /OUT:album_probe.exe bcrypt.lib winhttp.lib shell32.lib ole32.lib crypt32.lib
if errorlevel 1 exit /b 1
echo BUILD_OK
