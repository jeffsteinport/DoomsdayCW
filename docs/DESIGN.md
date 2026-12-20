# DoomsdayCW Phase 1 design notes

## Generator

Text is converted to a keying timeline using standard Morse spacing
(dit 1, dah 3, element gap 1, character gap 3, word gap 7). Dit length is
1.2 / WPM seconds. Each key-down is a sine tone with raised-cosine edges
(default 5 ms) to avoid clicks. Optional impairments:

- **QSB**: sinusoidal amplitude fading with chosen depth and period.
- **Noise**: white or band-limited Gaussian noise, scaled so that the keyed
  signal power divided by the noise power in 500 Hz equals the requested SNR.
- **QRM**: a steady carrier and/or random decaying static crashes.
- **Multiple signals**: each with its own text, tone, speed, level and start.

## Decoder

1. **Spectrogram.** Hann window of about 21 ms, 2x zero-padded FFT, 2.5 ms hop.
2. **Channel detection.** For every FFT bin two scores are computed:
   on/off *activity* (80th minus 20th percentile of bin power over time, in dB)
   and spectral *prominence* (median bin level above neighbours 150-400 Hz away).
   Peaks of the combined score are candidate tones. A steady carrier scores low
   on activity and is normally ignored.
3. **Envelope.** For each candidate the audio is mixed down so the tone is at
   0 Hz and low-pass filtered with a windowed-sinc filter (cutoff about 65 Hz).
   This keeps keying edges sharp enough for 40-60 WPM while rejecting stations
   more than about 120 Hz away.
4. **Slicing.** Local noise and signal levels are estimated from percentiles in a
   1.5 s sliding window, so slow fading moves the threshold with the signal. A
   squelch ignores audio far below the channel's own keyed level, and a short
   median filter removes spikes. Key-down/key-up runs are measured in ms.
5. **Phantom rejection.** Keying sidebands and leakage can look like extra
   tones. A candidate is dropped if its keying is in sync with a stronger one,
   or if its run lengths do not fit Morse timing (marks of 1 or 3 dits, gaps of
   1, 3 or 7 dits). If the fit is poor, runs much shorter than a dit are absorbed
   and decoding is retried, which removes noise spikes.
6. **Timing to text.** An initial dit length is estimated by clustering mark
   lengths (dits vs dahs) and cross-checking with gaps. The dit estimate then
   adapts element by element, which lets it follow speed changes. Marks are
   classified as dit/dah, gaps as element/character/word gaps, and patterns are
   looked up in the Morse table. Unknown patterns are shown as `*`.
7. **Reports.** Tone frequency (median of refined spectral peaks while keyed),
   overall WPM, and speed-tracked segments of about 8 characters.

## Known limitations

- Weak signals: good to about 6 dB SNR (500 Hz bandwidth); around 3 dB results
  are partial or rejected; at 0 dB and below signals are usually not detected.
- Simultaneous signals are separated reliably when clean. With noise, a second
  signal close in frequency or weaker may be missed.
- Deep fading combined with noise (e.g. QSB depth 0.9 with 10 dB SNR) can lose
  the signal during fades.
- Very noisy audio can add a stray "E" from a noise burst at the start or end.
- Hand-sent (fist) timing and Farnsworth spacing are not specifically handled.
- Offline only: the whole recording is processed at once. Streaming/real-time
  decoding, radio I/O, TX and the web UI are future phases.
