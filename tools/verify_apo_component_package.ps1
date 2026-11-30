param(
    [string]$PackageSource = (Join-Path $PSScriptRoot '..\packaging\system_gain_apo')
)

$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath $PackageSource).Path
$extensionPath = Join-Path $source 'AudioDeviceExtension.inf'
$win10Path = Join-Path $source 'SystemGainApo_Win10.inf'
$win11Path = Join-Path $source 'SystemGainApo_Win11.inf'
$expectedClsid = '{5942E524-E2ED-4EAB-A5B7-9B2587240838}'
$expectedComponentId = 'VEN_MAN&CID_SYSTEM_GAIN_APO'
$expectedApoInterface = '{FD7F2B29-24D0-4B5C-B177-592C39F9CA10}'

foreach ($path in @($extensionPath, $win10Path, $win11Path)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required component package INF is missing: $path"
    }
}

$extension = Get-Content -LiteralPath $extensionPath -Raw
$win10 = Get-Content -LiteralPath $win10Path -Raw
$win11 = Get-Content -LiteralPath $win11Path -Raw

function Assert-Contains([string]$Text, [string]$Pattern, [string]$Message) {
    if ($Text -notmatch $Pattern) { throw $Message }
}

Assert-Contains $extension '(?m)^Class\s*=\s*Extension\s*$' 'The device extension must use the Extension class.'
$expectedParentHardwareIds = @(
    'HDAUDIO\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774',
    'HDAUDIO\FUNC_01&VEN_8086&DEV_280B&SUBSYS_80860101',
    'HDAUDIO\FUNC_01&VEN_10DE&DEV_0083&SUBSYS_102807C0',
    'INTELAUDIO\FUNC_01&VEN_10EC&DEV_0295&SUBSYS_103C84C3',
    'BTHENUM\{0000110B-0000-1000-8000-00805F9B34FB}_VID&000105D6_PID&000A',
    'HDAUDIO\FUNC_01',
    'INTELAUDIO\FUNC_01'
)
foreach ($hardwareId in $expectedParentHardwareIds) {
    $pattern = '(?m)^%Device\.ExtensionDesc\.[A-Za-z0-9]+%\s*=\s*DeviceExtension_Install,' +
        [regex]::Escape($hardwareId) + '\s*$'
    Assert-Contains $extension $pattern "The package is missing its explicit parent hardware profile: $hardwareId"
}
$deviceMatchLines = @($extension -split "`r?`n" | Where-Object { $_ -match '^%Device\..*=\s*[^,]+,[^,]+\s*$' })
if ($deviceMatchLines.Count -ne 7) {
    throw 'The extension must declare exactly the observed exact profiles and reviewed HDAUDIO/INTELAUDIO candidates.'
}
Assert-Contains $extension '(?m)^AddComponent\s*=\s*SystemGainApo,,SystemGainApo_Component\s*$' 'The extension must add the product APO child component.'
Assert-Contains $extension '(?m)^ComponentIDs\s*=\s*VEN_MAN&CID_SYSTEM_GAIN_APO\s*$' 'The extension component ID does not match the APO package.'
if ($extension -match '(?i)AddInterface|PKEY_CompositeFX_EndpointEffectClsid|HKR,FX\\0|DeviceExtensions\.I\.APO') {
    throw 'The parent-scoped extension must not associate the APO with effects; selected-endpoint FxProperties are applied by the journaled endpoint transaction.'
}
if ($extension -match '(?im)^%Device\.ExtensionDesc\.[A-Za-z0-9]+%\s*=\s*DeviceExtension_Install,USB\\Class_') {
    throw 'The extension must use VID/PID-specific USB profiles; generic USB class IDs fail Inf2Cat signability.'
}

foreach ($profile in @(
        @{ Name = 'Windows 10'; Text = $win10; Class = 'SoftwareComponent'; Minimum = '19041' },
        @{ Name = 'Windows 11'; Text = $win11; Class = 'AudioProcessingObject'; Minimum = '22000' })) {
    Assert-Contains $profile.Text ("(?m)^Class\s*=\s*$($profile.Class)\s*$") "$($profile.Name) APO INF has the wrong class."
    Assert-Contains $profile.Text ("NTamd64\.10\.0\.\.\.$($profile.Minimum)") "$($profile.Name) APO INF has the wrong OS floor."
    Assert-Contains $profile.Text ([regex]::Escape("SWC\$expectedComponentId")) "$($profile.Name) APO INF has a different component ID."
    Assert-Contains $profile.Text '(?m)^DriverVer\s*=\s*\d{1,2}/\d{1,2}/\d{4},1\.0\.2\.0\s*$' "$($profile.Name) APO INF must use the current component package version."
    Assert-Contains $profile.Text ([regex]::Escape($expectedClsid)) "$($profile.Name) APO INF has a different COM CLSID."
    Assert-Contains $profile.Text ([regex]::Escape($expectedApoInterface)) "$($profile.Name) APO INF has a different primary APO interface."
    Assert-Contains $profile.Text '(?m)^HKR,Classes\\CLSID\\%SYSTEM_GAIN_APO_CLSID%\\InProcServer32,,0x00020000,%13%\\MeetingAudioNormalizerSystemGainAPO\.dll\s*$' "$($profile.Name) registration must use a package-local DLL and device-relative HKR key."
    Assert-Contains $profile.Text '(?m)^HKR,AudioEngine\\AudioProcessingObjects\\%SYSTEM_GAIN_APO_CLSID%,FriendlyName' "$($profile.Name) audio-engine registration must use HKR."
    if ($profile.Text -match '(?m)^HK(?:CR|LM),') {
        throw "$($profile.Name) APO INF must not create global COM or AudioEngine registrations."
    }
}

Assert-Contains $win10 '(?m)^%MfgName%\s*=\s*ApoComponents,NTamd64\.10\.0\.\.\.19041,NTamd64\.10\.0\.\.\.22000\s*$' 'The Win10 APO INF must route Win11 to its explicit exclusion section.'
$win10Sections = [regex]::Matches($win10, '(?ms)^\[(?<name>[^\]]+)\]\s*(?<body>.*?)(?=^\[|\z)')
$win11Exclusion = @($win10Sections | Where-Object { $_.Groups['name'].Value -eq 'ApoComponents.NTamd64.10.0...22000' }) | Select-Object -First 1
if ($null -eq $win11Exclusion) {
    throw 'The Win10 APO INF must contain the empty Win11 exclusion section required by current WHQL validation.'
}
$win11ExclusionEntries = @($win11Exclusion.Groups['body'].Value -split "`r?`n" |
    Where-Object { $_.Trim().Length -gt 0 -and -not $_.Trim().StartsWith(';') })
if ($win11ExclusionEntries.Count -gt 0) {
    throw 'The Win10 APO INF Win11 exclusion section must remain empty so this package cannot match on Win11.'
}

$headerPath = Join-Path $source '..\..\include\meeting_audio\system_gain_apo.h'
$headerPath = [System.IO.Path]::GetFullPath($headerPath)
$header = Get-Content -LiteralPath $headerPath -Raw
Assert-Contains $header 'CLSID_SystemGainApoComponentized\s*=\s*\{\s*0x5942e524,\s*0xe2ed,\s*0x4eab,\s*\{0xa5,\s*0xb7,\s*0x9b,\s*0x25,\s*0x87,\s*0x24,\s*0x08,\s*0x38\}' 'The package CLSID does not match CLSID_SystemGainApoComponentized in the APO source.'

Write-Output 'APO component package source checks passed; device/runtime compatibility is not implied.'
