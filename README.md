# Project139 — HDF / VHD Manager

Standalone Windows desktop application for creating, opening, inspecting, editing,
and saving hard-disk image files.

## Technology

- C++17
- Win32 API
- MSVC / Visual Studio
- CMake
- No dependency on Project131

## Supported image formats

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

Open the repository folder in Visual Studio with CMake support, or run:

```powershell
cmake -S . -B build
cmake --build build --config Release
```

The current commit contains only the initial Win32 application shell.
The image engine and editing features are not implemented yet.
