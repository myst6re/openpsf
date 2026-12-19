# UPGRADE

## Upgrading from openakao to openpsf

openakao is now part of openpsf: link `openpsf::openpsf` instead of
`openakao::openakao`. openpsf is now under the GPL-3.0-or-later (was MIT).

| openakao | openpsf |
|---|---|
| `openakao/openakao.h`, `OpenAkao` | `openpsf/openpsf.h`, `Psf` |
| `open_tags()` | `open_metadata()` |
| Other methods | Same names |
| `openakao_c.h`, `openakao_*()`, `AKAO*` | `openpsf_c.h`, `openpsf_*()`, `PSF*` |
| `openakao_open_tags()` | `openpsf_open_metadata()` |

No BIOS is needed for AKAO files. `Psf::NoReverb` also applies to them.

## Upgrading from openpsf 1.x to 2.0

openpsf 2.0 breaks the API and the ABI.

### Build and packaging

- CMake is now required
- Only `openpsf/openpsf.h` and `openpsf/openpsf_c.h` are installed. Other headers are private now.
- highly_experimental and psflib are now in git submodules and compiled inside openpsf lib

### C++ API (`openpsf.h`)

| 1.x | 2.0 |
|---|---|
| `PsfFlags` | `Psf::PsfFlags` |
| `NoSimulateFrequencyResponse` | Removed |
| `get_bits_per_seconds()` | Renamed to `get_bits_per_sample()` |

- Psf class cannot be copied anymore.
- private headers are not exposed anymore

### C API (`openpsf_c.h`)

| 1.x | 2.0 |
|---|---|
| `openpsf_create_with_params(reverb, simulate_frequency_response, suppress_opening_silence, end_silence_seconds)` | Replaced by `openpsf_create_with_flags(flags, end_silence_seconds)` |
| `openpsf_open(self, path, infinite)` | `openpsf_open(self, path)`, or `openpsf_open_ext(self, path, infinite, default_length, default_fade)` |
| `size_t openpsf_decode(self, data, unsigned int count)` | `int openpsf_decode(self, data, int count)`: -1 on error |
| `openpsf_get_bits_per_seconds` | Renamed to `openpsf_get_bits_per_sample` |

Converting the old creation parameters:

```c
// 1.x
PSF* psf = openpsf_create_with_params(reverb, true, suppress, 5);

// 2.0
int flags = 0;
if (!reverb)  flags |= OPENPSF_NO_REVERB;
if (suppress) flags |= OPENPSF_SUPPRESS_OPENING_SILENCE;
PSF* psf = openpsf_create_with_flags(flags, 5);
```

### Behaviour changes

- Paths are UTF-8: On Windows they are converted to UTF-16 to open the file. A path that is not valid UTF-8 is read in the ANSI code page, so programs that still pass ANSI paths keep working.
