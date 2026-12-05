param(
    [string]$BuildRoot = (Join-Path $PSScriptRoot '..\build-vs'),
    [string]$OutputRoot = '',
    [string]$InfVerifPath = '',
    [string]$Inf2CatPath = '',
    [string]$ManifestToolPath = ''
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$packageSource = Join-Path $repoRoot 'packaging\system_gain_apo'
$buildRootFull = (Resolve-Path -LiteralPath $BuildRoot).Path
$null = & (Join-Path $PSScriptRoot 'verify_apo_component_package.ps1') -PackageSource $packageSource

$kitsRoot = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Windows Kits\10'
if ([string]::IsNullOrWhiteSpace($InfVerifPath)) {
    $infVerif = Get-ChildItem -LiteralPath (Join-Path $kitsRoot 'Tools') -Filter InfVerif.exe -File -Recurse -ErrorAction SilentlyContinue |
        Sort-Object FullName -Descending | Select-Object -First 1
    if ($null -ne $infVerif) { $InfVerifPath = $infVerif.FullName }
}
if ([string]::IsNullOrWhiteSpace($Inf2CatPath)) {
    $inf2Cat = Get-ChildItem -LiteralPath (Join-Path $kitsRoot 'bin') -Filter Inf2Cat.exe -File -Recurse -ErrorAction SilentlyContinue |
        Sort-Object FullName -Descending | Select-Object -First 1
    if ($null -ne $inf2Cat) { $Inf2CatPath = $inf2Cat.FullName }
}
if ([string]::IsNullOrWhiteSpace($ManifestToolPath)) {
    $manifestTool = Get-ChildItem -LiteralPath (Join-Path $kitsRoot 'bin') -Filter mt.exe -File -Recurse -ErrorAction SilentlyContinue |
        Where-Object { $_.Directory.Name -eq 'x64' } |
        Sort-Object FullName -Descending | Select-Object -First 1
    if ($null -ne $manifestTool) { $ManifestToolPath = $manifestTool.FullName }
}
if (-not (Test-Path -LiteralPath $InfVerifPath -PathType Leaf) -or
    -not (Test-Path -LiteralPath $Inf2CatPath -PathType Leaf) -or
    -not (Test-Path -LiteralPath $ManifestToolPath -PathType Leaf)) {
    throw "WDK InfVerif.exe, Inf2Cat.exe, and x64 mt.exe are required under '$kitsRoot'. No package output was created."
}

$cmake = (Get-Command cmake.exe -ErrorAction SilentlyContinue | Select-Object -First 1).Source
if ([string]::IsNullOrWhiteSpace($cmake)) {
    $cachePath = Join-Path $buildRootFull 'CMakeCache.txt'
    if (Test-Path -LiteralPath $cachePath -PathType Leaf) {
        $cmakeEntry = Select-String -LiteralPath $cachePath -Pattern '^CMAKE_COMMAND:INTERNAL=(.+)$' | Select-Object -First 1
        if ($null -ne $cmakeEntry) { $cmake = $cmakeEntry.Matches[0].Groups[1].Value }
    }
}
if ([string]::IsNullOrWhiteSpace($cmake) -or -not (Test-Path -LiteralPath $cmake -PathType Leaf)) {
    throw 'CMake is unavailable. Configure the supplied build directory with CMake first.'
}

$null = & $cmake --build $buildRootFull --config Release --target meeting_audio_system_apo --parallel
if ($LASTEXITCODE -ne 0) { throw 'Building meeting_audio_system_apo failed.' }
$apoDll = Join-Path $buildRootFull 'Release\MeetingAudioNormalizerSystemGainAPO.dll'
if (-not (Test-Path -LiteralPath $apoDll -PathType Leaf)) { throw "APO DLL was not produced: $apoDll" }
$manifestOutput = @(& $ManifestToolPath "-inputresource:$apoDll;#2" '-out:NUL' 2>&1 |
    ForEach-Object { [string]$_ })
$manifestExitCode = $LASTEXITCODE
if ($manifestExitCode -eq 0) {
    throw 'The APO DLL contains an embedded RT_MANIFEST resource. Protected AudioDG must not load this binary.'
}
if (($manifestOutput -join "`n") -notmatch '(?i)c101008c') {
    throw "Unable to verify that the APO DLL has no embedded manifest (mt.exe exit code $manifestExitCode):`n$($manifestOutput -join "`n")"
}

if ([string]::IsNullOrWhiteSpace($OutputRoot)) {
    $OutputRoot = Join-Path $buildRootFull ('apo-component-packages\' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
}
$outputFull = [System.IO.Path]::GetFullPath($OutputRoot)
if (Test-Path -LiteralPath $outputFull) { throw "Refusing to overwrite package output: $outputFull" }

$profiles = @(
    @{ Name = 'windows-10-x64'; ApoInf = 'SystemGainApo_Win10.inf'; Os = '10_VB_X64'; RuleVersion = '10.0.17763'; MinimumWindowsBuild = 19041; ComponentClass = 'SoftwareComponent' },
    @{ Name = 'windows-11-x64'; ApoInf = 'SystemGainApo_Win11.inf'; Os = '10_CO_X64,10_NI_X64,10_GE_X64'; RuleVersion = '10.0.22000'; MinimumWindowsBuild = 22000; ComponentClass = 'AudioProcessingObject' }
)
New-Item -ItemType Directory -Path $outputFull -Force | Out-Null
foreach ($profile in $profiles) {
    $packageDirectory = Join-Path $outputFull $profile.Name
    New-Item -ItemType Directory -Path $packageDirectory | Out-Null
    Copy-Item -LiteralPath (Join-Path $packageSource 'AudioDeviceExtension.inf') -Destination $packageDirectory
    Copy-Item -LiteralPath (Join-Path $packageSource $profile.ApoInf) -Destination (Join-Path $packageDirectory 'MeetingAudioNormalizerSystemGainAPO.inf')
    Copy-Item -LiteralPath $apoDll -Destination $packageDirectory
    $infPaths = @(
        (Join-Path $packageDirectory 'AudioDeviceExtension.inf'),
        (Join-Path $packageDirectory 'MeetingAudioNormalizerSystemGainAPO.inf')
    )
    $infOutput = @(& $InfVerifPath /w /rulever $profile.RuleVersion @infPaths 2>&1 | ForEach-Object { [string]$_ })
    $infExitCode = $LASTEXITCODE
    if ($infExitCode -ne 0) {
        throw "InfVerif /w failed for $($profile.Name) with exit code ${infExitCode}:`n$($infOutput -join "`n")"
    }
    $dashboardInfOutput = @(& $InfVerifPath /h /v @infPaths 2>&1 | ForEach-Object { [string]$_ })
    $dashboardInfExitCode = $LASTEXITCODE
    if ($dashboardInfExitCode -ne 0) {
        throw "InfVerif /h failed for $($profile.Name) with exit code ${dashboardInfExitCode}. The INF is not ready for Hardware Dev Center validation:`n$($dashboardInfOutput -join "`n")"
    }
    $dashboardInfOutput | ForEach-Object { Write-Output $_ }
    & $Inf2CatPath "/driver:$packageDirectory" "/os:$($profile.Os)" /verbose
    if ($LASTEXITCODE -ne 0) { throw "Inf2Cat failed for $($profile.Name). Package sources remain under '$outputFull'." }

    $extensionInfName = 'AudioDeviceExtension.inf'
    $componentInfName = 'MeetingAudioNormalizerSystemGainAPO.inf'
    $extensionCatalogName = 'MeetingAudioNormalizerAudioExtension.cat'
    $componentCatalogName = 'MeetingAudioNormalizerSystemGainAPO.cat'
    $packageFiles = @(Get-ChildItem -LiteralPath $packageDirectory -File |
        Sort-Object Name | ForEach-Object {
            [ordered]@{
                Name = $_.Name
                Sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
            }
        })
    $fileHashes = @{}
    foreach ($packageFile in $packageFiles) {
        $fileHashes[$packageFile.Name] = $packageFile.Sha256
    }
    foreach ($requiredName in @($extensionInfName, $componentInfName,
            $extensionCatalogName, $componentCatalogName, 'MeetingAudioNormalizerSystemGainAPO.dll')) {
        if (-not $fileHashes.ContainsKey($requiredName)) {
            throw "The generated package is missing a required file: $requiredName"
        }
    }
    $manifest = [ordered]@{
        SchemaVersion = 1
        Profile = $profile.Name
        Architecture = 'amd64'
        MinimumWindowsBuild = $profile.MinimumWindowsBuild
        ComponentClass = $profile.ComponentClass
        DriverVersion = '1.0.2.1'
        PackageState = 'UnsignedCandidate'
        ComponentHardwareId = 'SWC\VEN_MAN&CID_SYSTEM_GAIN_APO'
        ApoClsid = '{5942E524-E2ED-4EAB-A5B7-9B2587240838}'
        Extension = [ordered]@{
            InfName = $extensionInfName
            InfSha256 = $fileHashes[$extensionInfName]
            CatalogName = $extensionCatalogName
            CatalogSha256 = $fileHashes[$extensionCatalogName]
        }
        Component = [ordered]@{
            InfName = $componentInfName
            InfSha256 = $fileHashes[$componentInfName]
            CatalogName = $componentCatalogName
            CatalogSha256 = $fileHashes[$componentCatalogName]
        }
        Files = $packageFiles
    }
    $manifestPath = Join-Path $packageDirectory 'APO-PACKAGE-MANIFEST.json'
    $manifest | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $manifestPath -Encoding UTF8

    $hashRows = @(Get-ChildItem -LiteralPath $packageDirectory -File | ForEach-Object {
        $hash = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
        [pscustomobject]@{ Profile = $profile.Name; File = $_.Name; Sha256 = $hash }
    })
    $hashRows | Export-Csv -LiteralPath (Join-Path $packageDirectory 'SHA256SUMS.csv') -NoTypeInformation -Encoding UTF8
    $null = & (Join-Path $PSScriptRoot 'verify_apo_component_package_manifest.ps1') `
        -PackageDirectory $packageDirectory
}

Write-Output "Unsigned componentized APO package catalogs generated under: $outputFull"
Write-Warning 'No package was installed, signed, or validated in AudioDG. This output is not a release package.'
