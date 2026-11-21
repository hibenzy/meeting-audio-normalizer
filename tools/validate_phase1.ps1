[CmdletBinding()]
param(
    [int]$ToneSeconds = 15,
    [int]$NormalizeSeconds = 5,
    [double]$ToneAmplitude = 0.10,
    [double]$TargetDbfs = -20.0,
    [string]$NormalizerPath,
    [string]$ToneSourcePath
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$normalizer = $NormalizerPath
$toneSource = $ToneSourcePath

if ([string]::IsNullOrWhiteSpace($normalizer)) {
    $normalizer = Join-Path $root 'meeting_normalizer.exe'
    if (-not (Test-Path -LiteralPath $normalizer)) {
        $normalizer = Join-Path $root 'build\meeting_normalizer.exe'
    }
} else {
    $normalizer = (Resolve-Path -LiteralPath $normalizer -ErrorAction Stop).Path
}

if ([string]::IsNullOrWhiteSpace($toneSource)) {
    $toneSource = Join-Path $root 'meeting_tone_source.exe'
    if (-not (Test-Path -LiteralPath $toneSource)) {
        $toneSource = Join-Path $root 'build\meeting_tone_source.exe'
    }
} else {
    $toneSource = (Resolve-Path -LiteralPath $toneSource -ErrorAction Stop).Path
}

if (-not (Test-Path -LiteralPath $normalizer)) {
    throw "Missing executable: $normalizer"
}
if (-not (Test-Path -LiteralPath $toneSource)) {
    throw "Missing executable: $toneSource"
}
if ($ToneSeconds -lt 5 -or $NormalizeSeconds -lt 1) {
    throw 'ToneSeconds must be at least 5 and NormalizeSeconds must be positive.'
}

function Invoke-Normalizer {
    param([string[]]$Arguments)
    $output = & $normalizer @Arguments 2>&1
    $exitCode = $LASTEXITCODE
    [pscustomobject]@{
        ExitCode = $exitCode
        Output = @($output)
    }
}

function Get-ProcessSessionVolumes {
    param(
        [object[]]$Output,
        [int]$ProcessId
    )
    $text = $Output -join [Environment]::NewLine
    $pattern = "(?m)^\[\d+\]\s+pid=$ProcessId\s+state=\S+\s+volume=([0-9]+(?:\.[0-9]+)?)%"
    $matches = [regex]::Matches($text, $pattern)
    @($matches | ForEach-Object { [double]$_.Groups[1].Value })
}

Write-Host 'Running deterministic software self-test...'
$selfTest = Invoke-Normalizer -Arguments @('self-test')
if ($selfTest.ExitCode -ne 0) {
    $selfTest.Output | Write-Host
    throw "self-test failed with exit code $($selfTest.ExitCode)."
}
$selfTest.Output | Write-Host

$endpointCheck = Invoke-Normalizer -Arguments @('sessions')
if ($endpointCheck.ExitCode -ne 0) {
    $endpointCheck.Output | Write-Host
    $endpointText = $endpointCheck.Output -join [Environment]::NewLine
    if ($endpointText -match '0x80070490') {
        throw 'No default playback endpoint is available. Connect or enable speakers/headphones, set them as the Windows default output device, and run this script again.'
    }
    throw 'Unable to access the default playback endpoint.'
}

Write-Host 'Starting WASAPI tone source...'
$tone = Start-Process `
    -FilePath $toneSource `
    -ArgumentList @($ToneSeconds, 440, $ToneAmplitude) `
    -WindowStyle Hidden `
    -PassThru

try {
    Start-Sleep -Milliseconds 1000
    $tone.Refresh()
    if ($tone.HasExited) {
        throw "Tone source exited before validation started with code $($tone.ExitCode)."
    }

    $before = Invoke-Normalizer -Arguments @('sessions')
    if ($before.ExitCode -ne 0) {
        $before.Output | Write-Host
        throw 'Unable to enumerate audio sessions.'
    }
    $before.Output | Write-Host

    $set = Invoke-Normalizer -Arguments @('set-process-volume', $tone.Id, 40)
    if ($set.ExitCode -ne 0) {
        $set.Output | Write-Host
        throw 'Unable to set the tone source session volume.'
    }
    $set.Output | Write-Host

    Write-Host "Running normalize-process for PID $($tone.Id)..."
    $normalize = Invoke-Normalizer -Arguments @(
        'normalize-process',
        $tone.Id,
        $NormalizeSeconds,
        $TargetDbfs)
    $normalize.Output | Write-Host
    if ($normalize.ExitCode -ne 0) {
        throw "normalize-process failed with exit code $($normalize.ExitCode)."
    }
    $normalizeText = $normalize.Output -join [Environment]::NewLine
    if ($normalizeText -notmatch 'Original session volume restored') {
        throw 'normalize-process did not report successful volume restoration.'
    }
    $activeLines = @($normalize.Output | Where-Object { $_ -match 'state=active' })
    $adjusted = @($activeLines | Where-Object {
        $_ -match 'volume=\s*([0-9]+(?:\.[0-9]+)?)%' -and
        [double]$Matches[1] -gt 42.0
    })
    if ($adjusted.Count -eq 0) {
        throw 'Normalization reported success but never raised the tone session above 42% from its 40% baseline.'
    }

    $after = Invoke-Normalizer -Arguments @('sessions')
    if ($after.ExitCode -ne 0) {
        $after.Output | Write-Host
        throw 'Unable to enumerate sessions after normalization.'
    }
    $after.Output | Write-Host
    $afterVolumes = Get-ProcessSessionVolumes -Output $after.Output -ProcessId $tone.Id
    if ($afterVolumes.Count -eq 0) {
        throw 'The tone source session was not present after normalization.'
    }
    foreach ($volume in $afterVolumes) {
        if ([math]::Abs($volume - 40.0) -gt 0.6) {
            throw "Session volume was not restored to 40% (observed $volume%)."
        }
    }
    Write-Host 'Phase 1 device validation passed.'
}
finally {
    if ($tone -and -not $tone.HasExited) {
        Stop-Process -Id $tone.Id -Force
    }
}
