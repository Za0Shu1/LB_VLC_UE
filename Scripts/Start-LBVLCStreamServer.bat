@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "LBVLC_STREAM_SCRIPT=%~dp0Start-LBVLCStreamServer.ps1"
set "LBVLC_POWERSHELL=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"

if "%~1"=="" goto prompt
"%LBVLC_POWERSHELL%" -NoProfile -ExecutionPolicy Bypass -File "%LBVLC_STREAM_SCRIPT%" %*
exit /b %errorlevel%

:prompt
"%LBVLC_POWERSHELL%" -NoProfile -ExecutionPolicy Bypass -Command "$video = (Read-Host 'Enter a source path, or press Enter for Caminandes-3-Llamigos.mp4').Trim().Trim([char]34); if ([string]::IsNullOrWhiteSpace($video)) { & $env:LBVLC_STREAM_SCRIPT } else { & $env:LBVLC_STREAM_SCRIPT -SourceVideo $video }"
set "LBVLC_EXIT=%errorlevel%"
if not "%LBVLC_EXIT%"=="0" pause
exit /b %LBVLC_EXIT%
