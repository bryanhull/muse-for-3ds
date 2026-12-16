# Sign in to Muse for 3DS

Use the D-pad and **A**, or tap a method. **B** cancels setup. If a previous
login is saved, the console reconnects automatically. Press **Y** to forget it
before switching accounts. This removes local account data, including session
files, the saved device pairing, avatar and log. Check for SD errors.

| Method | What you need | What the 3DS saves |
| --- | --- | --- |
| Pair with Muse (experimental) | Muse phone app, your SDK token and a one-time Linux helper with Bluetooth LE | Device credentials on SD |
| Connect over LAN | A trusted computer with the companion and your web session value | Memory until exit, or SD if you press X |
| Use SD card | A card reader or emulator directory and your web session value | Your choice of one launch or persistent storage |

**Use a private network and a trusted helper.** The console QR is for the
companion. There is no direct Muse iOS QR login in this build. Never share
a QR screenshot, key, token, session, device record or SD backup. All saved
credentials are plaintext on the card. Deleting a file cannot guarantee
secure erasure or revoke a session remotely.

## Pair with Muse

This uses the [Linux Gadget SDK](https://github.com/facebookincubator/muse-gadget-sdk/tree/main/linux)
for a fresh pairing only. It follows the approach in the
[SDK's community deployment notes](https://github.com/facebookincubator/muse-gadget-sdk/blob/main/linux/docs/raspberry-pi-2-headless.md).
The helper never starts the Linux gadget service, installs a daemon or opens
your Linux shell to Muse. It uses a new temporary state directory, transfers
the new device identity and credentials, then discards its local copy on normal
exit. If setup is interrupted, remove the unused device in Muse before repeating.

1. Use your own Muse account. Read the [Gadget SDK terms](https://gadgets.muse.ai/sdk-terms)
   and obtain a [personal SDK token](https://gadgets.muse.ai/settings/sdk-tokens).
   No SDK token ships with the project.
2. On a Linux computer with internet, BlueZ and a Bluetooth LE adapter that
   supports peripheral advertising, install the helper dependencies. The
   following is for Debian or Ubuntu with Python 3.10 or later, from the
   extracted package or repo root. Your user needs permission to advertise
   a Bluetooth service through BlueZ. The SDK version is pinned to the
   interface used by this helper.

```sh
sudo apt install bluez python3-gi python3-dbus python3-venv git
python3 -m venv --system-site-packages .venv
. .venv/bin/activate
python -m pip install 'musegadget @ git+https://github.com/facebookincubator/muse-gadget-sdk.git@b1446e29ebde92876158fcbe3690ad198cb9daff#subdirectory=linux'
python tools/companion.py pair
```

3. Enter the SDK token at the hidden prompt. In Muse on your phone, open
   **Settings → Devices → Developer mode** and enable **Allow community devices**.
   In **Add Device**, choose only the exact MuseGadget name printed by the
   helper. Approve it and select the computer's current connection when asked.
4. When prompted, choose **Pair with Muse** on the console. Follow the local
   transfer steps below. Check the six digits and press **A** to store the
   device record. The console will use its own Wi-Fi connection from then on.
5. Check that chat works, close the helper and relaunch the console app.
   This port still needs live validation. If device access is revoked,
   remove the old entry in Muse and pair again.

The app checks the saved device credentials on connection. It renews them at
reconnect after three hours or on an access rejection. It prefers the Muse
instance selected by the phone, then the account default. **Y** removes the
local pairing only. Remove the gadget from the Muse app for remote unpairing.

## Connect over LAN

This method requires your own **raw web session value**. Sign in at
[muse.ai](https://muse.ai) on a trusted computer. In the browser's developer
tools, look under site storage for the value of `hatch_sess`. Treat it like a
password. Do not send it to anyone. The companion cannot read the Muse tab
or approve the login in the phone app.

1. Extract the package and open [tools/companion.html](tools/companion.html)
   locally in your browser. Keep the accompanying `third_party/jsqr` folder
   in place for camera support. Do not use a copy served by an unknown site.
2. Choose **Connect over LAN** on the 3DS. Scan in the companion or use
   manual entry. Paste the raw session value and choose **Encrypt and send**.
   Decline any browser prompt to save your credentials. If the browser blocks
   the local POST, offers no camera or cannot open the file, try manual entry
   or the Python helper. Do not turn off browser protections.
3. Compare both codes. Press **A** for this launch or **X** to save
   `cookie.txt` on SD. If the session expires, sign in again.

The optional Python alternative works without Bluetooth. In a terminal
at the package root, use a virtual environment with Python 3.10 or later.

```sh
python -m pip install cryptography
python tools/companion.py lan
```

## Local transfer for either method

- Put the 3DS and helper on the same private IPv4 network. Allow local device
  communication. Guest Wi-Fi, VPNs or emulator networking may block it.
- Scan only your own console with the helper. The Python helper accepts QR text
  or the displayed IP followed by both lines of the key. For webcam scanning
  install `opencv-python` and append `--camera` to either Python command.
  The browser helper processes camera frames locally. It supports LAN mode only.
- Check the IP and both six-digit codes before accepting. **B** cancels.
  If the codes differ or nothing arrives, start again with a new QR.
  The six digits confirm a transfer. They are not the key.
- The QR contains a private IP, mode and random 128-bit key. The companion
  encrypts the data with AES-GCM, a fresh 96-bit nonce and the mode as
  authenticated data. HTTP transports only the encrypted packet to port 8080.
  The listener serves no scripts or login forms. It closes after one verified
  packet, ten minutes, cancellation, sleep or app exit. Confirmation expires
  after one minute. Network observers can still see traffic timing and size.
  Someone with a photo of the key and a captured packet could decrypt it.
- The helper's confirmation means that a transfer was attempted. Check the
  console for the sign-in result. **X** retries a network interruption.
  The helper is never required for everyday chat after successful pairing.

## Use SD card

With the application closed, create `muse/` at the SD root or in the emulator's
`sdmc`. This is separate from the Homebrew Launcher folder `3ds/muse/`.
Save only the raw web session value described above in one plain text file.

- `muse/once.txt` is consumed before network sign-in. The session remains
  in memory for retries until app exit.
- `muse/cookie.txt` persists across launches.

Launch the app, or choose **Use SD card → Check SD card** to retry.
Keep one login method at a time. A saved `muse/device.json` takes precedence
over both files, and `once.txt` takes precedence over `cookie.txt`.
Do not remove a physical SD card while the console is running.
