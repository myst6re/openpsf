# OpenPSF

Tiny lib to stream PSF files (PlayStation Midi) and AKAO files (Squaresoft
music on PS1).

C++ API is defined in openpsf.h and C API is defined in openpsf_c.h.

## Build

```sh
git submodule update --init
cmake -B .build
cmake --build .build -j3
cmake --install .build --prefix .deploy
```

## Usage

PSF2 files need a `hebios.bin`. PSF1 files also play with OpenBIOS (see
[./openbios-he](./openbios-he/README.md)), loaded by the first `open()` when no BIOS was given.

```cpp
Psf::initialize_psx_core("/path/to/hebios.bin"); // Optional for PSF1
Psf psf;
psf.open("/path/to/file.minipsf");
int sample_count = 1024;
int16_t data[sample_count * 2];
for (;;) {
  int read = psf.decode(data, sample_count);
  if (read < 0) {
    break; // Error
  }
  if (read == 0) {
    break; // EOF
  }
  // Use data + read
}
psf.close();
```

## AKAO files

An AKAO song (`.akaom`) holds the data of a PSF: the sequence and its instrument
banks (`.akaoi`, next to it), without the code of the game. The drivers of the
games are in `src/akao`. `Psf` opens them as PSF files, no BIOS needed:

```cpp
Psf psf;
psf.open("/path/to/file.akaom");
psf.set_tempo(40); // As the game does: tempo, pitch, track mask, measure skip, muted tracks
```

These controls return false for a PSF file. See
[docs/akao-file-format.md](docs/akao-file-format.md) for the formats;
`tools/akaopack.py` makes them from the game files or from PSF rips.

Supported games:
 - Final Fantasy VII
 - Final Fantasy VIII

## Plugins

Built apart against an installed OpenPSF (`-DCMAKE_PREFIX_PATH=<openpsf prefix>`), they
play PSF files and AKAO songs:

 - `plugins/vlc`: VLC 3 and 4 demuxer
 - `plugins/deadbeef`: DeaDBeeF decoder (`-DDEADBEEF_INCLUDE_DIR=<folder of deadbeef/deadbeef.h>`),
   with tempo and pitch settings and the field "akao tracks" for AKAO songs, plus a GTK 3 widget
   choosing the tracks of the playing AKAO song

## License

GNU General Public License version 3 or later, see [LICENSE](LICENSE).
The embedded OpenBIOS is under the MIT License, see
[openbios-he/LICENSE-OpenBIOS](openbios-he/LICENSE-OpenBIOS).

## Credits

This library shares lot of code with the Highly Experimental
PSF Decoder for foobar2000.

Many thanks to its authors:
 - kode54 (maintainer of many foobar2000 plugins)
 - Neill Corlett (author of Highly Experimental)
 - Nocash (author of psx-spx documentation and `no$psx`)
 - PCSX-Redux authors (OpenBIOS, the embedded BIOS)
 - And all project contributors
