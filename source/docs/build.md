# Build NearKey

## Windows 11 x64

Install Visual Studio 2022 Build Tools with **Desktop development with C++**, Windows SDK 10.0.26100 or newer with C++/WinRT headers, CMake 3.22 or newer, and NSIS 3.08 or newer. Use an x64 developer PowerShell in the source directory.

```powershell
cmake -S . -B build/windows -A x64
cmake --build build/windows --config Release --parallel
ctest --test-dir build/windows -C Release --output-on-failure
$payload = Join-Path $PWD 'stage'
cmake --install build/windows --config Release --prefix "$payload"
New-Item -ItemType Directory -Force dist | Out-Null
$output = Join-Path $PWD 'dist\NearKey-Setup-x64-0.1.2.exe'
makensis "/DPAYLOAD_DIR=$payload" "/DOUTPUT_FILE=$output" installer/NearKey.nsi
```

To build the one-EXE launcher using the same Windows payload, run:

```powershell
$launcher = Join-Path $PWD 'dist\NearKey.exe'
makensis /DNEARKEY_LAUNCHER "/DPAYLOAD_DIR=$payload" "/DOUTPUT_FILE=$launcher" installer/NearKey.nsi
```

Both Windows packages include the service, provider and settings executables. Windows runtime libraries are linked statically. The installer registers an additional Credential Provider and installs a LocalSystem service. The prototype installer is unsigned. Sign a distributed Windows release with your own publisher certificate.

Use a separate build directory if switching between generators. For a Linux cross-build with a Windows SDK and clang-cl toolchain, use a Windows-targeting CMake toolchain and replace the NSIS `/D` flag with `-D`. A successful cross-build does not exercise Windows or Bluetooth APIs.

## Android

Install JDK 17, the Android SDK (platform 35 and build-tools 35.0.0), and Gradle 8.9. Set `ANDROID_HOME` to the SDK directory. From the source directory run:

```sh
cd android
gradle --no-daemon :app:assembleDebug
```

Gradle writes `app/build/outputs/apk/debug/app-debug.apk`. The debug build type uses a test signature and disables app debugging. To distribute an update, sign the new APK with the same signing key as the preceding installation. The prototype signing key is excluded from source. An APK signed with a different key requires uninstalling the prototype first, which removes its Keystore key and requires Windows reenrollment.

The first Android build downloads Android Gradle Plugin 8.7.3 and Kotlin 2.0.21. The installed app has no Internet permission.

## Portable tests

```sh
cmake -S . -B build/portable
cmake --build build/portable
ctest --test-dir build/portable --output-on-failure
```

These checks run the simulated RSSI and unlock-grant suites. The Windows CMake build additionally compiles a CNG verifier test. See [verification](verification.md) for the difference between these checks and hardware validation.
