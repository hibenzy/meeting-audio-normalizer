param(
    [Parameter(Mandatory = $true)]
    [string]$PackageDirectory
)

$ErrorActionPreference = 'Stop'
$packageRoot = (Resolve-Path -LiteralPath $PackageDirectory).Path
$manifestPath = Join-Path $packageRoot 'APO-PACKAGE-MANIFEST.json'
$sumsPath = Join-Path $packageRoot 'SHA256SUMS.csv'
if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf) -or
    -not (Test-Path -LiteralPath $sumsPath -PathType Leaf)) {
    throw 'The package manifest or SHA256SUMS.csv is missing.'
}

try {
    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
} catch {
    throw "The package manifest is not valid JSON: $($_.Exception.Message)"
}
if ($manifest.SchemaVersion -ne 1 -or $manifest.Architecture -ne 'amd64' -or
    $manifest.PackageState -ne 'UnsignedCandidate') {
    throw 'The package manifest schema, architecture, or package state is unsupported.'
}

$expectedProfiles = @{
    'windows-10-x64' = @{ MinimumWindowsBuild = 19041; ComponentClass = 'SoftwareComponent' }
    'windows-11-x64' = @{ MinimumWindowsBuild = 22000; ComponentClass = 'AudioProcessingObject' }
}
if (-not $expectedProfiles.ContainsKey([string]$manifest.Profile)) {
    throw "Unsupported APO package profile: $($manifest.Profile)"
}
$profile = $expectedProfiles[[string]$manifest.Profile]
if ($manifest.MinimumWindowsBuild -ne $profile.MinimumWindowsBuild -or
    $manifest.ComponentClass -ne $profile.ComponentClass -or
    $manifest.DriverVersion -ne '1.0.1.0' -or
    $manifest.ComponentHardwareId -ne 'SWC\VEN_MAN&CID_SYSTEM_GAIN_APO' -or
    $manifest.ApoClsid -ne '{5942E524-E2ED-4EAB-A5B7-9B2587240838}') {
    throw 'The package profile metadata does not match the supported source profile.'
}

$payloadHashes = @{}
foreach ($file in @($manifest.Files)) {
    if ($null -eq $file -or [string]::IsNullOrWhiteSpace([string]$file.Name) -or
        [System.IO.Path]::GetFileName([string]$file.Name) -ne [string]$file.Name -or
        [string]$file.Name -in @('APO-PACKAGE-MANIFEST.json', 'SHA256SUMS.csv') -or
        [string]$file.Sha256 -notmatch '^[0-9A-Fa-f]{64}$' -or
        $payloadHashes.ContainsKey([string]$file.Name)) {
        throw 'The manifest contains an invalid, duplicate, or unsafe file entry.'
    }
    $payloadHashes[[string]$file.Name] = [string]$file.Sha256
}

$actualPayload = @(Get-ChildItem -LiteralPath $packageRoot -File |
    Where-Object { $_.Name -notin @('APO-PACKAGE-MANIFEST.json', 'SHA256SUMS.csv') } |
    ForEach-Object { $_.Name })
if ($actualPayload.Count -ne $payloadHashes.Count) {
    throw 'The package directory and manifest contain different payload file counts.'
}
foreach ($name in $actualPayload) {
    if (-not $payloadHashes.ContainsKey($name)) {
        throw "The package contains a file absent from its manifest: $name"
    }
    $actualHash = (Get-FileHash -LiteralPath (Join-Path $packageRoot $name) -Algorithm SHA256).Hash
    if ($actualHash -ine $payloadHashes[$name]) {
        throw "Package file SHA-256 mismatch: $name"
    }
}

foreach ($role in @('Extension', 'Component')) {
    $package = $manifest.$role
    if ($null -eq $package -or
        [System.IO.Path]::GetFileName([string]$package.InfName) -ne [string]$package.InfName -or
        [System.IO.Path]::GetFileName([string]$package.CatalogName) -ne [string]$package.CatalogName -or
        -not $payloadHashes.ContainsKey([string]$package.InfName) -or
        -not $payloadHashes.ContainsKey([string]$package.CatalogName) -or
        $payloadHashes[[string]$package.InfName] -ine [string]$package.InfSha256 -or
        $payloadHashes[[string]$package.CatalogName] -ine [string]$package.CatalogSha256) {
        throw "The $role INF/CAT identity does not match its payload manifest entries."
    }
}

$expectedFiles = @(
    'AudioDeviceExtension.inf',
    'MeetingAudioNormalizerAudioExtension.cat',
    'MeetingAudioNormalizerSystemGainAPO.inf',
    'MeetingAudioNormalizerSystemGainAPO.cat',
    'MeetingAudioNormalizerSystemGainAPO.dll'
)
if ($payloadHashes.Count -ne $expectedFiles.Count) {
    throw 'The package payload has an unexpected number of files.'
}
foreach ($name in $expectedFiles) {
    if (-not $payloadHashes.ContainsKey($name)) {
        throw "The package is missing the expected file identity: $name"
    }
}
if ($manifest.Extension.InfName -cne 'AudioDeviceExtension.inf' -or
    $manifest.Extension.CatalogName -cne 'MeetingAudioNormalizerAudioExtension.cat' -or
    $manifest.Component.InfName -cne 'MeetingAudioNormalizerSystemGainAPO.inf' -or
    $manifest.Component.CatalogName -cne 'MeetingAudioNormalizerSystemGainAPO.cat') {
    throw 'The package role names do not match the expected Extension and APO component files.'
}

$sumRows = @(Import-Csv -LiteralPath $sumsPath)
if ($sumRows.Count -ne ($payloadHashes.Count + 1)) {
    throw 'SHA256SUMS.csv does not cover the payload and manifest exactly once.'
}
$sumHashes = @{}
foreach ($row in $sumRows) {
    if ([string]::IsNullOrWhiteSpace([string]$row.File) -or
        [string]$row.Sha256 -notmatch '^[0-9A-Fa-f]{64}$' -or
        $sumHashes.ContainsKey([string]$row.File)) {
        throw 'SHA256SUMS.csv contains an invalid or duplicate row.'
    }
    if ([string]$row.Profile -cne [string]$manifest.Profile) {
        throw 'SHA256SUMS.csv contains a different package profile.'
    }
    $sumHashes[[string]$row.File] = [string]$row.Sha256
}
$manifestHash = (Get-FileHash -LiteralPath $manifestPath -Algorithm SHA256).Hash
if (-not $sumHashes.ContainsKey('APO-PACKAGE-MANIFEST.json') -or
    $sumHashes['APO-PACKAGE-MANIFEST.json'] -ine $manifestHash) {
    throw 'SHA256SUMS.csv does not match the package manifest file.'
}
foreach ($name in $payloadHashes.Keys) {
    if (-not $sumHashes.ContainsKey($name) -or $sumHashes[$name] -ine $payloadHashes[$name]) {
        throw "SHA256SUMS.csv does not match the package manifest entry: $name"
    }
}

Write-Output "Package manifest integrity passed for $($manifest.Profile). Signature and device compatibility are not implied."
