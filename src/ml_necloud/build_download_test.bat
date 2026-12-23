@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++17 /MT /O2 /EHsc /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE download_test.cpp ..\necloud\crypto.cpp ..\necloud\http_client.cpp ..\necloud\session.cpp ..\necloud\id3.cpp ..\necloud\cover_cache.cpp ..\necloud\netease.cpp ..\necloud\util.cpp ..\common\cache_store.cpp ..\common\config.cpp ..\common\url_cache.cpp ..\third_party\cjson\cJSON.c /link /OUT:..\..\out\download_test.exe bcrypt.lib winhttp.lib shell32.lib ole32.lib crypt32.lib user32.lib advapi32.lib comctl32.lib gdi32.lib
if errorlevel 1 exit /b 1
..\..\out\download_test.exe "..\..\out\download-%RANDOM%" %*