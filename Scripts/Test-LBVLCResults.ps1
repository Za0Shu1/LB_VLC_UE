[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$LogPath,

    [Parameter(Mandatory)]
    [ValidateSet('Controls', 'DecodeLoad', 'DecodeMode', 'Lifecycle', 'MissingRuntime', 'Monitor', 'Network', 'PIE', 'Soak')]
    [string[]]$RequiredTests
)

$ErrorActionPreference = 'Stop'
$log = Get-Content -LiteralPath $LogPath -Raw -Encoding UTF8
if ($log -notmatch 'LogAutomationCommandLine:.*Automation Test Queue Empty' -or $log -match 'LogWindows: Error:.*Fatal error') {
    throw 'The UE automation queue did not finish cleanly.'
}

# Some opt-in cases report Success even when RunTest skips the exercise.
$commandLine = [regex]::Match($log, '(?m)^.*LogInit: Command Line: ([^\r\n]+)').Groups[1].Value
$exerciseFlags = @{
    DecodeLoad = '(?:^|\s)-LBVLCExerciseDecodeLoad(?:\s|$)'
    DecodeMode = '(?:^|\s)-LBVLCExpect(?:DXVA2|SoftwareFallback)(?:\s|$)'
    MissingRuntime = '(?:^|\s)-LBVLCExpectMissingRuntime(?:\s|$)'
    Monitor = '(?:^|\s)-LBVLCExerciseMonitor(?:\s|$)'
    Network = '(?:^|\s)-LBVLCFFmpeg='
    PIE = '(?:^|\s)-LBVLCExercisePIE(?:\s|$)'
    Soak = '(?:^|\s)-LBVLCSoakSeconds='
}

$results = @{}
$failed = @(
    foreach ($entry in [regex]::Matches($log, 'Test Completed\. Result=\{([^}]+)\} Name=\{[^}]+\} Path=\{LBVLC\.Playback\.([^}]+)\}')) {
        $result = $entry.Groups[1].Value
        $caseName = $entry.Groups[2].Value
        $results[$caseName] = $result
        if ($result -ne 'Success') {
            $caseName
        }
    }
)
if ($failed.Count -gt 0) {
    throw "LBVLC automation failed: $($failed -join ', ')."
}
foreach ($testName in $RequiredTests) {
    if (($exerciseFlags.ContainsKey($testName) -and $commandLine -notmatch $exerciseFlags[$testName]) -or
        ($testName -in @('Monitor', 'PIE') -and $commandLine -notmatch '(?:^|\s)-unattended(?:\s|$)')) {
        throw "The required $testName case was not enabled."
    }
    if ($results[$testName] -ne 'Success') {
        throw "No successful result found for required case $testName."
    }
}
Write-Output "Verified required LBVLC cases: $($RequiredTests -join ', ')."
