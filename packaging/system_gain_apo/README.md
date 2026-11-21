# Componentized APO package sources

These sources define separate driver packages for Windows 10 and Windows 11.
Windows 10 uses `Class=SoftwareComponent`; Windows 11 21H2 and later uses
`Class=AudioProcessingObject`. Both register the APO with device-relative
`HKR` keys and use the component ID `SWC\VEN_MAN&CID_SYSTEM_GAIN_APO`. The
extension INF adds the componentized CLSID to the Composite EFX list; that CLSID
is intentionally distinct from the legacy machine-wide APO CLSID.

`AudioDeviceExtension.inf` adds that component to candidate HDAUDIO,
INTELAUDIO, and Bluetooth A2DP audio families. Those compatible IDs identify
candidates; they do not mean that every vendor driver or endpoint has passed
runtime testing. Generic USB audio, Bluetooth HFP, virtual audio devices,
Windows 11 runtime, and non-default or multi-endpoint package isolation remain
unverified. The installer must inspect the package impact before changing a
device and refuse any scope it cannot isolate.

Run `tools/verify_apo_component_package.ps1` for source-level consistency
checks. `tools/build_apo_component_package.ps1` stages the Release APO DLL,
runs WDK INF tools, and writes unsigned catalogs under `build-vs`. It does not
install packages, change system policy, import certificates, or sign a
production driver. A generated catalog is not evidence that AudioDG loaded the
APO or that the endpoint gain works.

Formal driver publication still requires the OS-specific Microsoft signing
path and device-specific HLK/compatibility evidence. See the development plan
for the remaining install, rollback, runtime, and multi-device gates.
