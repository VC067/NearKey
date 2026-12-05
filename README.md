# NearKey

NearKey lets your Android phone approve an unlock for your Windows PC over Bluetooth. On the Windows sign-in screen, select **Use phone fingerprint**. Tap the request on your phone and approve with its built-in biometric prompt.

**v0.1.3 is a prerelease for testing.** The Windows sign-in flow, Bluetooth and biometric approval still need end-to-end testing on physical devices.

## Requirements

- Windows 11 x64 with Bluetooth LE and a password-backed local Windows account.
- Android 15 or newer, Bluetooth LE advertising, and an enrolled Android Class 3 biometric, typically a fingerprint.
- An existing Bluetooth bond between the phone and PC. NearKey works offline.

## Downloads

| Platform | v0.1.3 download |
| --- | --- |
| Windows 11 x64 | [NearKey.exe](https://github.com/VC067/NearKey/releases/download/v0.1.3/NearKey.exe) |
| Android 15+ | [NearKey-android-0.1.3.apk](https://github.com/VC067/NearKey/releases/download/v0.1.3/NearKey-android-0.1.3.apk) |

Upgrading from an earlier prerelease? Remove NearKey on Windows using the launcher or **Installed apps**. Uninstall the old Android app before installing this APK, then re-enroll the phone. The Android test signing certificate changed.

[START-HERE.txt](START-HERE.txt) · [Installer checksums](SHA256SUMS.txt)

## Quick start

1. Open **NearKey.exe**, select **Enable Windows unlock**, and approve the administrator prompt. Install the Android APK and pair the two devices in Bluetooth settings.
2. Open NearKey on Android and use **Choose computer** to select the paired PC.
3. In **NearKey Settings** on Windows, paste the phone's public key, enter the local Windows account password, and select **Connect phone**.
4. While Windows is still signed in, tap **Unlock PC** on the phone and approve. Wait for **Connected** in Windows settings.
5. On Android, enable **Allow requests from Windows** and allow notifications. Press **Win + L** on the PC, open **Sign-in options**, and choose **Use phone fingerprint**. Select **Send request to phone**, tap the Android notification, and approve. Test sleep and wake after this works.

Windows can still accept your normal PIN or password. NearKey keeps the enrolled password encrypted on the PC and uses the built-in Windows sign-in pipeline. Each phone approval uses a fresh challenge and is valid for a single sign-in. Bluetooth signal strength offers an approximate proximity estimate.

[Full setup and test guide](source/docs/setup.md) · [Build from source](source/docs/build.md) · [Verification](source/docs/verification.md) · [Security](source/docs/security.md) · [MIT License](source/LICENSE)
