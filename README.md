# OpenPSF

Tiny lib to stream PSF files (PlayStation Midi).

C++ API is defined in openpsf.h and C API is defined in openpsf_c.h.

## Build

```sh
git submodule update --init
cmake -B .build
cmake --build .build -j3
cmake --install .build --prefix .deploy
```

## Usage

OpenPSF uses OpenBIOS for PSF1 by default (see [./openbios-he](./openbios-he/README.md)).
For PSF2, you need `hebios.bin`.

```cpp
Psf::initialize_psx_core_embedded(); // Or Psf::initialize_psx_core("/path/to/hebios.bin");
Psf psf;
psf.open("/path/to/file.minipsf");
int sample_count = 1024;
int16_t data[sample_count];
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

## Credits

This library shares lot of code with the Highly Experimental
PSF Decoder for foobar2000.

Many thanks to its authors:
 - kode54 (maintainer of many foobar2000 plugins)
 - Neill Corlett (author of Highly Experimental)
 - Nocash (author of psx-spx documentation and `no$psx`)
 - PCSX-Redux authors (OpenBIOS, the embedded BIOS)
 - And all project contributors
