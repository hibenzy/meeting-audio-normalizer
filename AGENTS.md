# Repository Guidelines

## Project Structure

- `src/` contains the C++20 implementation. Audio and process logic is under `src/audio/`; GUI and CLI entry points are in `src/gui_main.cpp` and `src/main.cpp`.
- `include/meeting_audio/` contains public headers shared by the applications and tests.
- `tests/` contains focused C++ tests for audio analysis, feedback control, normalization, process tracking, and settings persistence.
- `tools/` contains PowerShell validation helpers and the test tone source; `assets/` contains application artwork.
- `CMakeLists.txt` defines the CLI, GUI, tone-source, and test targets. Treat `build*/` and `dist/` as generated output, not source directories.

## Build, Test, and Development Commands

Use a Visual Studio Developer PowerShell or another shell with MSVC available. On this repository's current Windows setup, prefer the Visual Studio generator: the CMake 4.3 Ninja generator wrote a corrupted localized MSVC `/showIncludes` prefix and Ninja recorded zero header dependencies, which can leave stale objects after header changes.

```powershell
cmake -S . -B build-vs -G "Visual Studio 18 2026" -A x64 -DBUILD_TESTING=ON
cmake --build build-vs --config Debug --parallel
ctest --test-dir build-vs -C Debug --output-on-failure

cmake --build build-vs --config Release --parallel
ctest --test-dir build-vs -C Release --output-on-failure
```

For a Visual Studio generator, executables are under `build-vs\Debug` or `build-vs\Release`. Run the Release CLI self-test with `.\build-vs\Release\meeting_normalizer.exe self-test`. Device-level validation requires a default playback device:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\validate_phase1.ps1
```

## Coding Style and Naming

Use C++20, four-space indentation, braces consistent with nearby code, and clear `snake_case` file names. Use PascalCase for types and lower-case descriptive names for functions and variables. Keep warnings enabled (`/W4`) and preserve Windows/MSVC compatibility. Match existing UTF-8 handling in GUI-related files.

## Testing Guidelines

Add or update a focused test in `tests/` for behavior changes, using the existing `*_tests.cpp` naming pattern. Build with `BUILD_TESTING=ON` and run the full CTest suite before submitting. The deterministic `self-test` does not require an audio device; the PowerShell validation exercises real WASAPI behavior and does.

## Commits and Pull Requests

This repository has no committed Git history yet, so no established commit convention can be inferred. Use short imperative subjects, for example `Fix session volume restoration`, and keep each commit focused. Pull requests should explain the behavioral change, list verification commands and results, note Windows/audio-device requirements, and include screenshots or reproduction details for GUI changes.

## Configuration and Release Notes

Do not commit user-specific `MeetingAudioNormalizer.settings` files or generated binaries. Update `include/meeting_audio/version.h` and the user-facing documentation when changing the release version. Confirm Release builds and CTest pass before updating `dist/` packages.
