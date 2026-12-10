# Voice-band measurement

The advanced settings let the user adjust the band-pass measurement used to reduce the influence of low-frequency noise on automatic level control.

## Behavior

- Enabled by default in the GUI for new settings. Its default range is 150–4,000 Hz. The user can set each cutoff from 50 to 20,000 Hz, with the low cutoff strictly below the high cutoff.
- The general analyzer API remains full-band by default unless the caller supplies enabled voice-band settings.
- Uses a fourth-order Butterworth band-pass before both RMS and K-weighted LUFS measurement. Filter state is retained across capture packets.
- Applies only to the analysis copy. Captured playback audio is not filtered, equalized, or otherwise modified.
- This is frequency selection, not voice activity detection or speech recognition. Music, noise, and other sound inside the selected band also affect the measurement.
- The three-second target probe and the continuous controller share the same setting. Re-run the probe after changing the band because the measured level and target calibration have changed.

The setting is saved in the version 9 preset fields `voice_band_enabled`, `voice_band_low_hz`, and `voice_band_high_hz`. Presets that omit these fields use the current GUI defaults. Existing saved values, including the previous disabled 1,000–4,000 Hz preset, continue to load as written.

## Verification

Release CTest covers synthetic 2 kHz in-band signal mixed with a much stronger 100 Hz tone, verifying that the in-band RMS/LUFS readings remain stable and the low-frequency-only measurement is strongly attenuated. Tests also cover a cutoff at/above Nyquist, preset round-trip, invalid ranges, and legacy defaults.

GUI Release build succeeded. Screenshot-based inspection of the settings dialog was attempted, but the local Windows capture channel timed out; visual confirmation and A/B testing with a real meeting application remain outstanding.
