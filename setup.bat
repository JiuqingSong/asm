@echo off
rem 安装本项目的开发工具（新 clone 的仓库运行一次即可，重复运行也没关系）：
rem   Git、Node.js 22 或更高（网页版）、Zig 0.14.1（原生版和 SoftFloat 的 C/C++ 编译器），
rem   再在 web\ 下安装 npm 依赖。Node.js 和 Git 用 winget 安装；Zig 下载官方压缩包并校验 SHA256，
rem   放到 %LOCALAPPDATA%\Programs\zig，并设置用户环境变量 ZIG（native\build.ps1 和 npm run build:softfloat 都用它）。
setlocal EnableExtensions
chcp 65001 >nul
set "SELF=%~f0"
cd /d "%~dp0"

set "ZIG_VERSION=0.14.1"
set "ZIG_URL=https://ziglang.org/download/0.14.1/zig-x86_64-windows-0.14.1.zip"
set "ZIG_SHA256=554f5378228923ffd558eac35e21af020c73789d87afeabf4bfd16f2e6feed2c"
set "ZIG_HOME=%LOCALAPPDATA%\Programs\zig\zig-x86_64-windows-%ZIG_VERSION%"

rem ---------------------------------------------------------------- Git
echo [1/4] Git
where git >nul 2>nul && goto git_ok
echo   没有找到 Git，用 winget 安装……
call :need_winget || goto fail
winget install --id Git.Git -e --accept-source-agreements --accept-package-agreements || goto fail
set "PATH=%ProgramFiles%\Git\cmd;%PATH%"
:git_ok
for /f "delims=" %%v in ('git --version') do echo   %%v

rem ---------------------------------------------------------------- Node.js
echo [2/4] Node.js 22 或更高
set "NODE_MAJOR="
for /f "delims=" %%v in ('node -p "process.versions.node.split('.')[0]" 2^>nul') do set "NODE_MAJOR=%%v"
if defined NODE_MAJOR if %NODE_MAJOR% GEQ 22 goto node_ok
echo   没有找到 Node.js 22 或更高的版本，用 winget 安装 Node.js LTS……
call :need_winget || goto fail
winget install --id OpenJS.NodeJS.LTS -e --accept-source-agreements --accept-package-agreements || goto fail
set "PATH=%ProgramFiles%\nodejs;%PATH%"
set "NODE_MAJOR="
for /f "delims=" %%v in ('node -p "process.versions.node.split('.')[0]" 2^>nul') do set "NODE_MAJOR=%%v"
if not defined NODE_MAJOR (echo   Node.js 装好后仍然找不到，请重新打开命令行窗口再运行 setup.bat & goto fail)
:node_ok
for /f "delims=" %%v in ('node --version') do echo   Node.js %%v

rem ---------------------------------------------------------------- Zig
echo [3/4] Zig %ZIG_VERSION%
rem 已经设置了 ZIG 而且版本正确，就用现有的
if not defined ZIG goto zig_install
if not exist "%ZIG%" goto zig_install
set "ZIG_FOUND="
for /f "delims=" %%v in ('"%ZIG%" version 2^>nul') do set "ZIG_FOUND=%%v"
if "%ZIG_FOUND%"=="%ZIG_VERSION%" goto zig_ok
:zig_install
if exist "%ZIG_HOME%\zig.exe" goto zig_set
echo   下载 %ZIG_URL% ……
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue';" ^
  "[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12;" ^
  "$zip = Join-Path $env:TEMP ('zig-' + $env:ZIG_VERSION + '.zip');" ^
  "Invoke-WebRequest -UseBasicParsing -Uri $env:ZIG_URL -OutFile $zip;" ^
  "if ((Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash -ne $env:ZIG_SHA256) { Remove-Item $zip; throw 'Zig download SHA256 mismatch' }" ^
  "$parent = Split-Path -Parent $env:ZIG_HOME; New-Item -ItemType Directory -Force $parent | Out-Null;" ^
  "Expand-Archive -LiteralPath $zip -DestinationPath $parent -Force; Remove-Item $zip" || goto fail
if not exist "%ZIG_HOME%\zig.exe" (echo   解压后没有找到 %ZIG_HOME%\zig.exe & goto fail)
:zig_set
set "ZIG=%ZIG_HOME%\zig.exe"
setx ZIG "%ZIG%" >nul || goto fail
echo   已设置用户环境变量 ZIG（新打开的命令行窗口才能看到）
:zig_ok
for /f "delims=" %%v in ('"%ZIG%" version') do echo   %ZIG%  （版本 %%v）

rem ---------------------------------------------------------------- npm 依赖
echo [4/4] 网页版的 npm 依赖（web\）
pushd web
call npm ci --no-audit --no-fund
if errorlevel 1 (popd & goto fail)
popd

rem ---------------------------------------------------------------- 可选项提示
echo.
echo 开发工具已就绪。
echo   网页版：cd web ^&^& npm run dev
echo   原生版：powershell -ExecutionPolicy Bypass -File native\build.ps1
if not exist "%ProgramFiles%\Google\Chrome\Application\chrome.exe" echo   提示：web\tools\ui-*.mjs 浏览器检查脚本需要 Google Chrome，本机没有找到。
if not exist "shared\test-data\8088" echo   提示：npm run test:cpu 需要把 SingleStepTests 测试集放到 shared\test-data\（见 README.md）。
call :maybe_pause
exit /b 0

:fail
echo.
echo setup.bat 没有完成，请看上面的错误信息。
call :maybe_pause
exit /b 1

:need_winget
where winget >nul 2>nul && exit /b 0
echo   这台电脑没有 winget（应用安装程序），请手动安装后再运行 setup.bat。
exit /b 1

rem 双击运行时停一下，让窗口不马上关闭；在命令行里运行时不停
:maybe_pause
echo %cmdcmdline% | find /i "%SELF%" >nul && pause
exit /b 0
