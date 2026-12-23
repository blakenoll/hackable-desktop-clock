# Troubleshooting

## Building

**`Bad CPU type in executable` (Apple Silicon Mac).** The pinned toolchain is x86_64-only. Install Rosetta 2: `softwareupdate --install-rosetta --agree-to-license`, then rebuild.

**`pio: command not found`.** If you use [mise](https://mise.jdx.dev), run `mise install` and then `mise run build` (or prefix commands with `mise exec --`). Otherwise PlatformIO's CLI lives in `~/.platformio/penv/bin`. Add it to your PATH (`export PATH="$PATH:$HOME/.platformio/penv/bin"` in your shell profile) or use the full path.

**The first build takes minutes.** It downloads the toolchain, Arduino core and libraries. Later builds take seconds to a minute.

## Flashing

**`No serial data received` / `Failed to connect to ESP32-C3`.** The C3's USB auto-reset is occasionally unreliable (cause not pinned down). Try, in order:

1. Run the upload again; unplug and replug the cable first.
2. Try a different cable or port (some are charge-only).
3. Put the chip in download mode by hand: unplug USB, hold **BOOT**, plug in while holding, and keep holding while you run the upload with the reset step disabled:
   ```
   PLATFORMIO_UPLOAD_FLAGS="--before=no_reset" pio run -t upload
   ```
   Release BOOT only once the upload shows progress. Tapping RST alone often doesn't enter download mode on this board.

**`Invalid head of packet` or a port-busy error.** Something else holds the serial port, usually a running `pio device monitor`. Close it, or check with `lsof /dev/cu.usbmodem*`.

## The display

**Boot loop with `Guru Meditation Error ... Store access fault` right after power-up.** That is the TFT_eSPI / ESP32-C3 SPI-port bug that `fix_tft.py` patches. Check that `extra_scripts = pre:fix_tft.py` is still in `platformio.ini` and that the build prints `fix_tft.py: patched SPI_PORT ...` (it prints once, the first time after the library is installed). See [HARDWARE.md](HARDWARE.md).

**Blank screen.** Check wiring against the table in the README, especially RST/DC/CS. If your module has a BLK pin, enable the backlight flags in `platformio.ini`. If the serial log looks healthy, the pin mapping is the usual cause.

**Garbled picture.** Lower `SPI_FREQUENCY` (try `27000000`), shorten jumper wires, check power.

**Wrong or inverted colors.** See the TFT_eSPI color-order/inversion flags in [HARDWARE.md](HARDWARE.md). This wasn't needed on the tested module.

## Setup and WiFi

**The setup page didn't pop up.** Some phones don't auto-open captive portals. Browse to `http://192.168.4.1` manually. If your phone says "no internet" and offers to leave the network, choose to stay connected.

**The clock shows its setup network name but no device can see it.** Some SuperMini clones don't broadcast reliably at full WiFi power, so the setup access point (`portal.cpp`) and the connection to your router (`main.cpp`) run at 8.5 dBm. If it's still invisible right next to the clock, the board's antenna or RF circuit is likely faulty: try the same firmware on another board.

**I don't know the setup password.** It's random each time setup starts and is shown on the screen. It's also printed on the serial console at 115200 baud.

**My network isn't listed.** The clock scans once when setup starts. Choose "Other (type manually)..." in the network dropdown to type the name by hand. It must be 2.4 GHz (the ESP32-C3 has no 5 GHz radio).

**It keeps going back to the setup screen.** It couldn't join the saved network within 45 seconds, after several tries (`WIFI_CONNECT_TIMEOUT_MS` in `src/tuning.h`) (wrong password, out of range, 5 GHz-only network). Re-enter the details. If the screen is just left alone for 5 minutes, it reboots and retries the saved network.

**A slashed WiFi icon shows on the clock.** WiFi dropped while it was running. The clock keeps the time and retries the saved network (`WIFI_RETRY_MS` in `src/tuning.h`) until it's back, so there's no need to restart it. If it never rejoins, check the router and signal; if the network name or password changed, re-open setup.

**Re-open setup later.** Hold the **BOOT button for 3 seconds** while the clock is running.

**The settings API says 401, or `deskclock-xxxx.local` doesn't resolve.** The key is at the bottom of the setup page (Home Assistant gets it by [pairing](API.md#pairing) instead). Some networks and older Android versions don't resolve `.local` names; use the clock's IP from your router or the serial log instead. See [API.md](API.md).

**Wipe all saved settings.** `pio run -t erase`, then flash again.

## Time

**Wrong time or timezone.** Pick the timezone on the setup page. If yours isn't listed, add it to `ZONES[]` in `src/setup/zones.cpp` as a POSIX TZ string (for example `EST5EDT,M3.2.0,M11.1.0`); see the [POSIX TZ list](https://github.com/nayarsystems/posix_tz_db).

**Stuck on the "Synchronizing" animation.** NTP (`NTP_SERVER_1` / `NTP_SERVER_2` in `src/tuning.h`: `pool.ntp.org`, `time.nist.gov`) is unreachable from your network, or UDP port 123 is blocked.

## Weather and night mode

**`ZIP not found`.** Only US 5-digit ZIP codes are supported. Double-check the digits.

**Radar/tides seem centred in the wrong place.** Without a street address the clock uses the middle of the ZIP area, which can be miles away. Add your street address on the setup page. If the Census geocoder can't match it, the clock falls back to the ZIP centre and prints `Weather: address not found, using ZIP centre` on serial. Try the form `123 Main St`, without a unit number.

**`No weather`.** The weather request failed and there's nothing cached yet (WiFi/internet problem, or Open-Meteo unreachable). It retries every 60 seconds. After the first success, a later failure keeps showing the last reading.

**The weather skeleton pulses forever.** WiFi dropped before the first fetch finished, or the request is hanging. It resolves to data or an error message once a request completes.

**Weather is blank and there's no night mode.** No ZIP code was entered. Re-open setup and add one. Night mode depends on the weather fetch.

**Night mode comes on a bit late or early.** It follows Open-Meteo's `is_day` flag, which is checked every 10 minutes.

**There's no degree sign (`°`).** Temperatures read `72°` using the 20 pt font's `°` glyph (U+00B0). If you regenerate that font, keep `0xB0` in its `-r` ranges.

## Reading logs

The serial console runs at 115200 baud over the board's USB port. Run `pio device monitor` in a normal terminal (it needs an interactive terminal; it won't work piped or from some tool shells). On boot, setup mode prints the access-point name and password.
