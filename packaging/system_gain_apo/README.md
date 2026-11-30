# Componentized APO package sources

These sources define separate driver packages for Windows 10 and Windows 11.
Windows 10 uses `Class=SoftwareComponent`; Windows 11 21H2 and later uses
`Class=AudioProcessingObject`. Both register the APO with device-relative
`HKR` keys and use the component ID `SWC\VEN_MAN&CID_SYSTEM_GAIN_APO`. The
extension INF adds the componentized CLSID to the Composite EFX list; that CLSID
is intentionally distinct from the legacy machine-wide APO CLSID.

`AudioDeviceExtension.inf` contains three exact HDAUDIO profiles from the first
Windows 10 19044 baseline and two exact profiles from the second Win10 machine:
Realtek 0298 subsystem 10280774, Intel Display Audio 280B subsystem 80860101,
NVIDIA High Definition Audio 0083 subsystem 102807C0, Realtek 0295 subsystem
103C84C3 (`INTELAUDIO`, Realtek driver 6.0.1.8515), and XinYi Stereo Bluetooth
A2DP (`BTHENUM` VID 105D6 / PID 000A, Microsoft driver 10.0.19041.1). The
initial schema 2 report from the second machine had incomplete PnP inventory.
After per-endpoint retry was added, a refreshed report captured PnP ancestry
for all eight active endpoints and identified the default XinYi A2DP profile.
Both new profiles remain experimental package matches: the Realtek and XinYi
endpoints each have an existing effect chain with unverified third-party APOs,
so neither is install-ready or runtime-validated.
The extension installs the APO component under a matching audio parent but
does not attach it to the parent's shared effect interfaces. The selected
playback endpoint is associated later through its own MMDevice `FxProperties`
transaction, so sibling render/capture endpoints are not implicitly selected.
Only the observed XinYi A2DP VID/PID is included. Other Bluetooth A2DP devices
must provide their own baseline and exact profile before they become install
candidates. Generic USB audio, Bluetooth HFP, virtual audio devices, and
Windows 11 runtime remain unverified.

Run `tools/verify_apo_component_package.ps1` for source-level consistency
checks. `tools/build_apo_component_package.ps1` stages the Release APO DLL,
runs x64 Windows SDK `mt.exe` to reject an embedded RT_MANIFEST in the APO DLL,
runs WDK `InfVerif /w` and Hardware Dev Center `InfVerif /h` checks for each
OS profile, then writes unsigned catalogs and an
`APO-PACKAGE-MANIFEST.json` under `build-vs`. The manifest and
`SHA256SUMS.csv` record profile metadata and file hashes;
`tools/verify_apo_component_package_manifest.ps1` checks their internal
consistency. These hashes do not establish package authenticity or Windows
trust. The script does not install packages, change system policy, import
certificates, or sign a production driver. A generated catalog is not evidence
that AudioDG loaded the APO or that the endpoint gain works.

Use a WDK that supports `InfVerif /h` (the verified build environment uses
WDK 10.0.26100.0 or later). The Win10 APO INF includes an intentionally empty
Win11 model section so the `SoftwareComponent` package is excluded on build
22000 and later; those systems use the separate `AudioProcessingObject` INF.

Formal driver publication still requires the OS-specific Microsoft signing
path and device-specific HLK/compatibility evidence. See the development plan
for the remaining install, rollback, runtime, and multi-device gates.
