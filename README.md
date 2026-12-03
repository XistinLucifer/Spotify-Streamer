# ESP32 Spotify Connect streamer

Spotify Connect receiver firmware for the **ESP32-S3-N16R8** (16 MB flash, 8 MB octal PSRAM)
with an external I2S DAC and a web configuration page. Needs Spotify Premium.

> Status: the audio buffer and processing code have host tests. The firmware has not
> yet been built for ESP32 or run on hardware. Treat the first CI run and first flash
> as bring-up.

## Wiring

Defaults for a PCM5102A module (all changeable in the web page):

| DAC | ESP32 |
|-----|-------|
| BCK | GPIO18 |
| LCK / LRCK | GPIO21 |
| DIN | GPIO17 |
| SCK | GND (the PCM5102A makes its own master clock) |
| GND | GND |
| VIN | 5V or 3V3, as your module requires |

XSMT must be high or the DAC stays muted. GPIO26-37 are reserved for flash and octal PSRAM.
The internal 8-bit DAC is not supported. DACs that need I2C setup (PCM5122, ES9038
and similar) are not initialised by this firmware.

## Build with GitHub Actions

```sh
git remote add origin https://github.com/<you>/<repo>.git
git push -u origin main
```

Open the **Actions** tab, wait for *Build firmware*, and download the
`spotify-streamer` artifact.

## Flash

```sh
pip install esptool
esptool.py --chip esp32s3 -p <port> -b 460800 write_flash 0x0 spotify-streamer-full.bin
```

The full image overwrites saved settings. To update and keep them, write only the app:

```sh
esptool.py --chip esp32s3 -p <port> write_flash 0x10000 spotify-streamer.bin
```

## First start

1. Join the open WiFi network `Streamer-Setup-XXXX` and browse to `http://192.168.4.1/`.
2. Enter your WiFi and a device name, check the DAC pins, and save.
3. On the same network, pick the device in the Spotify app.
4. Settings stay available at `http://<device-name>.local/`
   (for "ESP32 Streamer": `http://esp32-streamer.local/`).

Hold BOOT for 3 seconds (after boot) and release to reopen the setup network.

## Sound quality

| What | How |
|------|-----|
| Source | 320 kbps Ogg Vorbis (falls back to 160/96 if a track lacks it). No lossless. |
| Decoder output | 32-bit path keeps the fraction bits that stock 16-bit Tremor output drops |
| Clock | ESP32-S3 default I2S clock source, 44.1 kHz, no resampling |
| Output | 32-bit I2S; 16-bit mode uses TPDF dither |
| Volume | Applied to 32-bit data, 60 dB logarithmic curve, ramped |
| Untouched path | 32-bit, EQ off, stereo, trim 0 dB and fixed (or 100%) volume |
| Buffer | 1 MB PSRAM, about 3 s |
| WiFi | Power saving off |

For the best result: use a good DAC with a clean supply, keep I2S wires short, enable
**Fixed volume** and set loudness on the amplifier. Extra decoder precision does not
restore anything removed by lossy compression; expect a subtle benefit at most.

There is no loudness normalisation, so tracks can differ in level.

## Limits

- Some Premium accounts are refused audio keys by Spotify (`audio key error`).
  No firmware fix is known.
- This uses an unofficial, reverse-engineered client. Spotify can break it at any time.
- The web page has no password. Use it only on a network you trust.
- The saved Spotify login in flash is not encrypted.
- No over-the-air update.

## Layout

```
main/            application: WiFi, web page, settings, Spotify session
main/audio/      PCM buffer, DSP, equalizer (host-testable)
cspot/           vendored Spotify library (see cspot/UPSTREAM.md)
tests/           host tests
```

## Licence and credits

GPL-3.0 (`LICENSE`). Built on [cspot](https://github.com/feelfreelinux/cspot) and
[sharkzor/spotifyesp](https://github.com/sharkzor/spotifyesp), whose maintained cspot
copy, equalizer, session handling and setup portal code are reused here.
