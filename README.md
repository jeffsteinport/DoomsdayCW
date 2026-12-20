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

## Phase 2: offline test bench

Phase 2 adds `dcw-station`, which decodes CW live as audio arrives and serves a
local web UI. It is an offline test bench: no radio is needed, and nothing
transmits, keys a radio, or relays.

- **Live decoding.** Audio is decoded as it arrives. Each tone being copied has
  a live partial text, and when the tone has been quiet for a few seconds the
  transmission is closed as a completed burst. Input above 12 kHz is resampled
  to 8 kHz internally.
- **Audio sources.** A WAV file played back in real time, an ALSA capture
  device, or a built-in synthetic demo signal.
- **SQLite log.** Every completed burst is stored with its time, tone, speed,
  source, raw decoded text, and the model result in separate columns.
- **Local language model.** llama.cpp is linked into the program. It only sees
  the raw text of a burst after the burst is complete, and its cleanup and
  English rendering are stored and shown next to the raw text, never in place
  of it. If no model file is found, the program still runs, shows raw CW, and
  reports the model as unavailable.
- **Web UI.** Served by the program itself on port 8073, on the computer and
  from a phone or tablet on the local network. It shows a live waterfall, the
  live raw decode, and completed transmissions with raw decoded CW beside the
  model output.

### Build Phase 2

Debian / Raspberry Pi OS:

```sh
sudo apt install build-essential cmake libsqlite3-dev libasound2-dev
git clone https://github.com/ggml-org/llama.cpp
cmake -S llama.cpp -B llama.cpp/build -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=OFF -DLLAMA_BUILD_TESTS=OFF -DLLAMA_CURL=OFF
cmake --build llama.cpp/build -j --target llama

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DDCW_LLAMA_DIR=$PWD/llama.cpp
cmake --build build -j
```

Without `-DDCW_LLAMA_DIR`, `dcw-station` is still built, and it reports the
model as unavailable. Without the SQLite development files, `dcw-station` is
not built and the Phase 1 tools still are. `-DDCW_ALSA=OFF` builds without ALSA
capture.

Phase 2 adds these programs:

- `build/dcw-station`       live decoder, SQLite log, model worker and web UI
- `build/dcw-stream-tests`  streaming decode tests
- `build/dcw-store-tests`   SQLite storage tests

### Run the test bench

```sh
./build/dcw-gen -o sample.wav -t "CQ CQ DE W1AW K" -w 20 --tone 650 --snr 15
./build/dcw-station --wav sample.wav          # play the file back in real time
./build/dcw-station --demo                   # synthetic CW, repeating
./build/dcw-station --alsa default           # capture from an ALSA device
```

Then open `http://localhost:8073/` on the computer, or
`http://<computer's LAN address>:8073/` from a phone on the same network.

Useful options (`./build/dcw-station --help` lists all):

| Option | Meaning |
| --- | --- |
| `--loop` | repeat the WAV file |
| `--fast` | play the WAV file as fast as possible instead of in real time |
| `--port N` | web UI port (default 8073) |
| `--bind ADDR` | bind address (default `0.0.0.0`) |
| `--db FILE` | SQLite log file (default `doomsdaycw.sqlite`) |
| `--model FILE` | GGUF model file |
| `--no-llm` | do not use a language model |
| `--threads N` | threads for the language model |
| `--exit-after` | exit after the audio ends and model work is finished |

### Model file

No model is included in the repository. Put a GGUF instruct model in
`models/` next to where you start `dcw-station`, or pass `--model FILE`, or set
`DCW_MODEL`. The program also looks in `~/.local/share/doomsdaycw/models/`,
`/usr/local/share/doomsdaycw/models/` and `/usr/share/doomsdaycw/models/`.

The model used for testing was Qwen2.5-0.5B-Instruct, 4-bit quantized
(`qwen2.5-0.5b-instruct-q4_k_m.gguf`, about 490 MB, Apache License 2.0). On the
test machine it answered in about 1 to 2 seconds per burst. SmolLM2-360M-Instruct
(8-bit) was also tried.

The displayed English line is **not** written freely by the model. It is made
from a fixed abbreviation table in `src/llm.cpp`, so a beginner who does not
know CW abbreviations can read it. Each abbreviation in the raw text is
replaced by plain words, for example CQ = "calling any station",
DE = "from", R = "received", TNX = "thanks", FER = "for", UR = "your",
RST = "signal report", NAME = "my name is", QTH = "my location is",
HW = "how are you copying?", 73 = "best regards", K = "over",
SK = "end of contact". Common Q-codes are expanded too, such as
QRZ = "who is calling me?", QSL = "I confirm receipt",
QRM = "interference from other stations", QRN = "static noise",
QSB = "fading signal", QRP = "low power", QRO = "high power" and
QSY = "change frequency". Call signs, numbers, names and other words are
copied unchanged. Nothing is added that was not sent: a greeting or a location
appears only if its abbreviation or name is in the raw text.

The CLEAN line is the model's copy of the raw text. It is used only if it is
the raw text with spacing changes at most; otherwise the raw text is shown.
As a final check, if the displayed text still contains words that are not in
the raw text and are not ordinary English or a table expansion of an
abbreviation in the raw text, the CLEAN line falls back to the raw text. The
raw decoded CW is never changed and is always shown.

For example, the raw text `E R R TNX FER CALL UR RST 579 NAME BOB 73 SK I`
is displayed as:

```
CLEAN: E R R TNX FER CALL UR RST 579 NAME BOB 73 SK I
ENGLISH: E received received thanks for CALL your signal report 579 my name is BOB best regards end of contact I
```

Earlier builds let the small model write the English line freely, and it
sometimes added details that were not sent. For the same raw text,
Qwen2.5-0.5B answered "Good evening, your signal report is 579, my name is Bob,
my location is Denver. I'm over." That model text is no longer displayed.

The table expansion is word by word, so it reads a little stiffly, and an
abbreviation that is not in the table stays as it was sent.

### Sending later

Phase 2 does not transmit. Later keyboard sending must let a beginner type
ordinary English, and the program will turn it into the usual CW
abbreviations. The operator should see both what they typed and what will be
sent, and should not need to know the abbreviations.

### Phase 2 limitations

- A burst is closed after about 3 seconds of silence on its tone (longer at
  very slow speeds), so the completed line appears a few seconds after the
  station stops sending.
- Noise at the start or end of a burst can add a stray letter such as "E",
  as in Phase 1.
- Live decoding re-runs the decoder on recent audio several times a second.
  On a slow computer updates become less frequent, up to every 3 seconds.
- ALSA capture was checked only to open and run on a computer without a sound
  card; it has not been tested with real audio hardware.
- The web server has no login and no encryption. Use it only on a trusted
  local network.

## Layout

```
src/morse.*       Morse tables, text <-> keying
src/wav.*         minimal WAV reader/writer
src/fft.*         bundled radix-2 FFT
src/generator.*   synthetic CW generator (noise, QSB, QRM, multiple signals)
src/decoder.*     multi-channel FFT + adaptive WPM decoder
src/stream.*      Phase 2 streaming decoder and waterfall
src/store.*       Phase 2 SQLite burst log
src/llm.*         Phase 2 in-process llama.cpp worker
src/http_server.* Phase 2 embedded HTTP server with Server-Sent Events
web/index.html    Phase 2 web UI, embedded in dcw-station
tools/            dcw-gen, dcw-decode and dcw-station command-line tools
tests/            automated accuracy, streaming and storage tests
```

See `docs/DESIGN.md` for a short description of how the decoder works.

## Dependencies

These are the libraries whose code the built programs use. The FFT, WAV reader, Morse tables, HTTP server and web UI are part of DoomsdayCW. Model files are loaded at run time and are not part of the program; see [Model file](#model-file).

| Dependency | Used for | License |
| --- | --- | --- |
| [GNU C Library](https://www.gnu.org/software/libc/) | C library and math library | [LGPL 2.1 or later](https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html), with some files under other licenses |
| [libstdc++](https://gcc.gnu.org/onlinedocs/libstdc++/) | C++ standard library | [GPL 3 or later](https://www.gnu.org/licenses/gpl-3.0.html) with the [GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.html) |
| [libgcc](https://gcc.gnu.org/) | GCC runtime support | [GPL 3 or later](https://www.gnu.org/licenses/gpl-3.0.html) with the [GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.html) |
| [SQLite](https://www.sqlite.org/) | Phase 2 log of decoded bursts | [Public domain](https://www.sqlite.org/copyright.html) |
| [ALSA library (libasound)](https://www.alsa-project.org/) | Phase 2 audio capture | [LGPL 2.1 or later](https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html) |
| [llama.cpp](https://github.com/ggml-org/llama.cpp) and ggml | Phase 2 local language model, linked into dcw-station | [MIT](https://github.com/ggml-org/llama.cpp/blob/master/LICENSE) |
| [libgomp](https://gcc.gnu.org/onlinedocs/libgomp/) | OpenMP runtime used by ggml | [GPL 3 or later](https://www.gnu.org/licenses/gpl-3.0.html) with the [GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.html) |

## License

DoomsdayCW is free software. It is licensed under the GNU General Public License, version 3. See the [LICENSE](LICENSE) file for the full text.
