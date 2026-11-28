# ProTracker 4.1 Project Rules & Workspace Context

## Project Overview
This workspace hosts the native ports of Amiga ProTracker 4.1:
1. **Windows Desktop Port** (`protracker4_cpp` / `ProTracker41_Native.exe`):
   - C++17 + Win32 GDI + WaveOut (48kHz 16-bit stereo)
   - Real-time oscilloscope, LED VU meters, 5 visualizer modes, full Amiga bit-exact font and ILBM assets
2. **Android Mobile Port** (`protracker4_android` / `ProTracker41_Android.apk`):
   - C++17 + SDL2 + OpenSLES + Java JNI
   - Dual architecture support: `arm64-v8a` and `armeabi-v7a`
   - Scoped Storage handling (`MANAGE_EXTERNAL_STORAGE`)
   - Complete unfiltered Disk Op file browser with click-to-load for modules and samples (.wav, IFF 8SVX, raw PCM)
   - Android SAF folder picker (`[PICK FOLDER]`) and quick path navigation presets

## Build Environments
- **Windows Port**:
  ```powershell
  cmake -S "protracker4_cpp" -B "protracker4_cpp/build"
  cmake --build "protracker4_cpp/build" --config Release
  Copy-Item -Force "protracker4_cpp/build/Release/ProTracker41_Native.exe" "ProTracker41_Native.exe"
  ```
- **Android Port**:
  ```powershell
  powershell -ExecutionPolicy Bypass -File "protracker4_android\build_apk.ps1"
  ```
  Installed Android toolchain locations:
  - NDK: `C:\Android\ndk\25.2.9519653`
  - Java: `C:\Android\JAVA\bin`
  - Build Tools: `C:\Android\build-tools\36.0.0`
  - Platform: `C:\Android\platforms\android-36\android.jar`
  - CMake: `C:\Android\cmake\3.22.1\bin\cmake.exe`
  - Ninja: `C:\Android\cmake\3.22.1\bin\ninja.exe`
