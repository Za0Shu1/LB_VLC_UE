[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [string]$SourceVideo,

    [string]$FFmpegPath,
    [string]$MediaMTXPath,

    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$')]
    [string]$StreamName = 'lbvlc',

    [ValidateRange(1024, 65535)][int]$RtspPort = 8554,
    [ValidateRange(1024, 65535)][int]$RtmpPort = 1935,
    [ValidateRange(1024, 65535)][int]$RtpPort = 8000,
    [ValidateRange(1024, 65535)][int]$RtcpPort = 8001,
    [switch]$NoLoop
)

$ErrorActionPreference = 'Stop'

function Resolve-Executable([string]$Path, [string]$Parameter) {
    $command = Get-Command -Name $Path -CommandType Application -ErrorAction SilentlyContinue
    if (!$command) {
        throw "Executable '$Path' was not found. Pass its full path with -$Parameter."
    }
    return $command.Source
}

function Stop-ChildProcess($Process) {
    if ($Process) {
        try {
            if (!$Process.HasExited) {
                $Process.Kill()
                [void]$Process.WaitForExit(3000)
            }
        } finally {
            $Process.Dispose()
        }
    }
}

if ($RtspPort -eq $RtmpPort -or $RtpPort -eq $RtcpPort) {
    throw 'Use distinct RTSP and RTMP TCP ports, and distinct RTP and RTCP UDP ports.'
}

if (!$SourceVideo) {
    $SourceVideo = Join-Path $PSScriptRoot 'Caminandes-3-Llamigos.mp4'
}
$source = Get-Item -LiteralPath $SourceVideo
if ($source -isnot [System.IO.FileInfo]) {
    throw 'SourceVideo must point to a local video file.'
}

$saved = Join-Path (Split-Path $PSScriptRoot -Parent) 'Saved/LBVLC'
if (!$FFmpegPath) {
    $localFFmpeg = Join-Path $saved 'Tools/ffmpeg/ffmpeg.exe'
    $FFmpegPath = if (Test-Path -LiteralPath $localFFmpeg -PathType Leaf) { $localFFmpeg } else { 'ffmpeg.exe' }
}
if (!$MediaMTXPath) {
    $localMediaMTX = Join-Path $saved 'Tools/mediamtx/mediamtx.exe'
    $MediaMTXPath = if (Test-Path -LiteralPath $localMediaMTX -PathType Leaf) { $localMediaMTX } else { 'mediamtx.exe' }
}
$mediaMtx = Resolve-Executable $MediaMTXPath 'MediaMTXPath'
$ffmpeg = Resolve-Executable $FFmpegPath 'FFmpegPath'

$runDirectory = Join-Path $saved ('StreamServer/' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $runDirectory -Force | Out-Null
$config = Join-Path $runDirectory 'mediamtx.yml'
$serverLog = Join-Path $runDirectory 'mediamtx.log'
$serverErrors = Join-Path $runDirectory 'mediamtx.err'
$publisherErrors = Join-Path $runDirectory 'ffmpeg.log'
$rtspUrl = "rtsp://127.0.0.1:${RtspPort}/$StreamName"
$rtmpUrl = "rtmp://127.0.0.1:${RtmpPort}/$StreamName"

@"
logLevel: info
rtspAddress: 127.0.0.1:$RtspPort
rtpAddress: 127.0.0.1:$RtpPort
rtcpAddress: 127.0.0.1:$RtcpPort
rtmpAddress: 127.0.0.1:$RtmpPort
hls: no
webrtc: no
srt: no
paths:
  ${StreamName}:
"@ | Set-Content -LiteralPath $config -Encoding ASCII

$server = $null
$publisher = $null
try {
    $server = Start-Process -FilePath $mediaMtx -ArgumentList ('"{0}"' -f $config) -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput $serverLog -RedirectStandardError $serverErrors
    [void]$server.Handle

    $startup = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 100
        if ($server.HasExited) {
            throw "MediaMTX exited during startup (code $($server.ExitCode))."
        }
        $serverReady = Select-String -LiteralPath $serverLog -SimpleMatch '[RTMP] listener opened'
    } until ($serverReady -or $startup.Elapsed.TotalSeconds -ge 10)
    if (!$serverReady) {
        throw 'MediaMTX did not start listening within 10 seconds.'
    }

    $publisherArgs = @('-hide_banner', '-nostdin', '-loglevel', 'warning', '-re')
    if (!$NoLoop) {
        $publisherArgs += @('-stream_loop', '-1')
    }
    $publisherArgs += @(
        '-i', ('"{0}"' -f $source.FullName),
        '-map', '0:v:0', '-map', '0:a:0?',
        '-vf', '"scale=w=min(1920\,iw):h=min(1080\,ih):force_original_aspect_ratio=decrease:force_divisible_by=2,fps=30"',
        '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-preset', 'veryfast', '-tune', 'zerolatency',
        '-g', '30', '-sc_threshold', '0',
        '-c:a', 'aac', '-ar', '48000', '-ac', '2', '-b:a', '128k',
        '-f', 'rtsp', '-rtsp_transport', 'tcp', $rtspUrl
    )
    $publisher = Start-Process -FilePath $ffmpeg -ArgumentList $publisherArgs -PassThru -WindowStyle Hidden `
        -RedirectStandardError $publisherErrors
    [void]$publisher.Handle

    $startup.Restart()
    do {
        Start-Sleep -Milliseconds 100
        $published = Select-String -LiteralPath $serverLog -SimpleMatch "is publishing to path '$StreamName'"
    } until ($published -or $publisher.HasExited -or $server.HasExited -or $startup.Elapsed.TotalSeconds -ge 15)
    if (!$published) {
        throw 'FFmpeg did not publish a video stream.'
    }

    Write-Host "Source  $($source.FullName)"
    Write-Host "RTSP    $rtspUrl"
    Write-Host "RTMP    $rtmpUrl"
    Write-Host "Logs    $runDirectory"
    Write-Host 'Press Ctrl+C to stop the server and publisher.'

    while (!$server.HasExited -and !$publisher.HasExited) {
        Start-Sleep -Milliseconds 250
    }
    if ($server.HasExited) {
        throw "MediaMTX exited unexpectedly (code $($server.ExitCode))."
    }
    if (!$NoLoop -or $publisher.ExitCode -ne 0) {
        throw "FFmpeg exited unexpectedly (code $($publisher.ExitCode))."
    }
} catch {
    $details = Get-Content -LiteralPath $publisherErrors, $serverErrors, $serverLog -Tail 6 -ErrorAction SilentlyContinue
    throw ("{0}`nLogs: {1}`n{2}" -f $_.Exception.Message, $runDirectory, ($details -join "`n"))
} finally {
    try {
        Stop-ChildProcess $publisher
    } finally {
        Stop-ChildProcess $server
    }
}
