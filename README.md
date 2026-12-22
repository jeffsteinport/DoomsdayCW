# DoomsdayCW

DoomsdayCW is offline Linux software for ham radio Morse code (CW). A small computer connects to a ham radio over USB, listens to CW, and decodes it at any speed. It can also send CW from what the operator types.

It is meant to run without the internet, including on battery backup. Anyone should be able to download it and use it with a small computer and a ham radio.

The software is written in C++ and targets Debian on both x86_64 and ARM64, including mini PCs and the Raspberry Pi 4 and 5. It supports interactive keyboard-to-CW operation and unattended listening.

Decoded CW is always shown as received. A small local language model can clean up and translate completed transmissions, and that result is shown alongside the raw decode, not in place of it. A local web interface lets the station be used from the computer's own screen or from a phone or tablet on the local network.

Store-and-forward relay is part of the design, with a hard transmit lockout so the station can be kept from sending.

## Install on Debian or Raspberry Pi OS

These packages are for 64-bit Debian 13 and 64-bit Raspberry Pi OS (the
Raspberry Pi 4 and 5). Pick the file that matches the computer:

- a PC or mini PC that says x86_64 or amd64
- a Raspberry Pi or other ARM computer that says aarch64 or arm64

Sending stays off after install. Nothing is transmitted unless you later
turn sending on from the web page, or start a program with `--enable-tx`.
The hard transmit lockout still refuses every send while it is on.

The local language model file is optional. The station works without it.
Decoded CW is shown as received, and the plain-English reading comes from
the fixed abbreviation table.

### Install from a .deb file (computer can use the internet)

Copy the `.deb` onto the computer. Then, in a terminal, go to the folder
that contains it and run one of these:

```sh
sudo apt install ./doomsdaycw_0.5.1_amd64.deb
```

```sh
sudo apt install ./doomsdaycw_0.5.1_arm64.deb
```

`apt` will also fetch the runtime libraries the program needs, if they
are not already installed.

### Install from the offline bundle (no internet)

Use this when the computer cannot reach the internet. Copy the matching
tarball onto that computer, for example with a USB stick.

On a PC:

```sh
tar -xzf doomsdaycw-0.5.1-offline-amd64.tar.gz
cd doomsdaycw-0.5.1-offline-amd64
sudo ./install.sh
```

On a Raspberry Pi or other ARM64 computer:

```sh
tar -xzf doomsdaycw-0.5.1-offline-arm64.tar.gz
cd doomsdaycw-0.5.1-offline-arm64
sudo ./install.sh
```

The script installs DoomsdayCW and the runtime library packages that are
inside the bundle. It does not use the internet. If a model file was
included, the script copies it to `/usr/share/doomsdaycw/models/`. If no
model file is included, the station still runs.

### Install from an AppImage

An AppImage is a single file. It does not need `apt`. Copy it onto the
computer, then:

```sh
chmod +x doomsdaycw-0.5.1-x86_64.AppImage
./doomsdaycw-0.5.1-x86_64.AppImage --appimage-help
```

On ARM64 use `doomsdaycw-0.5.1-aarch64.AppImage` instead.

If the AppImage will not start, the computer may be missing FUSE. Run it
like this instead:

```sh
./doomsdaycw-0.5.1-x86_64.AppImage --appimage-extract-and-run --appimage-help
```

### Start dcw-station and open the web page

After a `.deb` or offline-bundle install, start the built-in demo. No
radio is needed:

```sh
dcw-station --demo
```

Leave that terminal open. On the same computer, open a browser and go to:

```
http://localhost:8073/
```

From a phone or tablet on the same local network, open:

```
http://<this computer's address>:8073/
```

The page starts with sending off. To allow the radio to send, open
**Send**, press **Allow the radio to send**, and confirm. Use **Turn
sending off** when you want the radio to stop being able to transmit.

To listen to a radio's USB audio later:

```sh
dcw-station --alsa default
```

With an AppImage, start the same demo like this:

```sh
./doomsdaycw-0.5.1-x86_64.AppImage station --demo
```

Then open `http://localhost:8073/` the same way.

To stop the station, go back to the terminal and press Ctrl+C.

An example systemd service for unattended listening is installed as
`/usr/share/doc/doomsdaycw/doomsdaycw.service`. It is not enabled by
install. It listens only. Sending stays off, and it turns the hard
transmit lockout on.

How to rebuild the packages is in `packaging/README.md`.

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

Optional install: `sudo cmake --install build` (installs the programs that were built to `/usr/local/bin`).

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
  from a phone or tablet on the local network. It shows a live waterfall of
  the received audio, the live raw decode, and completed transmissions with
  raw decoded CW beside the model output.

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
./build/dcw-station --sim-band --rig-model dummy --tx-lockout
                                             # simulated 20 m CW band and dummy radio
./build/dcw-station --alsa default           # capture from an ALSA device
```

Then open `http://localhost:8073/` on the computer, or
`http://<computer's LAN address>:8073/` from a phone on the same network.

Useful options (`./build/dcw-station --help` lists all):

| Option | Meaning |
| --- | --- |
| `--sim-band` | simulated 20 m CW band whose tones follow the radio dial (for testing without a radio) |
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
A packaged install looks in those same system directories. The station
still runs if no model file is found.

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

## Phase 3: radio control, keyboard sending and station features

Phase 3 adds Hamlib CAT radio control, a DTR/RTS serial CW keyer, keyboard
sending for beginners, a station config file, suggested replies, a contact
log, and radio detection. The planned live test on the Debian Dell desktop
with a Yaesu FTdx10 has **not** been done yet. Phase 3 was tested with
Hamlib's dummy rig, a simulated FTdx10 CAT responder on a pseudo-terminal,
recorded keying line changes, and a pseudo-terminal with simulated modem
control lines.

### Sending is off by default

Nothing keys or transmits unless sending is explicitly enabled. On
`dcw-station`, turn sending on from the web page: open **Send**, press
**Allow the radio to send**, and confirm that the radio can then send.
**Turn sending off** is on the same card. Sending starts off every time
the program starts, unless it was started with `--enable-tx`. The command
line flag is still accepted, and the web page can turn that sending off
again.

Without sending enabled, `dcw-rig send` only shows what would be sent, and
PTT on is refused. PTT off is always allowed. The Send button on the web
page stays disabled while sending is off. Listen before transmit: if another station is
sending on the channel (or stopped less than 3 seconds ago), the message is
held, the page says so, and it is sent when the channel is clear. A held
message can be cancelled, and a transmission in progress can be stopped,
which releases the key. The hard transmit lockout still blocks every send
even if sending is on. Turning the lockout on never turns sending on.

### Sending from the web page

The keying serial port is set with `key_device` in the station config, or
`--key-device PATH`. `key_line = dtr` or `rts` (or `--key-line`) chooses the
line, and `invert_key = yes` (or `--invert-key`) keys when the line is low.
The port is opened only when sending is enabled, and opening it puts the key
up. If sending is enabled but no keying port is configured or it cannot be
opened, the page says so and nothing is sent. Turning sending off from the
page releases the key and closes the keying port.


### Build Phase 3

```sh
sudo apt install libhamlib-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

This also builds `build/dcw-rig`. If Hamlib is not found, the programs still
build, and radio control reports that it is unavailable.

### Station configuration

Settings are read from `~/.config/doomsdaycw/config` (or
`$XDG_CONFIG_HOME/doomsdaycw/config`). Use `--config FILE` to choose another
file. One `key = value` per line; lines starting with `#` are comments.

```
callsign = K2ABC
name = Jeff
qth = Grand Rapids
wpm = 18
timezone = America/Detroit
rig_model = 1042
rig_device = /dev/ttyUSB0
rig_baud = 38400
key_device = /dev/ttyUSB1
key_line = dtr
```

- `callsign`, `name`, `qth`: used in suggested replies, the CQ message and
  the send preview. If no call sign is set, none is invented.
- `wpm`: default sending speed. The preview uses the speed of the last
  decoded station when one has been heard.
- `timezone`: local time zone for display, for example `America/Detroit`.
  UTC is always shown as well.
- `rig_model`, `rig_device`, `rig_baud`: the radio chosen in the web UI or by
  detection.
- `key_device`, `key_line`, `invert_key`: the serial port and line that key
  the radio for sending from the web page.

`dcw-rig config` prints the settings in use.

### Keyboard sending

```sh
dcw-rig preview "thanks for the call, my name is Jeff"
dcw-rig send --wpm 18 --key-device /dev/ttyUSB1 --key-line dtr "CQ CQ DE K2ABC K"
```

Typed English is turned into the usual CW abbreviations with a fixed table.
Ordinary words that have no abbreviation are sent spelled out, so free
conversation such as emergency or news messages works. The preview shows
what was typed, what will be sent, and the plain-English reading.
`--literal` sends text that is already CW abbreviations. `--add-id` adds
`DE <call sign>`, and a message that ends a contact gets the call sign
before the final `SK` or `CL`.

### Automatic identification

When sending from the web page is enabled, `dcw-station` identifies
automatically with the configured call sign by adding `DE <call sign>`:

- to a message that ends the contact (`SK` or `CL`), and
- to the next message sent once 10 minutes have passed since this station
  last identified in the contact (or since it started sending in the
  contact without identifying).

The call sign is not added to every message. A message that already contains
`DE <call sign>`, such as the CQ call, counts as an identification. If no
call sign is configured, none is invented, and the log notes that
identification is due. The preview shows the identification that will be
added. `dcw-rig send` is a one-shot command and has no timer; it adds the
identification at the end of a contact or with `--add-id`.

`dcw-rig send` drives DTR or RTS on the keying serial port with standard
Morse timing. Use `--dry-run --record FILE` to record the planned line
changes without opening a port.

### Radio control (Hamlib CAT)

```sh
dcw-rig models ftdx          # list Hamlib models
dcw-rig cat --model ftdx10 --rig-device /dev/ttyUSB0 --status
dcw-rig cat --model dummy --set-freq 14060000 --set-mode CW
```

The web UI shows the radio's frequency and mode, or says the radio is not
connected. It can set frequency and mode, and the receive controls AF, RF,
CW pitch, IF shift, AGC, noise blanker, noise reduction and auto notch when
the radio supports them. If the radio is lost, the page says so and does not
pretend a setting was changed. When the radio is connected and in CW, the
audio waterfall scale is labelled with radio frequencies from the dial
frequency. Click or tap a signal on that picture to tune the radio so the
signal sits on the listening tone. The live picture still shows only the
slice the radio is hearing now, about 0 to 3000 Hz of received audio. That
is roughly 3 kHz of radio spectrum around the dial, not the whole band.

The USB cable on the FTdx10 carries CAT control and receive audio. It does
not carry the radio's own wide spectrum-scope picture; that picture leaves
the radio on the ACC socket, which this program does not use. To see a
wider range, use **Look around nearby** or **Look around this band's CW
part**. The program then moves the receive frequency across the chosen
range, listens briefly at each step, and draws where signals were heard.
That wider picture is a look-around, not a live waterfall of the whole
band. Looking around pauses copying until it finishes, then puts the radio
back. Click a mark to tune there. Looking around and clicking never
transmit. Choosing a band, typing a frequency, or clicking a signal stops
a look-around and leaves the radio on the frequency you chose, instead of
putting it back where the look-around started. A station that is silent
during the brief listen at its frequency can be missed, and a later
look-around may show it.

### Radio list and auto-detect

The web UI lists all Hamlib radio models with a search box, so the operator
can pick the model, enter the port and baud, and connect. **Auto-detect
radio** looks at `/dev/serial/by-id`, `/dev/ttyUSB*` and `/dev/ttyACM*`,
listens at likely CAT speeds, and asks radios that answer for their
frequency and ID with read-only queries. It never turns on PTT or keys.
Detection tries the FTdx10 first, then other Yaesu, Kenwood, Elecraft and
Icom models. When a Yaesu radio reports its model ID, that ID names the
model. If more than one match is possible, the page lists the candidates and
the operator chooses one. The chosen model, port and baud are saved in the
station config. If no port is found or nothing answers, the page says so.

Detection is not completely passive: before listening, it sends the
read-only queries `ID;`, `FA;` and the CI-V read-frequency command, and
Hamlib's open sequence can send `AI0;` (auto-information off) to a Yaesu
radio.

### Web UI station features

- Suggested replies after each completed received message, with a plain
  English label and the CW that would be sent. Pressing one only fills the
  preview. A custom message can always be typed instead.
- **Call anyone (CQ)** prepares `CQ CQ CQ DE <call> <call> K`.
- Saved custom message buttons.
- Alert when a decoded message contains CQ or the configured call sign.
- Letters the decoder is unsure of are marked with `?` after the letter. The
  raw decoded text is still shown.
- Replay of received audio clips saved locally.
- Contact log with local time and UTC, and export to CSV.
- A glossary of common CW abbreviations.

### Phase 3 limitations

- Not tested on a real radio, serial adapter or the Dell desktop.
- The live waterfall is the received audio only. A wider look-around was
  tested with Hamlib's dummy rig and `--sim-band`, not with an FTdx10.
  Click-to-tune and CAT frequency changes were tested on the dummy rig.
- Pseudo-terminals do not support modem control lines, so DTR/RTS keying was
  tested with recorded line changes and simulated modem lines.
- Sending from the web page was tested with simulated modem control lines on
  a pseudo-terminal, not with a real keying interface.
- The identification timer is saved next to the station config file
  (`<config>.id-state`), so it survives a restart, and `dcw-rig send` uses
  the same saved timer when it really keys the serial port. A dry run does
  not change it. The saved time is clock time, so changing the computer's
  clock can change when identification becomes due.
- A message held because the channel is busy is sent automatically when the
  channel has been clear for 3 seconds, unless it is cancelled.
- Receive controls that answer are read again every time the page asks for
  the radio status (about every 2 seconds). A control that does not answer is
  asked again every 30 seconds, at most 10 times per connection.
- Auto-detect tries a list of likely models, not every Hamlib model. Other
  radios can still be chosen by hand from the list.

## Improvements and Phase 4 start

### Easier to use

- The page is arranged so listening, the decoded text, the radio, and
  sending can be found without hunting through folds. On a computer screen,
  listening stays on the left and the radio and send controls stay on the
  right. On a phone, **Listen**, **Radio**, **Send**, and **Log** are
  separate pages reached from the buttons at the top and bottom.
- The top of the page shows **Sending: OFF**, **Sending: ON** or **Sending:
  blocked by lockout**, and **Radio: connected** or **Radio: not connected**.
- Sending is turned on and off from the **Send** page. Turning it on asks
  you to confirm that the radio can then send.
- A **Before you start** box explains in plain words what is missing: no call
  sign, no radio, or sending enabled without a keying port.
- **Your station details** can be entered on the page (call sign, name,
  location, sending speed) and are saved in the station config file. A call
  sign must contain letters and numbers. No call sign is ever invented.
- Received messages show the raw decoded CW beside a **Plain English**
  reading made from the fixed abbreviation table. This is shown even when the
  local model is off. The model's copy of the raw text is available under a
  small fold-out and never replaces the raw text.
- The frequency can be typed in MHz (`7.030`) or Hz (`7030000`).
- The Radio page shows the radio frequency, step buttons, band buttons
  for the usual CW spots, and a wider look-around picture. Labels are in
  plain words for someone who has not used CW.
- The contact log keeps one line per sent message. A message that was held or
  queued is updated with its result (sent, stopped, not sent) instead of
  getting a second line. Statuses are shown in plain words.
- Typing "this is" in ordinary English is no longer turned into `DE`.

### Phase 4: transmit lockout, relay and band hopping

These are off by default and were tested only with simulations.

- **Hard transmit lockout.** `--tx-lockout`, `tx_lockout = yes` in the config,
  or the **Turn transmit lockout ON** button on the page. While the lockout is
  on, nothing is sent, even if sending is on: web sending, relay forwarding,
  CAT PTT on, and `dcw-rig send` are refused. A transmission in progress is
  stopped and the key is released. A held message is dropped and logged as
  not sent. Turning the lockout off never turns sending on by itself. The
  button saves the setting in the config.
- **Store-and-forward relay.** Start with `--relay`, or turn the relay on from
  the page. Received messages are stored in a relay list on the page. When
  sending is enabled, the lockout is off, a keyer is available and the
  channel has been clear, the oldest stored message is forwarded as it was
  received. Forwarded messages follow the same identification rules. A
  stored message can be dropped from the page. If sending is off or the
  lockout is on, messages are stored but not forwarded.
- **Band hopping.** `--hop-freqs 7.030,14060000 --hop-interval 300` makes the
  station listen on those frequencies in turn, using CAT to change the
  receive frequency. Frequencies can be in MHz, kHz or Hz. Hopping never
  transmits and waits while a message is being sent or held. It needs a
  connected radio. It does not scan a band and does not interrupt listening
  except for the moment the frequency changes.

### Real-world scenario tests

`dcw-scenario-tests` (ctest name `real_world_scenarios`) generates synthetic
CW for weak signals, fading, signals that come and go, noise, static crashes,
a nearby carrier, overlapping stations, speed changes, slow and fast sending,
different tone pitches, and uneven hand-sent timing. It prints the accuracy
of each scenario. Scenarios that the decoder still handles poorly are
reported as "known weak" and do not fail the test.

The decoder now copies dahs that are 2 or 4.5 times a dit, 5 WPM sending
with noise, a carrier 100 Hz away, overlapping stations that are close
together or unequal in level, a beginner fist, short word gaps, and a
second station that sends only briefly. A very weak signal at SNR 0 dB or SNR -1 dB is now copied in large part.
The decoder retries with a narrower filter and a smoothed envelope only
after the ordinary copy has already failed. A long weak copy whose marks
still look like Morse may be kept when its timing fit is only a little
above the ordinary limit, and only when it is not a weaker image of
another station. Deep or slow fading with noise, and signals that come
and go, are still only partly copied. SNR -3 dB usually still copies
nothing, and a very sloppy fist is still rejected. The ordinary 0.13
timing-fit limit is unchanged for other copies, so clean signals and
streaming decode stay reliable. Noise-only audio produced no decoded
signal in 20 test files.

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
src/rftune.*      click-to-tune mapping and look-around plan
src/bandsim.*     simulated band audio for testing without a radio
src/store.*       Phase 2 SQLite burst log
src/llm.*         Phase 2 in-process llama.cpp worker
src/http_server.* Phase 2 embedded HTTP server with Server-Sent Events
web/index.html    Phase 2 web UI, embedded in dcw-station
tools/            dcw-gen, dcw-decode, dcw-station and dcw-rig command-line tools
src/cat.*         Phase 3 Hamlib CAT radio control
src/detect.*      Phase 3 radio detection
src/keyer.*       Phase 3 DTR/RTS CW keyer
src/sendtext.*    Phase 3 English to CW abbreviations for sending
src/config.*      Phase 3 station configuration
src/replies.*     Phase 3 suggested replies
src/stationid.*   Phase 3 station identification planning
src/txgate.*      Phase 3 sending enable gate
src/tz.*          Phase 3 time zone display
tests/            automated accuracy, streaming and storage tests
packaging/        scripts that build the .deb, AppImage and offline bundle
```

See `docs/DESIGN.md` for a short description of how the decoder works.

## Dependencies

These are the libraries whose code the built programs use. The FFT, WAV reader, Morse tables, HTTP server and web UI are part of DoomsdayCW. Model files are loaded at run time and are not part of the program; see [Model file](#model-file).

| Dependency | Used for | License |
| --- | --- | --- |
| [GNU C Library](https://www.gnu.org/software/libc/) | C library and math library | [LGPL 2.1 or later](https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html), with some files under other licenses |
| [libstdc++](https://gcc.gnu.org/onlinedocs/libstdc++/) | C++ standard library | [GPL 3 or later](https://www.gnu.org/licenses/gpl-3.0.html) with the [GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.html) |
| [libgcc](https://gcc.gnu.org/) | GCC runtime support | [GPL 3 or later](https://www.gnu.org/licenses/gpl-3.0.html) with the [GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.html) |
| [SQLite](https://www.sqlite.org/) | Phase 2 log of decoded bursts and the Phase 3 contact log and saved messages | [Public domain](https://www.sqlite.org/copyright.html) |
| [ALSA library (libasound)](https://www.alsa-project.org/) | Phase 2 audio capture | [LGPL 2.1 or later](https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html) |
| [llama.cpp](https://github.com/ggml-org/llama.cpp) and ggml | Phase 2 local language model, linked into dcw-station | [MIT](https://github.com/ggml-org/llama.cpp/blob/master/LICENSE) |
| [libgomp](https://gcc.gnu.org/onlinedocs/libgomp/) | OpenMP runtime used by ggml | [GPL 3 or later](https://www.gnu.org/licenses/gpl-3.0.html) with the [GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.html) |
| [Hamlib](http://www.hamlib.org) (libhamlib) | Phase 3 radio control (CAT) and radio detection | [LGPL 2.1 or later](https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html) |
| [libusb](https://libusb.info/) | used by libhamlib | [LGPL 2.1 or later](https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html) |
| [libudev](https://www.freedesktop.org/software/systemd/man/libudev.html) | used by libhamlib | [LGPL 2.1 or later](https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html) |
| [libcap](https://sites.google.com/site/fullycapable/) | used by libhamlib | [BSD 3-clause](https://opensource.org/license/bsd-3-clause) or [GPL 2](https://www.gnu.org/licenses/old-licenses/gpl-2.0.html) |

## License

DoomsdayCW is free software. It is licensed under the GNU General Public License, version 3. See the [LICENSE](LICENSE) file for the full text.
