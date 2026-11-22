# RelayHub Flasher – User manual

> 🌐 **Language:** pick one of 32 languages (top-right), including all 22 scheduled languages of India. The choice is remembered.
> हिंदी: [USER_MANUAL.md](USER_MANUAL.md) · 中文: [USER_MANUAL_ZH.md](USER_MANUAL_ZH.md)

`RelayHub-Flasher.exe` is a single file. There is nothing to install, so just double-click it.
It flashes ESP32 boards, writes their hotspot, Wi‑Fi and website settings, builds the Android app for your website, and uploads sketches to Arduino Uno/Nano. You never type commands.

---

## Before you start

1. **A USB data cable.** Charge-only cables do not show the board.
2. **USB driver.** Windows Update usually installs it automatically when the PC is online. If the board still does not appear, the Flasher tells you the driver is missing. Then press **ESP32 – Tools → Install USB driver**.
   - **CP2102** chip → Silicon Labs CP210x driver
   - **CH340 / CH9102** chip → WCH CH340 driver
3. **Wi‑Fi name and password.** The ESP32 works on **2.4 GHz** only. For a phone hotspot, turn on “Maximise compatibility”.
4. **Device ID and MQTT password from the website:** RelayHub → Devices → **Add device**. Pick the pins, then copy the *Device ID* and *Device MQTT password*. The password is shown **only once**. If you lose it, press **Rotate credentials** on the device page.

---

## ESP32 – first flash and setup

1. Open the Flasher and plug in the ESP32. It is **detected automatically**, for example:
   `✔ ESP32-D0WD-V3 (revision v3.1) · 4MB flash · MAC 24:6F:28:…`
2. In **ESP32 – Flash & Setup**, fill in:

   | Section | What to enter |
   |---|---|
   | **1. Recovery hotspot** | **Hotspot name**: any name, or leave it empty for `RelayHub-XXXX`. **Hotspot password**: at least 8 characters. **Write it on the enclosure.** |
   | **2. Wi‑Fi** | Network name (SSID) and password. **Scan via ESP32** lists nearby networks once the firmware is installed. |
   | **3. RelayHub cloud** | Device ID, Device MQTT password, Broker URL (pre-filled). |

3. Press **⚡ Flash & Set up**. The Flasher then:
   1. checks the chip,
   2. writes and verifies the firmware (about 20–40 s),
   3. stores the settings and reads them back to confirm,
   4. restarts the board, which joins Wi‑Fi and then the website.
4. **✅ Done** means it is finished. The device shows **ONLINE** on the website.

> **Erase whole flash first** is only needed if the board ran other software or misbehaves.
> It also deletes the device's encryption key. The website picks up the new key automatically.

### Troubleshooting

| Message | What to do |
|---|---|
| *could not join Wi‑Fi* | Check the password, use 2.4 GHz, move the board closer to the router. The settings are saved, so the board keeps retrying and opens its hotspot after 3 minutes. |
| *Wi‑Fi works, but the cloud connection did not come up* | Check the Device ID and MQTT password. If needed, rotate the credentials on the website and enter the new password with **Tools → Save settings only**. |
| *Failed to connect / board did not answer* | Hold **BOOT**, press **EN** once, release BOOT, and try again. |
| *port is busy / Access is denied* | Close Arduino IDE and any other serial monitor. |
| *This is an ESP32-S3 / C3* | The firmware currently supports the classic ESP32 (WROOM-32 DevKit) only. |
| *USB adapter … driver is missing* | **Tools → Install USB driver** |

---

## Changing Wi‑Fi later (no USB needed)

1. Switch the board's power **ON/OFF 3 times quickly**. Keep it on for 2–3 s each time, and leave it ON after the third time.
   Or just wait: if Wi‑Fi is missing for 3 minutes, the board opens its hotspot by itself.
2. On your phone, join the hotspot (the name and password you set in the Flasher).
3. The setup page **opens by itself** ("Sign in to network"). If it does not, open **http://192.168.4.1**. The page uses the phone's language, and you can also pick one at the top right.
4. Choose the new Wi‑Fi, enter its password, and press **Save & restart**.

### What the setup page offers

| Section | What you can do |
|---|---|
| **Status** | Whether Wi‑Fi is connected, the **IP address** from the router, the signal, whether the RelayHub cloud is connected, the Device ID, MAC and firmware. Refreshes every 5 s. |
| **Wi‑Fi network** | Scan and change the network, or **Forget Wi‑Fi**. |
| **RelayHub cloud** | **Add or edit** the Device ID, MQTT password and broker URL (an empty password keeps the current one), or **Clear credentials**. |
| **This hotspot** | Rename the hotspot or change its password. |
| **Danger zone** | **Factory reset** erases all settings and keeps the firmware. You must type `RESET` to confirm. |

Passwords are never shown back. Destructive actions always ask for confirmation.

**Login:** the setup page asks for a login first. The default is **admin / admin**. Set your own in the Flasher while flashing ("Setup page login / password"), or later in the page's **Setup page login** section. Factory reset brings back admin / admin. After 5 wrong passwords the page locks for 1 minute.

The setup page is English only, to keep the firmware small. The Flasher's **How to open the hotspot?** button shows the steps.

If the board is online, you can also use **Change Wi‑Fi** on its page on the website.

---

## 📱 Mobile app (APK)

Once the server is deployed, the Flasher can build an Android app for your website. No Android Studio or Java is needed.

1. Open the **📱 Mobile App** tab.
2. Enter the **website address** (for example `https://iot.example.com`) and the **app name**. You can also choose an **icon** (a square PNG, ideally 512×512).
3. Press **📱 Build APK**. The APK is saved in `Documents\RelayHub\` and a **QR code** appears.
4. Point the phone camera at the QR code. The APK downloads; open it and tap **Install**.
   - The first time, allow *“Install unknown apps”* for your browser.
   - The phone and PC must be on the **same Wi‑Fi**. Allow the Windows Firewall prompt.
   - If the QR code does not work, use **Save APK as…** and send the file by USB, WhatsApp or e‑mail.
5. The app opens the website full-screen like a native app:
   - it stays logged in,
   - the Back button works,
   - without internet it shows a retry screen and reloads automatically when the network returns.

**Updates:** build again with the same **App ID**. The version number goes up automatically and the phone installs it as an update.
The signing key is stored in `%APPDATA%\RelayHubFlasher\apk-signing-key.pem`. **Back it up.** On another PC without this file, new APKs cannot update the installed app; you would have to uninstall it first.

**Without an APK:** the website is now installable.
- **Android Chrome:** menu ⋮ → **Install app**
- **iPhone Safari:** Share → **Add to Home Screen**
- **QR: open website on phone** opens the site on your phone directly.

---

## ESP32 – Tools

| Button | What it does |
|---|---|
| Detect chip | Shows model, revision, MAC and flash size |
| Save settings only | Changes the hotspot, Wi‑Fi and cloud settings without flashing |
| Open hotspot now | Starts the hotspot for 10 minutes |
| Reboot board | Restarts the board |
| Factory reset | Erases all settings; the firmware stays |
| Erase entire flash | Erases everything; you need to flash again afterwards |
| Backup firmware | Saves the whole flash to a `.bin` file. To restore it: *Custom .bin* at *0x0* |
| Install USB driver | Installs the CP210x / CH340 / FTDI driver, or opens its official download page |

## Arduino Uno / Nano

Arduino Uno and Nano have no Wi‑Fi, so they cannot join the RelayHub website. You can still upload any sketch to them over USB:

1. In Arduino IDE, choose **Sketch → Export Compiled Binary**. This creates a `.hex` file; use the one **without** `with_bootloader`.
2. Open the **Arduino Uno / Nano** tab and choose the board:
   - new Uno/Nano: **115200**
   - old Nano or Pro Mini: **57600**
3. Choose the `.hex` file and press **⬆ Upload to Arduino**. The upload is verified afterwards.

## Privacy

Passwords are never saved. Only the hotspot name, Wi‑Fi name, Device ID, broker, language and app settings are remembered, in `%APPDATA%\RelayHubFlasher\settings.json`.
