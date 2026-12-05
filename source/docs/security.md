# NearKey security model

NearKey combines proof that an enrolled phone can sign a fresh challenge with a nearby Bluetooth signal. The phone's proof and the Bluetooth signal serve different purposes. The proof identifies the enrolled key and records a user-approved Android biometric operation. The signal is a proximity estimate.

## Enrollment and Windows authentication

- Copy the enrollment public key directly from the Android app during an administrator-authorized setup. The desktop pins that key. A Bluetooth name, address, and advertisement alone are insufficient for enrollment or authentication.
- The phone keeps the P-256 signing key in Android Keystore. Android 15 or newer is required for the unlocked-device key policy. An Android BiometricPrompt CryptoObject authorizes each signature with an enrolled Class 3 biometric. Start on the phone using **Unlock PC**, or explicitly send a request from Windows and tap the Android notification. The app requires the phone to be unlocked and NearKey in the foreground before signing. It limits GATT access to the selected bonded PC.
- The Windows Credential Provider is an additional sign-in option. The Winlogon and LSA pipeline still validates the enrolled local account's password. The BLE signature gates the provider locally and contains no Windows password. Keep a Windows system sign-in option enabled.
- The service stores the enrolled configuration and password in a Windows registry value protected with user-scope DPAPI under `LocalSystem`. The service protects the registry key against access by standard user accounts. NearKey's trust model includes the Windows administrator, Windows system processes, Android OS, Bluetooth stacks, and supported device firmware. A compromise of these components is outside its protection.
- A valid NearKey proof applies to the enrolled account's current, locked console session. It must not be reused for a new sign-in, a different user or session, Remote Desktop, or a later lock cycle. The Windows provider usage scenario alone is insufficient to make this distinction because Windows 10 merged the interactive logon and workstation-unlock scenarios.

## Challenge format

1. The desktop uses the Windows system random number generator to generate a new 32-byte challenge. The phone-first flow sends two encrypted GATT writes with indexes `00` and `01`, each followed by 16 challenge bytes. The Windows-first flow uses indexes `02` and `03`, preceded by an index `04` write containing the first 16 bytes of the enrolled public key. Android checks this recipient identifier before showing a notification. There is at most one live attempt and one notification for that attempt.
2. The signed message is the ASCII domain `NearKey unlock v1` for phone-first requests or `NearKey fingerprint v1` for Windows-first requests, one `00` byte, and the 32 challenge bytes. Android uses ECDSA with SHA-256 and curve P-256 (`secp256r1`). Windows verifies against the domain for the active request.
3. The public key is 64 bytes containing `x || y`. The GATT response is 64 bytes containing `r || s`, with reads using offsets as required by the transport. Each integer is an unsigned 32-byte big-endian value. The wire form contains neither a SEC1 point prefix nor an ASN.1 signature wrapper.
4. The desktop checks the response against its own current challenge and pinned key before the attempt expires. A response to an expired, completed, or replaced challenge cannot authorize a subsequent attempt. A successful response authorizes one credential submission for up to 12 seconds in the same locked session, subject to current session checks and recent nearby advertisements from the approval window. The phone stops advertising approval if it locks or leaves the app. Advertisements are unsigned and approval briefly spans devices, so these signals cannot give a cryptographic proof of continued phone state.

Windows-first requests are off by default and require notifications plus a foreground Bluetooth service on Android. A nearby opted-in phone can show a request while locked. A tap opens NearKey for review and local approval. Requests expire if unanswered and Android rate-limits notifications from the selected bonded PC. The request indicator and biometric result stay local to the devices.

A connection test exercises the same proof with an already-unlocked desktop. The service records the result as a test and never issues a credential grant from that exchange.

## Threats and limits

| Situation | NearKey behavior or residual risk |
| --- | --- |
| Replayed BLE response | The old signature applies to a different nonce. A repeated response within one attempt cannot create another grant. |
| Cloned advertisement or altered Bluetooth address | Discovery may be triggered. The discovered peer still needs a valid response under the pinned phone key. |
| Phone locks, loses Bluetooth, or stops its companion service | New unlock attempts require a fresh response from the phone. A proof already in flight can only be accepted within the short attempt window. |
| User presses Win + L | The session lock invalidates earlier approvals. A fresh Android biometric request can unlock this session after Win + L or sleep. Old approvals and proximity by itself cannot unlock it. |
| Nearby person and an unlocked enrolled phone | The enrolled phone owner must approve with biometrics. The person at the PC sees the authorized desktop after Windows signs in. |
| Weak signal, adjacent room, pocket, antenna change, loose adapter | RSSI varies across phones and surroundings. Calibration, hysteresis and genuine hardware trials reduce false triggers. An RSSI threshold does not describe a physical perimeter. |
| Real-time BLE relay | A valid fresh signature may be forwarded from a remote phone. A short expiry and a stable high RSSI filter stale transactions and accidental matches. They cannot establish a relay-resistant distance bound. |
| Radio interference or intentional denial of service | Phone-approved sign-in can fail. Standard Windows sign-in remains available. |

## Relay mitigation research

Bluetooth Channel Sounding combines phase-based ranging with a round-trip-time check. Bluetooth Core 6.2 adds support for amplitude-based attack resilience. An implementation would need participating hardware and usable OS APIs on both ends.

Android also documents provisioned secure timestamp sequence for UWB. It requires compatible ranging hardware on both ends, secure exchange of the session key, and a design that handles Android's background report restrictions. Neither method is part of the BLE prototype.

## Existing implementations reviewed

- Microsoft's [V2 Credential Provider sample](https://github.com/microsoft/Windows-classic-samples/tree/main/Samples/CredentialProvider) illustrates how the supported Windows provider interfaces serialize credentials for Windows authentication.
- [PhoneUnlock](https://github.com/Azer884/PhoneUnlock) is an open-source Windows and Android example that uses a signed phone-unlock event. NearKey instead starts each authorization with a fresh desktop challenge and checks proximity before granting it.
- [Windows Dynamic Lock](https://learn.microsoft.com/en-us/windows/security/identity-protection/hello-for-business/hello-feature-dynamic-lock) shows how Windows uses a paired phone's RSSI for optional walk-away locking.

## References

- [Microsoft Windows Credential Providers and fallback sign-in](https://learn.microsoft.com/en-us/windows/win32/secauthn/credential-providers-in-windows)
- [Microsoft Windows Credential Provider usage scenarios](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/ne-credentialprovider-credential_provider_usage_scenario)
- [Microsoft Windows session change notifications](https://learn.microsoft.com/en-us/windows/win32/termserv/wm-wtssession-change)
- [Microsoft BLE advertisements and limitations of RSSI estimates](https://learn.microsoft.com/en-us/windows/apps/develop/devices-sensors/ble-beacon)
- [Android Keystore unlocked-device policy](https://developer.android.com/reference/android/security/keystore/KeyGenParameterSpec.Builder#setUnlockedDeviceRequired(boolean))
- [Android per-operation biometric CryptoObject](https://developer.android.com/reference/android/hardware/biometrics/BiometricPrompt.CryptoObject)
- [Android rules for opening an activity from a notification](https://developer.android.com/guide/components/activities/secure-bal)
- [Android BLE background operation](https://developer.android.com/develop/connectivity/bluetooth/ble/background)
- [Android keyguard lock states](https://developer.android.com/reference/android/app/KeyguardManager)
- [Bluetooth SIG Channel Sounding](https://www.bluetooth.com/learn-about-bluetooth/feature-enhancements/channel-sounding/)
- [Bluetooth Core 6.2 feature overview](https://www.bluetooth.com/bluetooth-core-6-2-feature-overview/)
- [Android UWB and provisioned secure timestamps](https://developer.android.com/develop/connectivity/uwb#sts-configurations)
