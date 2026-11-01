@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
rc /nologo /fo gen_version.res gen_version.rc
if errorlevel 1 exit /b 1
cl /nologo /LD /std:c++17 /MT /O2 /EHsc /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX %NECLOUD_EXTRA_DEFINES% /I"..\third_party\webview2\build\native\include" gen_version.res gen_necloud.cpp cover_cache.cpp track_cache.cpp crypto.cpp http_client.cpp id3.cpp login_dialog.cpp netease.cpp server.cpp session.cpp util.cpp ..\common\cache_store.cpp ..\common\config.cpp ..\common\url_cache.cpp ..\third_party\cjson\cJSON.c /link /OUT:gen_necloud.dll ..\third_party\webview2\build\native\x86\WebView2LoaderStatic.lib bcrypt.lib winhttp.lib ws2_32.lib shell32.lib ole32.lib oleaut32.lib user32.lib gdi32.lib shlwapi.lib advapi32.lib crypt32.lib version.lib
if errorlevel 1 exit /b 1
echo BUILD_OK
