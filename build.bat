@echo off
rem 完整编译本项目：网页版（web\ → web\dist）和原生版（native\ → native\build）。
rem   build.bat          编译两者
rem   build.bat test     编译后再跑网页版和原生版的测试
rem   build.bat web      只编译网页版
rem   build.bat native   只编译原生版
rem 开发工具用 setup.bat 安装（Node.js、Zig 0.14.1，ZIG 环境变量）。
setlocal EnableExtensions
chcp 65001 >nul
set "SELF=%~f0"
cd /d "%~dp0"

set "DO_WEB=1"
set "DO_NATIVE=1"
set "DO_TEST="
:args
if "%~1"=="" goto args_done
set "KNOWN="
if /i "%~1"=="test"   set "DO_TEST=1" & set "KNOWN=1"
if /i "%~1"=="web"    set "DO_NATIVE=" & set "KNOWN=1"
if /i "%~1"=="native" set "DO_WEB=" & set "KNOWN=1"
if not defined KNOWN (echo 未知参数：%~1 & goto usage)
shift
goto args
:args_done

if not defined DO_WEB goto native

rem ---------------------------------------------------------------- 网页版
echo ===== 网页版（web\） =====
where npm >nul 2>nul || (echo 没有找到 Node.js，请先运行 setup.bat & goto fail)
pushd web
if not exist node_modules (
    call npm ci --no-audit --no-fund
    if errorlevel 1 (popd & goto fail)
)
rem 版本号和 GitHub Pages 一样是 0.<提交次数>
for /f %%c in ('git rev-list --count HEAD 2^>nul') do set "VITE_APP_VERSION=0.%%c"
call npm run build
if errorlevel 1 (popd & goto fail)
if defined DO_TEST (
    call npm test
    if errorlevel 1 (popd & goto fail)
)
popd
echo 网页版已编译到 web\dist\

:native
if not defined DO_NATIVE goto done

rem ---------------------------------------------------------------- 原生版
echo ===== 原生版（native\） =====
if not defined ZIG (
    where zig >nul 2>nul || (echo 没有找到 Zig：请先运行 setup.bat，或设置环境变量 ZIG & goto fail)
)
rem asm86-native.exe 正在运行时无法覆盖，构建会失败，请先关闭它
powershell -NoProfile -ExecutionPolicy Bypass -File native\build.ps1
if errorlevel 1 goto fail
if defined DO_TEST (
    native\build\native-tests.exe || goto fail
    native\build\image-tests.exe || goto fail
)
echo 原生版已编译到 native\build\

:done
echo.
echo 编译完成。
call :maybe_pause
exit /b 0

:usage
echo 用法：build.bat [test] [web ^| native]
:fail
echo.
echo 编译失败，请看上面的错误信息。
call :maybe_pause
exit /b 1

rem 双击运行时停一下，让窗口不马上关闭；在命令行里运行时不停
:maybe_pause
echo %cmdcmdline% | find /i "%SELF%" >nul && pause
exit /b 0
