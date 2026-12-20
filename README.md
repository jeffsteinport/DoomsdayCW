# DoomsdayCW

DoomsdayCW is offline Linux software for ham radio Morse code (CW). A small computer connects to a ham radio over USB, listens to CW, and decodes it at any speed. It can also send CW from what the operator types.

It is meant to run without the internet, including on battery backup. Anyone should be able to download it and use it with a small computer and a ham radio.

The software is written in C++ and targets Debian on both x86_64 and ARM64, including mini PCs and the Raspberry Pi 4 and 5. It supports interactive keyboard-to-CW operation and unattended listening.

Decoded CW is always shown as received. A small local language model can clean up and translate completed transmissions, and that result is shown alongside the raw decode, not in place of it. A local web interface is planned so the station can be used from the computer's own screen or from a phone or tablet on the local network.

Store-and-forward relay is part of the design, with a hard transmit lockout so the station can be kept from sending.

This repository is just getting started.

## License

DoomsdayCW is free software. It is licensed under the GNU General Public License, version 3. See the [LICENSE](LICENSE) file for the full text.
