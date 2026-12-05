# Verification

## Test layers

| Layer | What it can establish |
| --- | --- |
| Portable policy tests | Deterministic behavior for synthetic RSSI and Windows session transitions |
| Windows CNG test | Production verifier behavior against a fixed P-256 test vector, invalid signatures and fresh challenges |
| Cross-build and package inspection | Source compiles for the target, package contains the expected files, and package size |
| Physical Windows PC and Android phone | LogonUI behavior, actual BLE traffic, phone state enforcement, proximity accuracy, latency and resource use |

## v0.1.2 phone biometric approval

The Windows x64 cross-build passed. All three executables extracted from the 262,332-byte installer matched the staged Windows binaries. The 639,476-byte Android 0.1.2 APK compiled for Android 15 and passed APK v3 signature verification. The simulated proximity and single-use Windows grant suites both passed. A host test independently checked 32 valid and 32 truncated DER signatures against the Android wire encoder.

The 278,210-byte Windows launcher built with NSIS 3.11. Its manifest opens it as the current user, and the three embedded x64 programs matched the original v0.1.2 installer byte for byte. The launcher and classic setup builds both compiled. Launching, approving elevation, installing, and removing the launcher on Windows still need a real-device test.

Physical Bluetooth pairing, the Android biometric prompt, Windows Credential Provider behavior, and sleep-to-unlock still need hardware validation.

## v0.1.1 UI update

| Artifact | v0.1.0 | v0.1.1 |
| --- | ---: | ---: |
| Windows installer | 260,041 bytes | 259,903 bytes |
| Windows settings executable | 117,760 bytes | 105,472 bytes |
| Android APK | 631,284 bytes | 631,284 bytes |

Both simulated policy tests passed again. The new Windows installer extracted successfully and matched the staged x64 binaries. The Windows service and Credential Provider match v0.1.0 apart from their PE build timestamps. The Android APK signature verified on the API 35 verification target. The Android background service and signing code are unchanged. Runtime measurements and physical-device validation are pending.

## v0.1.0 prototype build results

| Check | Result |
| --- | --- |
| Portable policy tests | 2 of 2 passed on Linux with GCC 14 |
| Protocol fixture | OpenSSL accepted the fixed signature and rejected it against a different challenge |
| Windows x64 Release cross-build | Provider DLL, service EXE and settings EXE linked using clang-cl 19 and Windows SDK 10.0.26100. All three have AMD64 PE headers. The provider exports `DllCanUnloadNow` and `DllGetClassObject`. |
| Windows CNG executable | Cross-compiled. Execution on Windows is pending. |
| Windows installer | 260,041 bytes. All three extracted payload binaries matched the staged build byte for byte. |
| Android APK | 631,284 bytes. |
| Physical devices | All physical device scenarios and runtime performance measurements are pending. |

## Run the tests

Run the portable tests from the repository root on a Linux or macOS C++20 host:

```sh
c++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -I . tests/proximity_test.cpp -o /tmp/nearkey-proximity-test
/tmp/nearkey-proximity-test
c++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -I . tests/unlock_grant_test.cpp -o /tmp/nearkey-unlock-grant-test
/tmp/nearkey-unlock-grant-test
```

The source tests use synthetic inputs. The Windows CNG test also uses a fixed public fixture and makes no BLE or LogonUI calls. For a standalone x64 Windows CNG test, use an x64 Visual Studio developer command prompt from the repository root:

```cmd
cl /nologo /std:c++20 /EHsc /I . tests\protocol_test.cpp windows\security\protocol.cpp bcrypt.lib /Fe:nearkey-protocol-test.exe
nearkey-protocol-test.exe
```

## Physical device acceptance

Start with a test Windows local account and confirm that its Windows password and, where enrolled, PIN work before enabling NearKey. Use the actual release binaries. Record the Windows build, BLE adapter and driver, Android version, phone model, sensitivity, and build identifier.

| Scenario | Expected result |
| --- | --- |
| Connect phone while Windows is unlocked, then approve | Settings show Connected only after the enrolled phone answers a fresh biometric challenge. No Windows credentials are submitted by this test. |
| Open the Windows sign-in screen after Win + L, then tap Unlock PC and approve | The script-free local sign-in runs through the NearKey Credential Provider. Record whether Windows requires a click on the NearKey tile. |
| Cancel or close the Android app during the biometric prompt | No new Windows sign-in grant is created. |
| Paired phone close with its screen off or at its lock screen | Windows stays locked. Try waking the phone while keeping its keyguard on screen. |
| Paired phone unlocked, across the room or beyond the wall | Windows stays locked at the chosen sensitivity. Test body shielding, pocket placement, and both sides of the wall. |
| A nearby enrolled phone is replaced by a different phone | Windows stays locked. Removing the pairing from either device also prevents NearKey unlock. |
| Press Win + L with the paired phone near and unlocked | Windows stays locked until you explicitly approve a new phone request. |
| Phone is locked during an unlock attempt | Run the transition at several offsets between starting biometric approval and the desktop becoming visible. Record any attempt that completes after the phone has locked and its timing. |
| Optional walk-away lock is enabled then disabled | When enabled, a qualifying departure locks the active desktop. When disabled, repeating the departure leaves the desktop unlocked. |
| Windows restarts, account signs out, switches user or connects over Remote Desktop | Check that NearKey does not sign in to a new session, unlock someone else's session, or authenticate a remote session. |
| Bluetooth disabled, phone service stopped, permission revoked, Windows service stopped, or phone restarts | Check that NearKey stops authorizing unlock, and verify fallback credentials remain usable. |
| Windows password changed | A stale enrolled password cannot authorize Windows logon. Verify Windows fallback and re-enrollment using the new password. |
| Windows or Android suspends and resumes | Wake the PC and open its sign-in screen. Verify that Bluetooth restarts, that a fresh biometric approval works, and that no old approval survives sleep. |
| Internet unavailable on both devices | Disable PC networking and phone Wi-Fi/mobile data while keeping Bluetooth available. Verify setup and unlock using only local communication. |
| Remove NearKey or revoke enrollment | Verify fallback on a fresh lock and sign-in, and check that NearKey can no longer authorize unlock. |

Use the desktop in its ordinary environment during testing. Run trials at sensitivity extremes, with multiple nearby BLE devices, at the intended desk and doorway, and with phones in both hand and pocket. Report the number of unintended unlocks, missed unlocks, and false walk-away locks alongside the trial counts. A sample with no unintended unlocks does not establish relay resistance.

## Performance measurements

| Target | Record |
| --- | --- |
| Windows installer under 5 MB | Exact final installer bytes, using 5,000,000 bytes as the cutoff |
| Android APK under 3 MB | Exact final signed APK bytes, using 3,000,000 bytes as the cutoff |
| Desktop RAM under 15 MB | Report idle and peak working set for NearKey background processes, plus the LogonUI working-set difference against a baseline. Keep private bytes as a separate figure. |
| Unlock ideally under 1 second | Measure from tapping Unlock PC to the Android prompt, and from successful biometric match to desktop visible. Record p50, p95 and failures separately for Win + L, wake from sleep, and final-click trials. |
| Minimal desktop CPU | Compare a 30-minute idle baseline to 30 minutes with NearKey enabled. Add a short approach/departure trace and report system-normalized CPU and wakeups, if captured. |
| Minimal Android battery use | Compare at least two matched overnight runs, with Bluetooth enabled in both and NearKey running only in the second. Keep other radios, location, charging, screen-off time, device position, and ambient conditions consistent. Log percentage or charge-counter change and battery statistics. |

On Windows, capture working sets before enrollment and during NearKey activity with Task Manager or PowerShell. Windows Performance Recorder can record CPU and power for analysis in Windows Performance Analyzer. [Working set documentation](https://learn.microsoft.com/en-us/windows/win32/procthread/process-working-set) · [Windows Performance Recorder](https://learn.microsoft.com/en-us/windows-hardware/test/wpt/windows-performance-recorder)

On Android, collect app and system metrics at the end of each matched interval. Do not leave a USB connection supplying power during the interval. [Android battery diagnostics](https://developer.android.com/tools/dumpsys#battery)

```sh
adb shell dumpsys batterystats --charged
```

Report release package sizes independently of runtime measurements. A Windows executable built on Linux still needs the physical device acceptance run above.
