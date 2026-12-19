# Highly Experimental

## Improvements in this fork

The SPU emulation of Highly Experimental was reworked and checked against real PS1 consoles.

- Interpolation: the console's rounding (each product of the Gaussian interpolation is rounded separately). It matches the console exactly.
- ADPCM decoding: filters 5 to 7 decode as filter 0, as on the console. Saturation of the third and fourth samples of each group was fixed.
- Pitch: capped at 0x3FFF (4 times the base rate), as on the console.
- Envelope: first decay step from the maximum level as on the console, and the ENVX register clamps like the console's.
- Key-on: a key-on on a playing voice restarts it immediately, like the hardware.
- Reverb: rewritten from the psx-spx formula, with the console's rounding, input scale and 39-tap resampling filters. Its work area matches a PSone on 4095 of 4096 halfwords.
- Tools: Use CMake instead of Visual Studio solution

## Credits

This library is a fork from kode54 works https://git.lopez-snowhill.net/chris/highly_experimental

Improvements from https://problemkaputt.de/psx-spx.htm, Mednafen behavior for edge cases. And actual tests from a PSX.
