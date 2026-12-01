@echo off
rem Full build of this project: the web version (web\ -> web\dist) and the native version (native\ -> native\build).
rem   build.bat          build both
rem   build.bat test     build, then run the web and native tests
rem   build.bat web      build only the web version
rem   build.bat native   build only the native version
rem Install the tools first with setup.bat (Node.js, Zig 0.14.1 and the ZIG environment variable).
rem Keep this file pure ASCII: cmd misreads UTF-8 batch files and runs fragments of lines.
setlocal EnableExtensions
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
if not defined KNOWN (echo Unknown argument: %~1 & goto usage)
shift
goto args
:args_done

if not defined DO_WEB goto native

rem ---------------------------------------------------------------- web
echo ===== Web version (web\) =====
where npm >nul 2>nul || (echo Node.js was not found. Run setup.bat first. & goto fail)
pushd web
if not exist node_modules (
    call npm ci --no-audit --no-fund
    if errorlevel 1 (popd & goto fail)
)
rem The version is 0.<commit count>, the same as on GitHub Pages
for /f %%c in ('git rev-list --count HEAD 2^>nul') do set "VITE_APP_VERSION=0.%%c"
call npm run build
if errorlevel 1 (popd & goto fail)
if defined DO_TEST (
    call npm test
    if errorlevel 1 (popd & goto fail)
)
popd
echo Web version built into web\dist\

:native
if not defined DO_NATIVE goto done

rem ---------------------------------------------------------------- native
echo ===== Native version (native\) =====
if not defined ZIG (
    where zig >nul 2>nul || (echo Zig was not found. Run setup.bat first, or set the ZIG environment variable. & goto fail)
)
rem The build fails while asm86-native.exe is running, because the exe cannot be replaced
powershell -NoProfile -ExecutionPolicy Bypass -File native\build.ps1
if errorlevel 1 goto fail
if defined DO_TEST (
    native\build\native-tests.exe || goto fail
    native\build\image-tests.exe || goto fail
)
echo Native version built into native\build\

:done
echo.
echo Build finished.
call :maybe_pause
exit /b 0

:usage
echo Usage: build.bat [test] [web ^| native]
:fail
echo.
echo Build failed, see the errors above.
call :maybe_pause
exit /b 1

rem Pause when started by double-click so the window stays open; not when run from a command line
:maybe_pause
echo %cmdcmdline% | find /i "%SELF%" >nul && pause
exit /b 0
