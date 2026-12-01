@echo off
rem Deploys the pushed commit to the server and uploads the native .exe (deploy\release.ps1).
rem   deploy.bat [-Server user@host] [-NoExe]
rem Keep this file pure ASCII: cmd misreads UTF-8 batch files and runs fragments of lines.
setlocal
set "SELF=%~f0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0deploy\release.ps1" %*
set "RESULT=%ERRORLEVEL%"
echo.
if "%RESULT%"=="0" (echo Deployed.) else (echo The deployment failed, see above.)
echo %cmdcmdline% | find /i "%SELF%" >nul && pause
exit /b %RESULT%
