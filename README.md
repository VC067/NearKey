# NearKey

NearKey lets an enrolled Android phone approve sign-in to an already signed-in but locked Windows desktop over Bluetooth. Wake the PC, open the Windows sign-in screen, tap **Unlock PC** on the phone, and approve with biometrics.

**v0.1.2 is a test build.** The desktop setup now verifies a live connection and shows the result. Bluetooth pairing, biometric approval, and sleep-to-unlock still need a test on your PC and phone.

## Requirements

- Windows 11 x64 with Bluetooth LE and a password-backed local Windows account.
- Android 15 or newer, Bluetooth LE advertising, and an enrolled Android Class 3 biometric, typically a fingerprint.
- An existing Bluetooth bond between the phone and PC. NearKey works offline.

## Downloads

| Platform | v0.1.2 download |
| --- | --- |
| Windows 11 x64 | [NearKey.exe](https://github.com/VC067/NearKey/releases/download/v0.1.2/NearKey.exe) |
| Windows 11 x64 · classic setup | [NearKey-Setup-x64-0.1.2.exe](https://github.com/VC067/NearKey/releases/download/v0.1.2/NearKey-Setup-x64-0.1.2.exe) |
| Android 15+ | [NearKey-android-0.1.2.apk](https://github.com/VC067/NearKey/releases/download/v0.1.2/NearKey-android-0.1.2.apk) |

If you installed v0.1.1, uninstall both older apps before installing v0.1.2. The Android test signing certificate changed, so enroll the new phone key.

[START-HERE.txt](START-HERE.txt) · [Installer checksums](SHA256SUMS.txt)

## Quick start

1. Open **NearKey.exe**, select **Enable Windows unlock**, and approve the administrator prompt. Install the Android APK and pair the two devices in Bluetooth settings.
2. Open NearKey on Android and use **Choose computer** to select the paired PC.
3. In **NearKey Settings** on Windows, paste the phone's public key, enter the local Windows account password, and select **Connect phone**.
4. While Windows is still signed in, tap **Unlock PC** on the phone and approve. Wait for **Connected** in Windows settings.
5. Test **Win + L** first. Open the Windows sign-in screen, tap **Unlock PC** again, and approve. Repeat the same steps after sleep. If Windows presents a **NearKey** sign-in button after approval, select it.

Windows can still accept your normal PIN or password. NearKey keeps the enrolled password encrypted on the PC and uses the built-in Windows sign-in pipeline. Each phone approval uses a fresh challenge and is valid for a single sign-in. Bluetooth signal strength offers an approximate proximity estimate.

[Full setup and test guide](source/docs/setup.md) · [Build from source](source/docs/build.md) · [Verification](source/docs/verification.md) · [Security](source/docs/security.md) · [MIT License](source/LICENSE)
