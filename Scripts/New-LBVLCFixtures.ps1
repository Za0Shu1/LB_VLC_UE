param(
    [ValidateRange(0, 86400)][int]$SoakSeconds = 0,
    [ValidateSet(30, 60)][int]$SoakFps = 30,
    [switch]$HardwareDecode
)

$ErrorActionPreference = 'Stop'
$fixtures = Join-Path (Split-Path $PSScriptRoot -Parent) 'Saved/LBVLC/TestMedia'
New-Item -ItemType Directory -Path $fixtures -Force | Out-Null

# 用纯色验证像素通道顺序，并用不同分辨率覆盖换纹理。
$redName = (-join ([char[]]@(0x4E2D, 0x6587))) + ' ' + (-join ([char[]]@(0x7EA2, 0x8272))) + '.mp4'
& ffmpeg -hide_banner -loglevel error -y -f lavfi -i 'color=red:size=322x182:rate=30' -f lavfi -i 'sine=frequency=440:sample_rate=48000' -t 3 -c:v libx264 -pix_fmt yuv420p -c:a aac -af volume=0.1 -shortest (Join-Path $fixtures $redName)
if ($LASTEXITCODE) { throw 'FFmpeg red fixture failed.' }
& ffmpeg -hide_banner -loglevel error -y -f lavfi -i 'color=blue:size=640x360:rate=30' -t 3 -c:v libx264 -pix_fmt yuv420p (Join-Path $fixtures 'blue.mp4')
if ($LASTEXITCODE) { throw 'FFmpeg blue fixture failed.' }
& ffmpeg -hide_banner -loglevel error -y -f lavfi -i 'testsrc2=size=320x180:rate=30' -t 0.5 -c:v libx264 -pix_fmt yuv420p (Join-Path $fixtures 'loop.mp4')
if ($LASTEXITCODE) { throw 'FFmpeg loop fixture failed.' }
Set-Content -LiteralPath (Join-Path $fixtures 'broken.mp4') -Value 'LBVLC invalid fixture' -Encoding ascii

if ($HardwareDecode) {
    & ffmpeg -hide_banner -loglevel error -y -f lavfi -i 'testsrc=size=640x360:rate=30' -t 6 -pix_fmt yuv444p -c:v libx264 -profile:v high444 (Join-Path $fixtures 'software-444.mp4')
    if ($LASTEXITCODE) { throw 'FFmpeg 4:4:4 fixture failed.' }
}

if ($SoakSeconds -gt 0) {
    $segment = Join-Path $fixtures "soak-segment-$SoakFps.mp4"
    $sample = Join-Path $fixtures "soak-$SoakFps.mp4"
    & ffmpeg -hide_banner -loglevel error -y -f lavfi -i "testsrc2=size=1920x1080:rate=$SoakFps" -f lavfi -i 'sine=frequency=440:sample_rate=48000' -t 8 -c:v libx264 -preset ultrafast -g $SoakFps -sc_threshold 0 -crf 26 -maxrate 4M -bufsize 4M -pix_fmt yuv420p -c:a aac -af volume=0.1 -shortest $segment
    if ($LASTEXITCODE) { throw 'FFmpeg soak segment failed.' }
    & ffmpeg -hide_banner -loglevel error -y -stream_loop -1 -i $segment -t ($SoakSeconds + 8) -c copy $sample
    if ($LASTEXITCODE) { throw 'FFmpeg soak fixture failed.' }
}
