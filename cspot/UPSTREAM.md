# Origin of this code

This directory is a copy of [cspot](https://github.com/feelfreelinux/cspot) by
feelfreelinux and alufers, with its support library
[bell](https://github.com/feelfreelinux/bell) in `cspot/bell`. It was vendored
because upstream has seen no maintenance for a long time and the firmware needs
changes inside it. Thanks to the original authors.

Licence: GNU General Public License v3 or later, see `LICENSE.md`. Bell and the
libraries under `cspot/bell/external` keep their own licences and notices.

| Component | Upstream | Commit copied |
|---|---|---|
| cspot | https://github.com/feelfreelinux/cspot | `1b07a9c00ba6d5e878e5b33dcbf89bff493cde26` (2024-07-12) |
| bell | https://github.com/feelfreelinux/bell | `e83737367a08b5a5a1f652a7ecb97a0d926929dd` |
| mdnssvc | https://github.com/philippe44/mdnssvc | `44e78c149d3e595dea8ce6bede7371744ff8b40d` |
| nlohmann/json | https://github.com/nlohmann/json | `07182ebc1d4d8204cd51635fbd62116c6b50da59` (v3.11.2-25) |

Local changes on top of those commits were first kept as patch files and were
folded into the source when it was vendored. Summary: nanopb generator support for
protobuf 7, login blob MAC check and connect error handling, civetweb thread
creation fixes on ESP32, Mercury reconnect/stack fixes, HTTP EOF and stream error
handling, 320 kbps with fallback, PSRAM stream buffers, and catalogue-aware track
restrictions. Test files, docs and benchmarks of nlohmann/json were dropped to
save space. Use `git log -- cspot` for details.

## Changes made in esp32-spotify-streamer

This copy was taken from https://github.com/sharkzor/spotifyesp (GPL-3.0).
On top of it:

- Tremor: added `ov_read32`, `vorbis_dsp_pcmout32` and `mdct_unroll_lap32`, which
  output 32-bit samples and keep the 9 fraction bits the 16-bit path discards.
- `TrackPlayer` uses `ov_read32` with a 4 KB buffer.
- Removed unused codecs (AAC, MP3, Opus, ALAC), audio containers, DSP, sinks and MQTT.
  The build sets `BELL_DISABLE_CODECS`, `BELL_DISABLE_SINKS` and `BELL_DISABLE_MQTT`.
