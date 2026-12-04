# Project139 — HDF / VHD Manager

Standalone Windows desktop application for creating, opening, inspecting, editing,
and saving hard-disk image files.

## Technology

- C++17
- Win32 API
- MSVC / Visual Studio
- CMake
- No dependency on Project131

## Supported image formats (planned)

- RAW HDF (512-byte logical sectors)
- VHD Fixed
- VHD Dynamic
- VHD Differencing

## Planned functionality

- Create, open, inspect, resize, and save disk images
- MBR and GPT partition inspection and editing
- LBA-based sector access
- HEX / ASCII sector editor and data search
- Parent-image validation and safe handling for differencing VHDs
- Explicit save operations and backup support

## Build

Run `build.bat` for an x64 Release build.

For an x86 Release build, run:

```bat
build.bat x86
```

The equivalent CMake commands are:

```powershell
cmake -S . -B build-x64 -A x64
cmake --build build-x64 --config Release
```

## Git helper scripts

- `update_from_git.bat` — updates the current clean `main` branch using fast-forward only.
  It stops if local changes are present.
- `build.bat [x86|x64]` — configures and builds the application.
- `sync_log_to_git.bat [path-to-log]` — stages, commits, and pushes a changed log file.
  Without an argument, it synchronizes `PROJECT_LOG.md`.

The scripts require Git and/or CMake to be installed and available in `PATH`.

## Current status

The current application contains the initial Win32 interface shell and placeholder
File menu actions. The RAW HDF / VHD image engine and actual disk editing operations
are not implemented yet.
