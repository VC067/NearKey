# Bluetooth and proximity

NearKey looks for a connectable BLE advertisement with the NearKey service UUID. It keeps independent signal samples for each observed address. An advertisement can make a phone a candidate for a challenge. The encrypted BLE connection and a fresh signature from the enrolled key are required to verify that candidate.

The default sensitivity is −55 dBm. Windows settings allow values from −85 to −35 dBm. A value closer to zero requires a stronger signal. A value farther from zero accepts a weaker signal. Choose the most demanding setting that still works where you expect to use the PC. Test at the desk, across any nearby wall, in your pocket and with the phone in your hand. Body position, the local radio, obstructions and reflection all affect RSSI. [Microsoft BLE advertisement guidance](https://learn.microsoft.com/en-us/windows/apps/develop/devices-sensors/ble-beacon)

| Decision | Signal evidence |
| --- | --- |
| Near enough to try unlocking | Three samples within 1.2 seconds, each separated by at least 90 ms. The latest must be less than 650 ms old and pass the selected threshold, as must at least one of the other two samples. |
| Observed departure after a manual lock | After the manual lock, the last authenticated address qualifies by producing at least 1.5 seconds of regularly received readings more than 8 dB below the proximity threshold. A silent radio cannot establish this departure. |
| Optional walk-away lock | The last authenticated address has produced at least four seconds of sustained weak readings or has gone unobserved for at least four seconds while the watcher reports that it is running. |

Bluetooth privacy can rotate the address. When Windows reports a new address, NearKey needs another successful fresh proof before it uses that address for walk-away decisions. This can delay rearming or cause an optional walk-away lock during an address change. The Windows PIN or password remains available.

Use Windows and Android Bluetooth settings to pair the devices. NearKey requires a bond that can secure the LE connection. A Windows pairing entry can represent a Bluetooth Classic connection, and cross-transport key derivation depends on Bluetooth stack and adapter support. Confirm both devices on physical hardware during setup. [Microsoft dual-mode pairing guidance](https://learn.microsoft.com/windows-hardware/design/accessory-guidelines/bluetooth-accessory-guidelines/bluetooth-accessory-guidelines-pairing-bonding-connecting)

The Windows service uses passive scanning and puts a deadline on each GATT challenge. Windows controls the underlying connection and can keep servicing radio requests after NearKey's deadline has expired. Scan delivery also depends on system power state. Validate the service with the PC awake at its lock screen and across suspend, resume and Bluetooth resets. [Windows GATT client](https://learn.microsoft.com/windows/apps/develop/devices-sensors/gatt-client) · [Advertisement watcher power-state behavior](https://learn.microsoft.com/uwp/api/windows.devices.bluetooth.advertisement.bluetoothleadvertisementwatcher.start)

RSSI and application-level round-trip timing do not provide a secure distance bound. Bluetooth Channel Sounding or secure UWB ranging would require compatible hardware and operating-system support on both sides. See [Security model](security.md) and [Verification](verification.md). [Bluetooth SIG Channel Sounding](https://www.bluetooth.com/learn-about-bluetooth/feature-enhancements/channel-sounding/)
