# Componentized APO package sources

These sources define separate driver packages for Windows 10 and Windows 11.
Windows 10 uses `Class=SoftwareComponent`; Windows 11 21H2 and later uses
`Class=AudioProcessingObject`. Both register the APO with device-relative
`HKR` keys and use the component ID `SWC\VEN_MAN&CID_SYSTEM_GAIN_APO`. The
extension INF adds the componentized CLSID to the Composite EFX list; that CLSID
is intentionally distinct from the legacy machine-wide APO CLSID.

`AudioDeviceExtension.inf` contains three exact HDAUDIO profiles from the first
Windows 10 19044 baseline and one exact Intel SST profile from the second Win10
machine: Realtek 0298 subsystem 10280774, Intel Display Audio 280B subsystem
80860101, NVIDIA High Definition Audio 0083 subsystem 102807C0, and Realtek
0295 subsystem 103C84C3 (`INTELAUDIO`, Realtek driver 6.0.1.8515). The second
machine's schema 2 collector report could not provide its PnP parent inventory;
the exact ID and driver were cross-checked with a read-only `Get-PnpDevice`
query and remain an experimental package match until install/runtime tests.
They do not mean those devices or driver versions have passed runtime testing.
The extension installs the APO component under a matching audio parent but
does not attach it to the parent's shared effect interfaces. The selected
playback endpoint is associated later through its own MMDevice `FxProperties`
transaction, so sibling render/capture endpoints are not implicitly selected.
The same second machine also exposed a Bluetooth A2DP parent covered by the
generic candidate; it is unverified. Generic USB audio, Bluetooth HFP, virtual
audio devices, and Windows 11 runtime remain unverified.

Run `tools/verify_apo_component_package.ps1` for source-level consistency
checks. `tools/build_apo_component_package.ps1` stages the Release APO DLL,
runs WDK INF tools, and writes unsigned catalogs and an
`APO-PACKAGE-MANIFEST.json` under `build-vs`. The manifest and
`SHA256SUMS.csv` record profile metadata and file hashes;
`tools/verify_apo_component_package_manifest.ps1` checks their internal
consistency. These hashes do not establish package authenticity or Windows
trust. The script does not install packages, change system policy, import
certificates, or sign a production driver. A generated catalog is not evidence
that AudioDG loaded the APO or that the endpoint gain works.

Formal driver publication still requires the OS-specific Microsoft signing
path and device-specific HLK/compatibility evidence. See the development plan
for the remaining install, rollback, runtime, and multi-device gates.
