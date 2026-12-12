@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
rc /nologo /fo settings_prefs.res settings_prefs.rc
if errorlevel 1 exit /b 1
rc /nologo /fo ml_version.res ml_version.rc
if errorlevel 1 exit /b 1

cl /nologo /LD /std:c++17 /MT /O2 /EHsc /utf-8 /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX %NECLOUD_EXTRA_DEFINES% /I"..\..\re\winamp_sdk_baytuch\Wasabi" ml_version.res ml_necloud.cpp settings_dialog.cpp album_art_provider.cpp lyric_window.cpp settings_prefs.res ..\common\cache_store.cpp ..\common\config.cpp ..\common\url_cache.cpp ..\necloud\cover_cache.cpp ..\necloud\http_client.cpp ..\necloud\util.cpp ..\third_party\cjson\cJSON.c /link /OUT:ml_necloud.dll winhttp.lib user32.lib shell32.lib ole32.lib comctl32.lib gdi32.lib gdiplus.lib shlwapi.lib
if errorlevel 1 exit /b 1
echo BUILD_OK
