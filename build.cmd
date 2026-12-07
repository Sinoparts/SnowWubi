@echo off
setlocal
cd /d "%~dp0" || exit /b 1
rem 雪翼五笔 v1.3 · 自研 TSF 输入法 一键构建
rem 依赖：D:\toolchain\mingw64（便携版 MinGW-w64 16.2，无需安装 VS）
rem 拼音词库由 tools\build_pinyin_table.py 预生成并提交，构建不依赖 Python。

set "MINGW=D:\toolchain\mingw64\bin"
if not exist "%MINGW%\g++.exe" (
    echo [错误] 找不到编译器：%MINGW%\g++.exe
    exit /b 2
)
set "PATH=%MINGW%;%PATH%"
rem MinGW 的汇编器打不开中文路径下的临时文件，必须换到纯 ASCII 目录
set "TMPDIR=D:\tmp\gcc"
set "TMP=D:\tmp\gcc"
set "TEMP=D:\tmp\gcc"
if not exist "%TMPDIR%" mkdir "%TMPDIR%"
if not exist "build" mkdir "build"

if not exist "assets\snowpinyin.lex" (
    echo [错误] 缺少拼音词库 assets\snowpinyin.lex
    echo         请先运行：python tools\build_pinyin_table.py
    exit /b 11
)

rem 状态栏正在运行时会锁住 exe，先停掉（构建完由 deploy.py 重新拉起）
taskkill /IM SnowWubiBar.exe /F >nul 2>&1

set CXXFLAGS=-std=c++17 -O2 -Wall -Wextra -DUNICODE -D_UNICODE -Icommon -Iengine -Itsf -Istatusbar -static
set CORE=common\snow_config.cpp engine\snow_lex.cpp engine\snow_user.cpp engine\snow_engine.cpp engine\snow_pinyin.cpp
set SRCS=%CORE%
set TSFSRCS=tsf\snow_candwin.cpp tsf\snow_tsf.cpp

echo [1/7] 编译引擎测试 ...
g++ %CXXFLAGS% -municode %SRCS% tests\engine_test.cpp -o build\engine_test.exe || exit /b 3

rem 开发期若注册过 build 目录下的 DLL，会被各进程映射而锁住，先改名腾位
if exist build\SnowWubiTSF.dll (
    del /f /q build\SnowWubiTSF.dll.prev >nul 2>&1
    move /Y build\SnowWubiTSF.dll build\SnowWubiTSF.dll.prev >nul 2>&1
)
echo [2/7] 编译 TSF 输入法 DLL ...
windres -I tsf tsf\snow_tsf.rc -O coff -o build\tsf.res || exit /b 41
g++ %CXXFLAGS% -shared %TSFSRCS% %SRCS% build\tsf.res tsf\snow_tsf.def ^
    -o build\SnowWubiTSF.dll -lole32 -loleaut32 -luuid -lgdi32 -luser32 -ladvapi32 -lshell32 || exit /b 4
del /f /q build\SnowWubiTSF.dll.prev >nul 2>&1

echo [3/7] 编译注册器 ...
g++ %CXXFLAGS% -municode tools\snowreg.cpp -o build\snowreg.exe || exit /b 5

echo [4/7] 编译测试台 ...
g++ %CXXFLAGS% -municode tests\harness.cpp -o build\harness.exe -lgdi32 -luser32 -lole32 -luuid || exit /b 6

echo [5/7] 编译状态栏（含词库/快捷键管理窗口）...
windres -I statusbar statusbar\snowbar.rc -O coff -o build\bar.res || exit /b 51
g++ %CXXFLAGS% -municode -mwindows common\snow_config.cpp engine\snow_user.cpp ^
    engine\snow_lex.cpp statusbar\snowdict.cpp statusbar\snowbar.cpp build\bar.res ^
    -o build\SnowWubiBar.exe ^
    -lgdi32 -luser32 -lshell32 -lcomdlg32 || exit /b 7

echo [测试] 运行引擎单元测试 ...
build\engine_test.exe "%~dp0assets\snowwubi.lex" "%~dp0assets\snowpinyin.lex" "%~dp0build\test_user.dict.tsv" || exit /b 8

echo [6/7] 打包安装器（资源内嵌，单文件分发）...
windres -I installer installer\setup.rc -O coff -o build\setup.res || exit /b 9
g++ %CXXFLAGS% -municode -mwindows installer\setup.cpp build\setup.res ^
    -o build\SnowWubiSetup.exe -lole32 -luuid -lshell32 -lcomctl32 -ladvapi32 ^
    -lgdi32 -luser32 || exit /b 10

echo [7/7] 完成
echo.
echo 构建产物：
dir /b build\*.exe build\*.dll
