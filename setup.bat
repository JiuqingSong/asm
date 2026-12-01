@echo off
rem Installs the development tools for this project (run once after cloning; running it again is harmless):
rem   Git, Node.js 22 or later (web version), Zig 0.14.1 (C/C++ compiler for the native version and SoftFloat),
rem   then installs the npm packages in web\. Git and Node.js come from winget; Zig is the official zip,
rem   checked against its SHA256, unpacked to %LOCALAPPDATA%\Programs\zig, and the user environment
rem   variable ZIG points to it (native\build.ps1 and npm run build:softfloat use it).
rem Keep this file pure ASCII: cmd misreads UTF-8 batch files and runs fragments of lines.
setlocal EnableExtensions
set "SELF=%~f0"
cd /d "%~dp0"

set "ZIG_VERSION=0.14.1"
set "ZIG_URL=https://ziglang.org/download/0.14.1/zig-x86_64-windows-0.14.1.zip"
set "ZIG_SHA256=554f5378228923ffd558eac35e21af020c73789d87afeabf4bfd16f2e6feed2c"
set "ZIG_HOME=%LOCALAPPDATA%\Programs\zig\zig-x86_64-windows-%ZIG_VERSION%"

rem ---------------------------------------------------------------- Git
echo [1/4] Git
where git >nul 2>nul && goto git_ok
echo   Git was not found, installing it with winget...
call :need_winget || goto fail
winget install --id Git.Git -e --accept-source-agreements --accept-package-agreements || goto fail
set "PATH=%ProgramFiles%\Git\cmd;%PATH%"
:git_ok
for /f "delims=" %%v in ('git --version') do echo   %%v

rem ---------------------------------------------------------------- Node.js
echo [2/4] Node.js 22 or later
set "NODE_MAJOR="
for /f "delims=" %%v in ('node -p "process.versions.node.split('.')[0]" 2^>nul') do set "NODE_MAJOR=%%v"
if defined NODE_MAJOR if %NODE_MAJOR% GEQ 22 goto node_ok
echo   Node.js 22 or later was not found, installing Node.js LTS with winget...
call :need_winget || goto fail
winget install --id OpenJS.NodeJS.LTS -e --accept-source-agreements --accept-package-agreements || goto fail
set "PATH=%ProgramFiles%\nodejs;%PATH%"
set "NODE_MAJOR="
for /f "delims=" %%v in ('node -p "process.versions.node.split('.')[0]" 2^>nul') do set "NODE_MAJOR=%%v"
if not defined NODE_MAJOR (echo   Node.js is installed but still not found. Open a new command window and run setup.bat again. & goto fail)
:node_ok
for /f "delims=" %%v in ('node --version') do echo   Node.js %%v

rem ---------------------------------------------------------------- Zig
echo [3/4] Zig %ZIG_VERSION%
rem Keep an existing ZIG if it already points to the right version
if not defined ZIG goto zig_install
if not exist "%ZIG%" goto zig_install
set "ZIG_FOUND="
for /f "delims=" %%v in ('"%ZIG%" version 2^>nul') do set "ZIG_FOUND=%%v"
if "%ZIG_FOUND%"=="%ZIG_VERSION%" goto zig_ok
:zig_install
if exist "%ZIG_HOME%\zig.exe" goto zig_set
echo   Downloading %ZIG_URL% ...
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue';" ^
  "[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12;" ^
  "$zip = Join-Path $env:TEMP ('zig-' + $env:ZIG_VERSION + '.zip');" ^
  "Invoke-WebRequest -UseBasicParsing -Uri $env:ZIG_URL -OutFile $zip;" ^
  "if ((Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash -ne $env:ZIG_SHA256) { Remove-Item $zip; throw 'Zig download SHA256 mismatch' }" ^
  "$parent = Split-Path -Parent $env:ZIG_HOME; New-Item -ItemType Directory -Force $parent | Out-Null;" ^
  "Expand-Archive -LiteralPath $zip -DestinationPath $parent -Force; Remove-Item $zip" || goto fail
if not exist "%ZIG_HOME%\zig.exe" (echo   %ZIG_HOME%\zig.exe was not found after unpacking. & goto fail)
:zig_set
set "ZIG=%ZIG_HOME%\zig.exe"
setx ZIG "%ZIG%" >nul || goto fail
echo   Set the user environment variable ZIG (new command windows will see it).
:zig_ok
for /f "delims=" %%v in ('"%ZIG%" version') do echo   %ZIG%  (version %%v)

rem ---------------------------------------------------------------- npm packages
echo [4/4] npm packages for the web version (web\)
pushd web
call npm ci --no-audit --no-fund
if errorlevel 1 (popd & goto fail)
popd

rem ---------------------------------------------------------------- optional extras
echo.
echo The development tools are ready.
echo   Build everything: build.bat   (build.bat test also runs the tests)
echo   Web dev server:   cd web ^&^& npm run dev
if not exist "%ProgramFiles%\Google\Chrome\Application\chrome.exe" echo   Note: the browser checks web\tools\ui-*.mjs need Google Chrome, which was not found.
if not exist "shared\test-data\8088" echo   Note: npm run test:cpu needs the SingleStepTests data in shared\test-data\ (see README.md).
call :maybe_pause
exit /b 0

:fail
echo.
echo setup.bat did not finish, see the errors above.
call :maybe_pause
exit /b 1

:need_winget
where winget >nul 2>nul && exit /b 0
echo   winget (App Installer) is not available. Install the tool by hand, then run setup.bat again.
exit /b 1

rem Pause when started by double-click so the window stays open; not when run from a command line
:maybe_pause
echo %cmdcmdline% | find /i "%SELF%" >nul && pause
exit /b 0
