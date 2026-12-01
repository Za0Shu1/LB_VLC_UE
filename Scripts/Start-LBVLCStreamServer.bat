@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "LBVLC_STREAM_SCRIPT=%~dp0Start-LBVLCStreamServer.ps1"
set "LBVLC_POWERSHELL=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"

if "%~1"=="" goto prompt
"%LBVLC_POWERSHELL%" -NoProfile -ExecutionPolicy Bypass -File "%LBVLC_STREAM_SCRIPT%" %*
exit /b %errorlevel%

:prompt
"%LBVLC_POWERSHELL%" -NoProfile -ExecutionPolicy Bypass -File "%LBVLC_STREAM_SCRIPT%" -Prompt
set "LBVLC_EXIT=%errorlevel%"
if not "%LBVLC_EXIT%"=="0" pause
exit /b %LBVLC_EXIT%
