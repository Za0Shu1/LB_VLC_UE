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
    [switch]$NoLoop,
    [switch]$WithSubStream,
    [switch]$Prompt
)

$ErrorActionPreference = 'Stop'

function Resolve-Executable([string]$Path, [string]$Name, [string]$LocalPath, [string]$Parameter, [string]$DownloadPage) {
    if ($Path) {
        if (Test-Path -LiteralPath $Path -PathType Leaf) {
            return (Resolve-Path -LiteralPath $Path).Path
        }
        $command = Get-Command -Name $Path -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($command) {
            return $command.Source
        }
        throw "Invalid -$Parameter path: $Path"
    }
    if (Test-Path -LiteralPath $LocalPath -PathType Leaf) {
        return (Resolve-Path -LiteralPath $LocalPath).Path
    }
    $command = Get-Command -Name $Name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($command) {
        return $command.Source
    }
    if ($Prompt) {
        Write-Host "$Name was not found. Download it from $DownloadPage"
        $enteredPath = (Read-Host "Enter the full path to $Name, or press Enter to cancel").Trim().Trim([char]34)
        if ($enteredPath -and (Test-Path -LiteralPath $enteredPath -PathType Leaf)) {
            return (Resolve-Path -LiteralPath $enteredPath).Path
        }
    }
    throw "$Name is required. Place it at '$LocalPath' or pass its full path with -$Parameter. Download: $DownloadPage"
}

function Get-PublisherOutputArguments([string]$Url, [int]$Width, [int]$Height) {
    $scale = '"scale=w=min({0}\,iw):h=min({1}\,ih):force_original_aspect_ratio=decrease:force_divisible_by=2,fps=30"' -f $Width, $Height
    return @(
        '-map', '0:v:0', '-map', '0:a:0?', '-vf', $scale,
        '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-preset', 'veryfast', '-tune', 'zerolatency',
        '-g', '30', '-sc_threshold', '0',
        '-c:a', 'aac', '-ar', '48000', '-ac', '2', '-b:a', '128k',
        '-f', 'rtsp', '-rtsp_transport', 'tcp', $Url
    )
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

if ($Prompt -and !$SourceVideo) {
    $SourceVideo = (Read-Host 'Enter a source path, or press Enter for Caminandes-3-Llamigos.mp4').Trim().Trim([char]34)
}
if (!$SourceVideo) {
    $SourceVideo = Join-Path $PSScriptRoot 'Caminandes-3-Llamigos.mp4'
}
$source = Get-Item -LiteralPath $SourceVideo
if ($source -isnot [System.IO.FileInfo]) {
    throw 'SourceVideo must point to a local video file.'
}

$saved = Join-Path (Split-Path $PSScriptRoot -Parent) 'Saved/LBVLC'
$mediaMtx = Resolve-Executable $MediaMTXPath 'mediamtx.exe' (Join-Path $saved 'Tools/mediamtx/mediamtx.exe') 'MediaMTXPath' 'https://github.com/bluenviron/mediamtx/releases'
$ffmpeg = Resolve-Executable $FFmpegPath 'ffmpeg.exe' (Join-Path $saved 'Tools/ffmpeg/ffmpeg.exe') 'FFmpegPath' 'https://ffmpeg.org/download.html'
if ($Prompt -and !$WithSubStream) {
    $WithSubStream = (Read-Host 'Publish a 640x360 substream for monitor testing? [y/N]') -match '^(y|yes)$'
}

$runDirectory = Join-Path $saved ('StreamServer/' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $runDirectory -Force | Out-Null
$config = Join-Path $runDirectory 'mediamtx.yml'
$serverLog = Join-Path $runDirectory 'mediamtx.log'
$serverErrors = Join-Path $runDirectory 'mediamtx.err'
$publisherErrors = Join-Path $runDirectory 'ffmpeg.log'
$rtspUrl = "rtsp://127.0.0.1:${RtspPort}/$StreamName"
$rtmpUrl = "rtmp://127.0.0.1:${RtmpPort}/$StreamName"
$subStreamName = "$StreamName-sub"
$moqConfig = ''
$mediaMtxVersion = & $mediaMtx --version
# MediaMTX 1.19 added MoQ and enables it by default. This fixture only uses RTSP and RTMP.
if ([string]$mediaMtxVersion -match '\bv?(\d+\.\d+\.\d+)' -and [version]$Matches[1] -ge [version]'1.19.0') {
    $moqConfig = 'moq: no'
}
$subUrl = "rtsp://127.0.0.1:${RtspPort}/$subStreamName"

@"
logLevel: info
rtspAddress: 127.0.0.1:$RtspPort
rtpAddress: 127.0.0.1:$RtpPort
rtcpAddress: 127.0.0.1:$RtcpPort
rtmpAddress: 127.0.0.1:$RtmpPort
hls: no
webrtc: no
srt: no
$moqConfig
paths:
  ${StreamName}:
    source: publisher
"@ | Set-Content -LiteralPath $config -Encoding ASCII
if ($WithSubStream) {
    "  ${subStreamName}:" | Add-Content -LiteralPath $config -Encoding ASCII
    '    source: publisher' | Add-Content -LiteralPath $config -Encoding ASCII
}

$server = $null
$publisher = $null
try {
    $server = Start-Process -FilePath $mediaMtx -ArgumentList ('"{0}"' -f $config) -WorkingDirectory $runDirectory -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput $serverLog -RedirectStandardError $serverErrors
    [void]$server.Handle

    $startup = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 100
        if ($server.HasExited) {
            throw "MediaMTX exited during startup (code $($server.ExitCode))."
        }
        $ports = @(Get-NetTCPConnection -OwningProcess $server.Id -State Listen -ErrorAction SilentlyContinue |
            Where-Object LocalAddress -eq '127.0.0.1' | Select-Object -ExpandProperty LocalPort)
        $serverReady = $ports -contains $RtspPort -and $ports -contains $RtmpPort
    } until ($serverReady -or $startup.Elapsed.TotalSeconds -ge 10)
    if (!$serverReady) {
        throw 'MediaMTX did not start listening within 10 seconds.'
    }

    $publisherArgs = @('-hide_banner', '-nostdin', '-loglevel', 'warning', '-re')
    if (!$NoLoop) {
        $publisherArgs += @('-stream_loop', '-1')
    }
    $publisherArgs += @('-i', ('"{0}"' -f $source.FullName))
    $publisherArgs += Get-PublisherOutputArguments $rtspUrl 1920 1080
    if ($WithSubStream) {
        $publisherArgs += Get-PublisherOutputArguments $subUrl 640 360
    }
    $publisher = Start-Process -FilePath $ffmpeg -ArgumentList $publisherArgs -PassThru -WindowStyle Hidden `
        -RedirectStandardError $publisherErrors
    [void]$publisher.Handle

    $startup.Restart()
    do {
        Start-Sleep -Milliseconds 100
        $published = Select-String -LiteralPath $serverLog -SimpleMatch "is publishing to path '$StreamName'" -Quiet
        if ($WithSubStream) {
            $published = $published -and (Select-String -LiteralPath $serverLog -SimpleMatch "is publishing to path '$subStreamName'" -Quiet)
        }
    } until ($published -or $publisher.HasExited -or $server.HasExited -or $startup.Elapsed.TotalSeconds -ge 15)
    if (!$published) {
        throw 'FFmpeg did not publish a video stream.'
    }

    Write-Host "Source  $($source.FullName)"
    Write-Host "RTSP    $rtspUrl"
    Write-Host "RTMP    $rtmpUrl"
    if ($WithSubStream) {
        Write-Host "RTSP substream  $subUrl"
    }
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
