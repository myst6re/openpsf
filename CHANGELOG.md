# Changelog

## [Unreleased]

### Changed

- License: GPL-3.0-or-later (was MIT), as Highly Experimental and the AKAO code built into the library
- `open()` of a PSF file loads the embedded OpenBIOS when no BIOS was given (PSF1 only)

### Added

- Tag writing without opening the file: `write_tags(path, names, values, count)` (an empty value removes the tag, the other tags are kept as written)
- AKAO songs (`.akaom`, Final Fantasy VII and VIII, formerly OpenAKAO): opened as PSF files, with no BIOS, see `docs/akao-file-format.md`
- AKAO controls: `set_tempo()`, `set_pitch()`, `set_track_mask()`, `set_skip_measure()`, `set_muted_tracks()`, their getters and `get_song_tracks()` (false or 0 for a PSF file), also in the C API (`openpsf_set_tempo()`...)
- `tools/akaopack.py` and `tools/minipsf2akaom.sh` to make AKAO files

### VLC plugin

- Plays the AKAO songs (`.akaom`), no BIOS needed
- The standard fields (title, artist, album, date, genre, copyright, description, track number, encoded by) can be saved from Tools > Media Information, in the encoding of the file (UTF-8, else CP1252)

### DeaDBeeF plugin

- New: plays the PSF files and the AKAO songs, tags read and written in the encoding of the file; AKAO tempo, pitch and tracks, and a GTK 3 widget choosing the tracks

## [2.2.0] - 2026-12-08

### Added

- New embed OpenBIOS (for PSF1 only), use `initialize_psx_core_embedded()`

### Changed

- Allowing PS1 BIOS to read PSF1 instead of full PS2 BIOS

### VLC plugin

- Adding VLC 4 compatibility

## [2.1.0] - 2026-12-06

### Added

- Fast way to open metadata directly: `open_metadata(path)`
- Tag listing: `get_tag_count()`, `get_tag_name(index)`, `get_tag_value(index)`

### Changed

- First `decode` is faster when `end_silence_seconds` > 0
- Optimize the silence test

### Fixed

- Fix PSF stopped if long silence at start when `end_silence_seconds` > 0

### Highly Experimental (submodule)

Checked against a PSone (SCPH-102) with spubench 2.4.

- ADSR envelopes stepped as the console does it: a counter per rate and a
  step each time it overflows, with the console's step sizes. Fixes the fastest
  attack (0x3800, 0x7000, 0x7FFF on the first samples instead of 0x2000 steps),
  the fastest linear release (0x4000 steps, with the console's negative level
  for one sample), and linear sustain decreases (the 4FC7 sustain of Final
  Fantasy VIII decreased about 12% too fast). The 20 envelope traces of
  spubench match the console. Rates in tables: no CPU cost increase.
- Noise generator rewritten from psx-spx (16-bit shift register). Matches the
  PSone.
- SPU IRQ triggered by a voice: the trigger time was computed in sample
  phase instead of output samples, so an IRQ was missed when the pitch was over
  0x1000 (never triggered at 0x2000). Now within 3 samples of the console.
- Better performance.
- A reverb buffer of size zero (possible on PS2 when ESA lands on the rounded
  EEA) made the address loops hang forever. Fixed.

### VLC plugin

- Listing files is faster and needs no BIOS
- Adding extra metadata

## [2.0.0] - 2026-11-28

This version breaks the API and the ABI: see [UPGRADE.md](UPGRADE.md).

### Build and packaging

- Adding CMake
- Highly Experimental and psflib are git submodules (forks), built into the openpsf library
- Linux support
- Only `openpsf/openpsf.h` and `openpsf/openpsf_c.h` are installed

### API

- `PsfFlags` moved into the `Psf` class (=> `Psf::PsfFlags`).
- `get_bits_per_seconds` renamed `get_bits_per_sample`.
- New method to get a tag.
- C API: `openpsf_create_with_flags` replaces `openpsf_create_with_params`,
- C API: last parameter of `openpsf_open` removed, use the new function `openpsf_open_ext` instead
- C API: `openpsf_decode` returns an `int` (-1 on error)

### Changed

- Paths are UTF-8. Invalid UTF-8 fallback to ANSI like in 1.3.0
- `decode(nullptr, ...)` (forward seeking) is now faster and more accurate
- `length` and `fade` tags parsed strictly (`s`, `m:s`, `h:m:s`, with fractions)

### Fixed

- Opening silence suppression: no endless loop when the emulation ends, no
  write past the caller's buffer.
- Circular buffer used for the end silence detection.
- Fade: the product sample x remaining fade length overflowed 32 bits as soon
  as more than about 1.5 s of fade remained, giving noise at the start of long
  fades. Now computed in 64 bits.
- psflib: overflows and leaks found by fuzzing, double free in `psf2fs` on an
  invalid archive.

### Highly Experimental (submodule)

The SPU emulation was reworked and checked against real PS1 consoles
(PS1 SCPH-9002, PSone SCPH-102) with spubench.

- Interpolation: each product of the Gaussian interpolation rounded separately,
  as on the console. Matches the console exactly.
- ADPCM decoding: filters 5 to 7 decode as filter 0, as on the console;
  saturation of the third and fourth samples of each group fixed.
- Pitch capped at 0x3FFF (4 times the base rate), as on the console.
- Envelope: first decay step from the maximum level as on the console; the
  ENVX register clamps like the console's.
- Key-on: a key-on on a playing voice restarts it immediately, like the
  hardware (no more deferred key-on with a fade).
- Reverb rewritten from the psx-spx formula, with the console's rounding,
  input scale and 39-tap resampling filters. Its work area matches a PSone on
  4095 of 4096 halfwords.
- Fast-forward of the voices exact: a voice reaching the end of its sample
  while skipping stops at the same sample as when rendering.

### VLC plugin

New VLC plugin to play PSF/PSF2 with VLC
