# AKAO file formats: `.akaom` and `.akaoi`

Two file types, one container:

- `.akaom` (AKAO music): one song, played by OpenPSF (`src/akao`).
- `.akaoi` (AKAO instruments): instrument banks shared by several songs,
  loaded through the `_lib` tags of the `.akaom` files.

All values are little-endian.

## Container

| Offset | Type | Content |
|---|---|---|
| 0x00 | char[4] | magic: `AKM\0` (`.akaom`) or `AKI\0` (`.akaoi`) |
| 0x04 | u8 | format version: 1 |
| 0x05 | u8 | driver: 1 = Final Fantasy VII, 2 = Final Fantasy VIII |
| 0x06 | u16 | reserved, 0 |
| 0x08 | u32 | uncompressed size of the chunks |
| 0x0C | u32 | compressed size (N) |
| 0x10 | u32 | CRC-32 of the compressed data |
| 0x14 | N bytes | chunks, compressed with zlib (`compress()`) |
| 0x14 + N | | optional tags |

The driver of an `.akaoi` must match the driver of the `.akaom` using it.

### Tags

As in PSF files: the text `[TAG]`, then one `name=value` per line (`\n`),
in UTF-8. Names are case-insensitive. A name given several times keeps its
values joined with `\n`.

- `_lib`, `_lib2`, `_lib3`...: `.akaoi` files to load before the chunks of
  this file, in this order. Paths are relative to the folder of the file
  holding the tag. An `.akaoi` can itself have `_lib` tags (loaded first).
- `length`, `fade`: as in PSF files (`s`, `m:s` or `h:m:s`, with an optional
  fraction).
- `_track_mask`: tracks of the song to play, `0x` and hexadecimal digits, or
  decimal digits (bit N: track N, 0: all the tracks), as `OpenAkao::set_track_mask`
  (ignored when the driver cannot do it). `akaopack from-psf` writes it for
  the concert rips of Final Fantasy VIII.
- `_skip_measure`: measure to start at (decimal, or `0x` and hexadecimal), as
  `OpenAkao::set_skip_measure` (Final Fantasy VIII).
- `title`, `artist`, `game`, `year`, `genre`, `comment`, `copyright`...:
  free metadata.

### Chunks

The uncompressed data is a list of chunks, until its end:

| Offset | Type | Content |
|---|---|---|
| 0x0 | char[4] | identifier |
| 0x4 | u32 | size of the content (S) |
| 0x8 | S bytes | content |

Chunk contents are the game data, byte for byte, so that no conversion can
alter them. A reader skips the chunks it does not know.

| Identifier | Content | Driver |
|---|---|---|
| `SEQ ` | the AKAO sequence, from its `AKAO` header to its end | FF7, FF8 |
| `CHNL` | the 24 bytes that follow the sequence in an FF8 music file (the driver can read them, see below) | FF8 |
| `IDAT` | u32 first instrument slot, then an instrument table (`INSTR.DAT`, 64-byte entries) | FF7 |
| `IALL` | samples, as `INSTR.ALL`: u32 SPU RAM address, u32 sample size, 8 reserved bytes, samples | FF7 |
| `BANK` | an FF8 instrument bank, see below | FF8 |

Loading order: the `_lib` files (recursively), then the chunks of the file in
their order. A bank or a table loaded later overwrites what it covers, as the
game does (One-Winged Angel overwrites part of the FF7 bank).

## Final Fantasy VII

- `ff7.akaoi`: `IDAT` (first slot 0x00) with `INSTR.DAT`, `IALL` with
  `INSTR.ALL` (to 0x1010).
- `ff7-owa.akaoi`: `_lib=ff7.akaoi`, `IDAT` (first slot 0x35) with
  `INSTR2.DAT`, `IALL` with `INSTR2.ALL` (to 0x38560).
- A song: `SEQ ` only, with `_lib=ff7.akaoi` (`_lib=ff7-owa.akaoi` for
  One-Winged Angel).

## Final Fantasy VIII

An instrument bank (`BANK` chunk):

| Offset | Type | Content |
|---|---|---|
| 0x00 | char[4] | `AKAO` |
| 0x04 | u16 | identifier |
| 0x10 | u32 | SPU RAM address of the samples |
| 0x14 | u32 | size of the samples (S) |
| 0x18 | u32 | first instrument |
| 0x1C | u32 | instrument count (N) |
| 0x20 | 32 bytes | reserved, zeros |
| 0x40 | N x 16 bytes | instruments |
| 0x40 + N x 16 | S bytes | samples |

The music bank of the disc ends 0x20 bytes before 0x40 + N x 16 + S: the game
transfers zeros past its end. The chunk always holds the S bytes (zeros
added).

- `ff8.akaoi`: two `BANK`, in this order: the bank at 0x800C0000 of the PSF
  library (instruments 0x00 to 0xFF, to 0x3100: a few songs use some of
  them, the Chocobo songs for instance), then the music bank of the disc
  (instruments 0x20 to 0x3F, to 0xB000).
- A song: `SEQ `, `CHNL`, and `BANK` with its own instruments (0x40 and up,
  to 0x2B000), with `_lib=ff8.akaoi`.
- Songs with the same bank (the concert rips): the bank in an `.akaoi`
  (`concert.akaoi`: `_lib=ff8.akaoi`, `BANK`), the songs with `SEQ `, `CHNL`
  and `_lib=concert.akaoi` (`akaopack.py share-bank`).

In the game's memory, `CHNL` and the bank of the song follow the sequence:
the driver reads the drum kit and the key split tables past the end of the
sequence when a song asks for it, so it keeps the three chunks together, in
this order. Without a `BANK` after `CHNL`, the bank that follows them is the
last one loaded before the sequence (the shared bank).
