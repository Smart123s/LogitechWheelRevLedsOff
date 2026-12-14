# LogitechWheelRevLedsOff

Tiny Windows utility that turns off stuck RPM / rev indicator LEDs on Logitech racing wheels and exits immediately.

It sends a standard "0 rev" LED update (the same way a game does), so the lights are not disabled permanently — the next time a game updates the rev strip, they work normally again. No need to close Logitech G HUB or unplug the wheel.

## Supported Wheels

- **Logitech G923 (Xbox / PC)** — HID++ feature `0x807A` (`PID 0xC26E`, `0xC26D`, `0xC54D`) *(tested on `0xC26E`)*
- **Logitech G923 (PlayStation / PC)** — classic HID LED report (`PID 0xC266`) *(untested)*
- **Logitech G29** — classic HID LED report (`PID 0xC24F`) *(untested)*
- **Logitech G27** — classic HID LED report (`PID 0xC29B`) *(untested)*

*(Note: the Logitech G920 does not have rev LEDs.)*

## Usage

Download `LogitechWheelRevLedsOff.exe` from the [Releases](../../releases) page and double-click it whenever the rev lights stay lit after closing a game. It runs silently with no console window and exits with code `0` on success.

For verbose output (useful for debugging), build the CLI target (`make cli`) and run:

```powershell
.\LogitechWheelRevLedsOff-cli.exe -v
```

### Run Automatically at Shutdown (Group Policy)

To automatically turn off the rev lights whenever you shut down Windows (Pro / Enterprise):

1. Place `LogitechWheelRevLedsOff.exe` in a permanent folder, e.g. `C:\tools\LogitechWheelRevLedsOff.exe`.
2. Press `Win + R`, type `gpedit.msc`, and press Enter.
3. Navigate to **Computer Configuration** → **Windows Settings** → **Scripts (Startup/Shutdown)**.
4. Double-click **Shutdown**.
5. Click **Add...**, set **Script Name** to `C:\tools\LogitechWheelRevLedsOff.exe` (leave **Script Parameters** empty), and click **OK**.
6. Click **OK** to save.

## Building from Source

Requires MinGW-w64 (`gcc`) on Windows:

```sh
make
```

Or compile directly without `make`:

```sh
gcc -O2 -Wall -Wextra -s -mwindows logitech_wheel_rev_leds_off.c -o LogitechWheelRevLedsOff.exe -lhid -lsetupapi
```

---

*Built with AI assistance using Antigravity (Gemini 4 Neon, Medium).*
