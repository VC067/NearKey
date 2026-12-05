# Set up and test NearKey

## Before installing

Use Windows 11 x64 with Bluetooth LE and a password-backed **local Windows account**. Confirm your normal Windows PIN or password works. The phone needs Android 15 or newer, support for BLE advertising, and an enrolled strong biometric such as a supported fingerprint.

If you installed v0.1.1 or earlier, uninstall NearKey on Windows and Android before installing both v0.1.2 packages. This Android build uses a different test signing certificate and a new biometric key. Bluetooth pairing in the operating systems can stay in place.

## Connect once

1. Download **NearKey.exe** and the Android APK from the v0.1.2 prerelease. Open NearKey on the PC, select **Enable Windows unlock**, and approve the administrator prompt. The launcher is unsigned. Install the APK on your phone. Android may ask for installation permission for the app that opened it.
2. Pair the PC and phone from Windows and Android Bluetooth settings. Make sure both devices show the same pairing code. Put the phone next to the PC for the first test.
3. Open **NearKey** on Android. Tap **Choose computer**, allow **Nearby devices** if asked, and select your PC. Copy the **Phone public key**.
4. While the PC is signed in, open **NearKey Settings** using **Open settings** in the launcher or the Start menu. Paste the public key, enter the local Windows account password, check the experimental unlock box, and choose **Connect phone**.
5. Leave Windows settings open. On the phone, tap **Unlock PC**, keep NearKey visible, and approve with the Android biometric prompt. On the phone, **Approval sent** means Windows received the proof bytes. On the PC, wait for **Connected**, which means Windows verified the signature. The connection check keeps your current desktop session open.

If you miss the connection window, choose **Test connection** in Windows settings and try step 5 again.

## Manage the Windows installation

NearKey.exe can stay in your Downloads folder. Windows installs the service and sign-in components under `C:\Program Files\NearKey`.

- If v0.1.2 is already installed, use **Open settings**. The launcher can manage the existing installation. Windows may ask for administrator approval when opening settings separately.
- Choose **Remove NearKey** in the launcher or uninstall **NearKey Prototype** from Windows **Installed apps**. Removing NearKey clears its saved enrollment. Your Windows PIN and password options stay available.

## Test Win + L, then sleep

| Test | What to do | Expected behavior |
| --- | --- | --- |
| Manual lock | Press **Win + L**, then press **Space** to bring up the Windows sign-in screen. Keep the phone beside the PC. | The PC stays locked until you choose **Unlock PC** and approve with biometrics. Windows can show a **NearKey** sign-in button even after it accepts the phone proof. Click it if shown. |
| Sleep and wake | Put Windows to sleep from the power menu. Wake it normally and bring up its sign-in screen before tapping **Unlock PC**. Approve on the phone. | NearKey requests a fresh sign-in for the locked session after wake. Windows can require the same final click. There is no walk-away step. |
| Cancel | Tap **Unlock PC**, then cancel the Android biometric prompt. | Windows stays locked. Your PIN or password is available in **Sign-in options**. |
| Out of range | Try the same flow with the phone beyond the configured Bluetooth range. | A valid desktop grant requires the phone to remain near enough. The distance depends on the adapter and room. |

Unlocking Android normally, including using its own lock-screen fingerprint, does not send a PC approval. Open NearKey and use its **Unlock PC** button. NearKey approves an existing local Windows session. Use your normal Windows sign-in after a restart, sign-out, or for unsupported accounts.

## If a step fails

| What you see | What to check |
| --- | --- |
| Windows asks for a local account | NearKey's settings apply to the active, password-backed local Windows account. Microsoft, work or school, and Remote Desktop sign-in are outside this prototype. |
| Windows rejects the account password | In NearKey Settings, enter the account's Windows password. Windows Hello PIN is a separate sign-in method. |
| **No nearby phone answered** | Confirm Bluetooth is on at both ends, the phone has the correct PC selected, and NearKey stays open after you tap **Unlock PC**. Keep it close to the PC. If needed, retry **Test connection** with a more permissive value such as **−70 dBm**. |
| **Phone approval failed** or the phone never prompts though Windows found it | Check the new phone key and the selected PC. Remove and recreate the OS pairing if it is stale. Some Bluetooth Classic pairings do not establish the BLE bond needed here. |
| **Approval sent**, yet no desktop | Bring up the Windows sign-in screen and look under **Sign-in options** for **NearKey**. The approval expires shortly. Retry from the phone with the sign-in screen visible. |
| Test passes, wake fails | Repeat **Win + L** before retrying sleep. Note the Windows message, the phone message, and whether a **NearKey** sign-in option appeared. This distinguishes setup from Bluetooth or provider behavior after wake. |

For optional walk-away locking, enable **Lock when the phone leaves range** after a successful connection check. The phone's Bluetooth service needs to stay running. NearKey can lock when it loses the last verified phone. Use the same biometric action to sign in again. To remove enrollment, choose **Disable NearKey** in Windows settings.
