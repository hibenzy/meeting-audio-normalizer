param(
    [string]$PackageSource = (Join-Path $PSScriptRoot '..\packaging\system_gain_apo')
)

$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath $PackageSource).Path
$extensionPath = Join-Path $source 'AudioDeviceExtension.inf'
$win10Path = Join-Path $source 'SystemGainApo_Win10.inf'
$win11Path = Join-Path $source 'SystemGainApo_Win11.inf'
$expectedClsid = '{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}'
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
Assert-Contains $extension '(?m)^%Device\.ExtensionDesc%\s*=\s*DeviceExtension_Install,HDAUDIO\\FUNC_01\s*$' 'The extension must declare the HDAUDIO candidate family.'
Assert-Contains $extension '(?m)^%Device\.ExtensionDesc%\s*=\s*DeviceExtension_Install,INTELAUDIO\\FUNC_01\s*$' 'The extension must declare the INTELAUDIO candidate family.'
Assert-Contains $extension '(?m)^%Device\.BluetoothA2dpExtensionDesc%\s*=\s*BluetoothExtension_Install,BTHENUM\\\{0000110B-0000-1000-8000-00805F9B34FB\}\s*$' 'The extension must declare only the Bluetooth A2DP candidate profile.'
Assert-Contains $extension '(?m)^AddComponent\s*=\s*SystemGainApo,,SystemGainApo_Component\s*$' 'The extension must add the product APO child component.'
Assert-Contains $extension '(?m)^ComponentIDs\s*=\s*VEN_MAN&CID_SYSTEM_GAIN_APO\s*$' 'The extension component ID does not match the APO package.'
Assert-Contains $extension '(?m)^HKR,FX\\0,%PKEY_FX_Association%,,%KSNODETYPE_ANY%\s*$' 'The extension must create the endpoint effects association.'
if ($extension -match '(?i)Realtek|VEN_10EC|SUBSYS_') {
    throw 'The generic extension source must not contain vendor- or model-specific IDs.'
}

foreach ($profile in @(
        @{ Name = 'Windows 10'; Text = $win10; Class = 'SoftwareComponent'; Minimum = '19041' },
        @{ Name = 'Windows 11'; Text = $win11; Class = 'AudioProcessingObject'; Minimum = '22000' })) {
    Assert-Contains $profile.Text ("(?m)^Class\s*=\s*$($profile.Class)\s*$") "$($profile.Name) APO INF has the wrong class."
    Assert-Contains $profile.Text ("NTamd64\.10\.0\.\.\.$($profile.Minimum)") "$($profile.Name) APO INF has the wrong OS floor."
    Assert-Contains $profile.Text ([regex]::Escape("SWC\$expectedComponentId")) "$($profile.Name) APO INF has a different component ID."
    Assert-Contains $profile.Text ([regex]::Escape($expectedClsid)) "$($profile.Name) APO INF has a different COM CLSID."
    Assert-Contains $profile.Text ([regex]::Escape($expectedApoInterface)) "$($profile.Name) APO INF has a different primary APO interface."
    Assert-Contains $profile.Text '(?m)^HKR,Classes\\CLSID\\%SYSTEM_GAIN_APO_CLSID%\\InProcServer32,,0x00020000,%13%\\MeetingAudioNormalizerSystemGainAPO\.dll\s*$' "$($profile.Name) registration must use a package-local DLL and device-relative HKR key."
    Assert-Contains $profile.Text '(?m)^HKR,AudioEngine\\AudioProcessingObjects\\%SYSTEM_GAIN_APO_CLSID%,FriendlyName' "$($profile.Name) audio-engine registration must use HKR."
    if ($profile.Text -match '(?m)^HK(?:CR|LM),') {
        throw "$($profile.Name) APO INF must not create global COM or AudioEngine registrations."
    }
}

$headerPath = Join-Path $source '..\..\include\meeting_audio\system_gain_apo.h'
$headerPath = [System.IO.Path]::GetFullPath($headerPath)
$header = Get-Content -LiteralPath $headerPath -Raw
Assert-Contains $header '0x7bfb47e5,\s*0x40c2,\s*0x4798,\s*\{0x9d,\s*0xb5,\s*0xa8,\s*0xca,\s*0xb8,\s*0xbd,\s*0x74,\s*0x6b\}' 'The package CLSID does not match CLSID_SystemGainApo in the APO source.'

Write-Output 'APO component package source checks passed; device/runtime compatibility is not implied.'
