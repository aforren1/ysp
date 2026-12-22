# Changelog

One entry per release of a header or a binding: the date, the name and
version, and what changed for a caller. Newest first. Entries before
2026-12-21 are in the git history of each header
(`git log -- include/ysp/<name>.h`).

## 2026-12-22: audio.h 0.10.3

- ALSA exclusive output (AUTO on Linux) asks for the project rate. A
  project at a rate the card offers opens at that rate (44100 Hz on
  `hw:0,0` was refused before). A rate the card does not offer is refused
  with the rate advice, on the output and on an exclusive input, not as a
  conversion. A DUPLEX input at a rate other than the output's gets its
  own advice. ALSA shared mode is unchanged.

## 2026-12-22: audio.h 0.10.2

- The refusal of a device rate that is not the project's gives advice for
  the backend that opened the device (WASAPI, CoreAudio, ALSA, PulseAudio,
  Web, CUSTOM), on the output and the input. Only WASAPI names the Windows
  Default Format.
