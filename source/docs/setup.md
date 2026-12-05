# Set up and test NearKey

## Before installing

Use Windows 11 x64 with Bluetooth LE and a password-backed **local Windows account**. Confirm your normal Windows PIN or password works. The phone needs Android 15 or newer, support for BLE advertising, and an enrolled strong biometric such as a supported fingerprint.

If you installed an earlier prerelease, uninstall NearKey on Windows and Android before installing both v0.1.3 packages. Use **Remove NearKey** in the Windows launcher or find **NearKey Prototype** in **Installed apps**. This Android build uses a different test signing certificate and a new biometric key. Bluetooth pairing in the operating systems can stay in place.

## Connect once

1. Download **NearKey.exe** and the Android APK from the v0.1.3 prerelease. Open NearKey on the PC, select **Enable Windows unlock**, and approve the administrator prompt. The launcher is unsigned. Install the APK on your phone. Android may ask for installation permission for the app that opened it.
2. Pair the PC and phone from Windows and Android Bluetooth settings. Make sure both devices show the same pairing code. Put the phone next to the PC for the first test.
3. Open **NearKey** on Android. Tap **Choose computer**, allow **Nearby devices** if asked, and select your PC. Copy the **Phone public key**.
4. While the PC is signed in, open **NearKey Settings** using **Open settings** in the launcher or the Start menu. Paste the public key, enter the local Windows account password, check the experimental unlock box, and choose **Connect phone**.
5. Leave Windows settings open. On the phone, tap **Unlock PC**, keep NearKey visible, and approve with the Android biometric prompt. On the phone, **Approval sent** means Windows received the proof bytes. On the PC, wait for **Connected**, which means Windows verified the signature. The connection check keeps your current desktop session open.

If you miss the connection window, choose **Test connection** in Windows settings and try step 5 again.

## Manage the Windows installation

NearKey.exe can stay in your Downloads folder. Windows installs the service and sign-in components under `C:\Program Files\NearKey`.

- If this version is already installed, use **Open settings**. The launcher can manage the existing installation. Windows may ask for administrator approval when opening settings separately.
- Choose **Remove NearKey** in the launcher or uninstall **NearKey Prototype** from Windows **Installed apps**. Removing NearKey clears its saved enrollment. Your Windows PIN and password options stay available.

## Test Win + L, then sleep

1. In NearKey on Android, enable **Allow requests from Windows** and allow notifications when asked. Android shows a persistent notification while NearKey is available in the background.
2. Place the phone next to the PC and press **Win + L** on Windows. Press **Space** if needed to see the sign-in screen. Open **Sign-in options**, select **Use phone fingerprint**, then select **Send request to phone**.
3. Tap the NearKey request on Android. If your phone is locked, unlock it first, then use its biometric prompt to approve the PC. Keep NearKey visible until Windows finishes. If Windows shows a sign-in arrow after accepting the approval, select it.
4. Lock the PC again and try canceling the Android prompt. Check that Windows stays locked and your usual PIN or password works. Once the first test passes, put the PC to sleep, wake it, and repeat with a fresh request.
5. For an out-of-range test, move the phone away and try again. Actual range depends on your Bluetooth adapter, the room and the sensitivity setting.

You can also start an unlock from Android using **Unlock PC** while the Windows sign-in screen is visible. The phone's ordinary lock-screen fingerprint only unlocks Android. After a restart, sign-out or for an unsupported account, use your normal Windows sign-in.

## If a step fails

| What you see | What to check |
| --- | --- |
| Windows asks for a local account | NearKey's settings apply to the active, password-backed local Windows account. Microsoft, work or school, and Remote Desktop sign-in are outside this prototype. |
| Windows rejects the account password | In NearKey Settings, enter the account's Windows password. Windows Hello PIN is a separate sign-in method. |
| **No nearby phone answered** | Confirm Bluetooth is on at both ends, the phone has the correct PC selected, and NearKey stays open after you tap **Unlock PC**. Keep it close to the PC. If needed, retry **Test connection** with a more permissive value such as **−70 dBm**. |
| **Phone approval failed** or the phone never prompts though Windows found it | Check the new phone key and the selected PC. Remove and recreate the OS pairing if it is stale. Some Bluetooth Classic pairings do not establish the BLE bond needed here. |
| No request notification | Check **Allow requests from Windows**, your selected PC, and Android notification permissions for NearKey. Check the notification shade if the phone suppresses banners. If Android stopped NearKey, open the app again. You can still use **Unlock PC** from the app. |
| **Approval sent**, yet no desktop | Return to **Use phone fingerprint** in Windows **Sign-in options**. Keep the phone close and NearKey visible. Try the sign-in arrow if shown, or send another request if approval expired. |
| Test passes, wake fails | Repeat **Win + L** before retrying sleep. Note the Windows message, the phone message, and whether the **Use phone fingerprint** sign-in option appeared. This distinguishes setup from Bluetooth or provider behavior after wake. |

For optional walk-away locking, enable **Lock when the phone leaves range** after a successful connection check. The phone's Bluetooth service needs to stay running. NearKey can lock when it loses the last verified phone. Use the same biometric action to sign in again. To remove enrollment, choose **Disable NearKey** in Windows settings.
