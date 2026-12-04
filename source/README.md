# NearKey

NearKey is a lightweight, offline utility designed to unlock an already signed-in Windows PC when its paired Android phone is nearby and unlocked. It also offers optional walk-away locking and adjustable Bluetooth sensitivity. The built-in Windows PIN and password options stay available.

**v0.1.1 is an early prototype.** The builds and simulated tests have been checked. Automatic unlock, Bluetooth compatibility and runtime performance still need testing on a physical PC and phone.

## Download

The v0.1.1 local test bundle includes the Windows installer and Android APK in the installers folder.

| Device | Requirements |
| --- | --- |
| PC | Windows 11 x64, an awake PC with Bluetooth LE, and a password-backed local Windows account |
| Phone | Android 15 or later, a secure screen lock, and support for Bluetooth LE advertising |

The Windows installer is unsigned and requires administrator approval. The APK uses a prototype signing certificate.

## Quick start

1. Install NearKey on both devices, then pair them in Windows and Android Bluetooth settings.
2. On Android, open **NearKey**, allow **Nearby devices**, select the PC, and tap **Start NearKey**.
3. In **NearKey Settings** on the PC, enter the phone's public key and your local Windows account password. Check the experimental unlock box and select **Save and enable**.
4. With Windows signed in, keep the unlocked phone beside it for a few seconds. To test a return, enable **Lock when the phone leaves range**, walk away, then come back with the phone unlocked.

See the [setup guide](docs/setup.md) for the first test, pairing troubleshooting, manual locking and removal.

## How it works

1. Windows estimates proximity from filtered Bluetooth signal readings and sends a fresh random challenge to the paired phone.
2. The Android app checks that the phone is awake and unlocked. It signs the challenge with an Android Keystore key that requires an unlocked device.
3. Windows verifies the signature against the enrolled public key. A short-lived approval lets the NearKey Credential Provider submit the local password to normal Windows sign-in. Windows may require a sign-in click.

The password is encrypted on the PC using Windows DPAPI and never travels over Bluetooth. After **Win + L**, NearKey requires an observed departure and return before trying again. Bluetooth signal strength estimates proximity and offers no relay-resistant distance measurement.

[Build from source](docs/build.md) · [Verification](docs/verification.md) · [Security](docs/security.md) · [MIT License](LICENSE)
