# Set up NearKey

## Install and pair

1. Confirm that your normal Windows password or PIN works. You need an **awake Windows 11 x64 PC** with a password-backed local Windows account and an **Android 15 or newer** phone with a secure screen lock.
2. Open the installers folder in the v0.1.1 local test bundle. Run `NearKey-Setup-x64-0.1.1.exe` on Windows and open `NearKey-android-0.1.1.apk` on your phone. Windows may flag the unsigned installer. Android may prompt you to allow APK installation from the app that opened the file.
3. Pair the devices using their Bluetooth settings. Verify that the pairing codes match. The PC should appear in the phone's saved devices. The bond must support Bluetooth LE.
4. Open NearKey on Android. Allow **Nearby devices**, select the paired PC, then tap **Start NearKey**. The phone shows a notification while NearKey runs. Start it again after a phone restart or if Android stops it.
5. Open **NearKey Settings** from the Windows Start menu. Paste the 128-character public key into **Phone key**. You can copy it from the phone or open the text file saved by the Android app and copy it from there. Enter your Windows local account password, check **I agree to enable experimental nearby unlocking**, and select **Save and enable**. Your PIN remains available for Windows sign-in.

## Updating from v0.1.0

Uninstall the earlier Windows prototype and Android app before installing the new packages. The v0.1.1 APK has a different test signing certificate, so Android requires a fresh installation. Copy the new phone key to Windows and enroll again.

## Try an unlock

1. Keep the unlocked phone beside the signed-in PC for several seconds, so NearKey can verify it and establish a baseline.
2. Enable **Lock when the phone leaves range**. Move away with the phone and wait for Windows to lock.
3. Return with the phone unlocked. If the wallpaper is still covering the Windows sign-in screen, bring up the sign-in screen with the phone locked, then unlock it while nearby. Windows may require a sign-in click. NearKey offers one short-lived sign-in submission per lock cycle.
4. With the phone at the desk, press **Win + L** and check that Windows stays locked. NearKey requires sustained weaker signal from the verified phone followed by its return. If the signal vanished before any weaker readings could be observed, use your regular PIN or password.

## Calibrate or remove

- In NearKey Settings, choose a sensitivity that works at the desk. Test with the phone in your hand, in your pocket, and across nearby walls. Values closer to zero require a stronger signal. See [Bluetooth and proximity](proximity.md).
- If the devices are paired but setup fails, check that both radios support a Bluetooth LE bond and that the phone shows NearKey as running. Some device combinations support Bluetooth Classic pairing without establishing the LE bond NearKey needs.
- NearKey works with an existing locked local console session. First sign-in after boot or sign-out, Remote Desktop, and Microsoft, domain and Entra account sign-in are outside this prototype.
- To stop using NearKey, select **Disable NearKey** in NearKey Settings. Stop the Android app from its notification or in the app. Uninstall the Windows program through **Settings → Apps → Installed apps**. Use the built-in Windows sign-in options if NearKey is unavailable.
