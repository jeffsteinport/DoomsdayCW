# DoomsdayCW

DoomsdayCW is offline Linux software for ham radio Morse code (CW). A small computer connects to a ham radio over USB, listens to CW, and decodes it at any speed. It can also send CW from what the operator types.

It is meant to run without the internet, including on battery backup. Anyone should be able to download it and use it with a small computer and a ham radio.

The software is written in C++ and targets Debian on both x86_64 and ARM64, including mini PCs and the Raspberry Pi 4 and 5. It supports interactive keyboard-to-CW operation and unattended listening.

Decoded CW is always shown as received. A small local language model can clean up and translate completed transmissions, and that result is shown alongside the raw decode, not in place of it. A local web interface is planned so the station can be used from the computer's own screen or from a phone or tablet on the local network.

Store-and-forward relay is part of the design, with a hard transmit lockout so the station can be kept from sending.

## Phase 1

Offline Linux CW (Morse code) appliance for ham radio. Phase 1 provides a
synthetic CW audio generator and a multi-channel, adaptive-speed CW decoder.

- Language: C++20
- License: GNU General Public License, version 3 (see `LICENSE`)
- Targets: x86_64 and ARM64 Linux (mini PCs, Raspberry Pi 4/5). Developed for
  Debian; the first test rig is a Dell desktop running Debian with a Yaesu FTdx10.
- Dependencies: none beyond a C++20 compiler and CMake. The FFT is bundled.

Phase 1 does **not** transmit, key the radio, or relay. Those come later, and
unattended relay will include a hard TX lockout. Decoded text is always the raw
decoder output; nothing rewrites or "corrects" it.

## Build

Debian / Raspberry Pi OS:

```sh
sudo apt install build-essential cmake
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

This produces:

- `build/dcw-gen`    synthetic CW WAV generator
- `build/dcw-decode` CW decoder for WAV files
- `build/dcw-tests`  automated accuracy tests

Run the tests:

```sh
ctest --test-dir build --output-on-failure
# or, to also save the generated WAV files:
./build/dcw-tests --wav-dir samples
```

Optional install: `sudo cmake --install build` (installs `dcw-gen` and `dcw-decode` to `/usr/local/bin`).

## Generate a sample

```sh
./build/dcw-gen -o sample.wav -t "CQ CQ DE W1AW K" -w 15 --tone 650
```

Useful options (`./build/dcw-gen --help` lists all):

| Option | Meaning |
| --- | --- |
| `-t, --text TEXT` | message to send |
| `-w, --wpm WPM` | sending speed |
| `--tone HZ` | audio tone frequency |
| `-r, --rate HZ` | sample rate (default 8000) |
| `--snr DB` | signal-to-noise ratio in a 500 Hz bandwidth |
| `--noise-band LO:HI` | limit noise to a band, e.g. `300:2700` |
| `--qsb DEPTH` | fading depth, 0 to 1 |
| `--qsb-period S` | fading cycle length in seconds |
| `--qrm-carrier HZ[:AMP]` | add a steady interfering carrier |
| `--qrm-crashes N` | add about N static crashes per minute |
| `--speed-change CHAR:WPM` | change speed from a character position |
| `--add TEXT@TONE[:WPM[:AMP]]` | add another station in the passband |
| `--seed N` | random seed |

Example with a second station in the passband (clean audio; see limitations):

```sh
./build/dcw-gen -o busy.wav -t "CQ CQ DE W1AW K" -w 18 --tone 600 \
    --add "TEST DE K2XYZ K@1000:25"
./build/dcw-decode busy.wav
```

## Decode

```sh
./build/dcw-decode sample.wav
./build/dcw-decode sample.wav --speed-track   # also show speed-tracked segments
```

Example output:

```
sample.wav: 10.90 s, 8000 Hz, 1 CW signal(s) found

[signal 1] tone 650.0 Hz, 15.0 WPM, contrast 30.0 dB
raw: CQ CQ DE W1AW K
```

Each detected CW signal is reported with its tone frequency, estimated speed and
raw decoded text. The decoder reads 8/16/24/32-bit PCM and 32-bit float WAV
files; multi-channel files are mixed to mono.

## Layout

```
src/morse.*       Morse tables, text <-> keying
src/wav.*         minimal WAV reader/writer
src/fft.*         bundled radix-2 FFT
src/generator.*   synthetic CW generator (noise, QSB, QRM, multiple signals)
src/decoder.*     multi-channel FFT + adaptive WPM decoder
tools/            dcw-gen and dcw-decode command-line tools
tests/            automated accuracy tests
```

See `docs/DESIGN.md` for a short description of how the decoder works.

## Dependencies

Phase 1 has no bundled third-party libraries. The FFT, WAV reader, and Morse tables are part of DoomsdayCW and are covered by the project license.

| Dependency | Used for | License |
| --- | --- | --- |
| C++20 compiler, such as g++ | Building | Build tool only; not included in the program |
| CMake 3.16 or newer | Building | Build tool only; not included in the program |
| GNU C Library (glibc) | Running | GNU Lesser General Public License, version 2.1 or later, with some files under other licenses |
| libstdc++ | Running | GNU General Public License, version 3 or later, with the GCC Runtime Library Exception |
| libgcc | Running | GNU General Public License, version 3 or later, with the GCC Runtime Library Exception |

On Debian or Raspberry Pi OS, install the build tools with:

```sh
sudo apt install build-essential cmake
```

## License

DoomsdayCW is free software. It is licensed under the GNU General Public License, version 3. See the [LICENSE](LICENSE) file for the full text.
