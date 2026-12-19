#!/usr/bin/env python3
"""Builds AKAO files (.akaom, .akaoi), see docs/akao-file-format.md.

  akaopack.py ff7-instr INSTR.DAT INSTR.ALL --slot 0 -o ff7.akaoi
  akaopack.py ff7-instr INSTR2.DAT INSTR2.ALL --slot 0x35 --lib ff7.akaoi -o ff7-owa.akaoi
  akaopack.py ff8-bank FF8.psflib -o ff8.akaoi
  akaopack.py ff8-bank BANK1 BANK2 -o ff8.akaoi
  akaopack.py from-psf --game ff7 song.minipsf --lib ff7.akaoi -o song.akaom
  akaopack.py from-psf --game ff8 song.psf --lib ff8.akaoi -o song.akaom
  akaopack.py share-bank concert.akaoi concert-*.akaom
  akaopack.py info file.akaom

ff8-bank takes the banks in loading order, or the PSF library of the rips
(banks at 0x800C0000 and 0x800D0000).

from-psf extracts the song from a PSF rip (FF7: the AKAO of the minipsf;
FF8: the music block at 0x80100000) and keeps its tags, except _lib. The
FF8 concert rips get the tag _track_mask (see Akao::set_track_mask).

share-bank moves the bank of FF8 songs that have the same one (the concert
rips) into an .akaoi, that the songs then load through their _lib.
"""
import argparse
import os
import struct
import sys
import zlib

MAGIC = {'.akaom': b'AKM\0', '.akaoi': b'AKI\0'}
DRIVERS = {'ff7': 1, 'ff8': 2}
VERSION = 1
BANK_HEADER = 0x40  # FF8 bank: 0x20 bytes of header, 0x20 reserved, then the table


def chunk(ident, data):
    assert len(ident) == 4
    return ident.encode('ascii') + struct.pack('<I', len(data)) + data


def write(path, driver, chunks, tags):
    ext = os.path.splitext(path)[1].lower()
    if ext not in MAGIC:
        sys.exit('the output must be .akaom or .akaoi')
    raw = b''.join(chunks)
    z = zlib.compress(raw, 9)
    out = MAGIC[ext] + struct.pack('<BBHIII', VERSION, DRIVERS[driver], 0, len(raw), len(z), zlib.crc32(z))
    out += z
    if tags:
        out += b'[TAG]' + ''.join('%s=%s\n' % (k, v) for k, v in tags).encode('utf-8')
    with open(path, 'wb') as f:
        f.write(out)
    print('%s: %d bytes (%d uncompressed), chunks %s' % (
        path, len(out), len(raw), ', '.join(c[:4].decode() for c in chunks)))


def read(path):
    b = open(path, 'rb').read()
    if b[:4] not in MAGIC.values():
        sys.exit('%s: not an AKAO file' % path)
    version, driver, _, usize, zsize, crc = struct.unpack_from('<BBHIII', b, 4)
    z = b[0x14:0x14 + zsize]
    if zlib.crc32(z) != crc:
        sys.exit('%s: CRC error' % path)
    raw = zlib.decompress(z)
    chunks, o = [], 0
    while o + 8 <= len(raw):
        ident, size = raw[o:o + 4].decode('ascii', 'replace'), struct.unpack_from('<I', raw, o + 4)[0]
        chunks.append((ident, raw[o + 8:o + 8 + size]))
        o += 8 + size
    tags = []
    t = b[0x14 + zsize:]
    if t.startswith(b'[TAG]'):
        for line in t[5:].decode('utf-8', 'replace').split('\n'):
            if '=' in line:
                k, v = line.split('=', 1)
                tags.append((k.strip(), v.strip()))
    return b[:4], version, driver, chunks, tags


def lib_tags(libs):
    return [('_lib' if i == 0 else '_lib%d' % (i + 1), l) for i, l in enumerate(libs or [])]


# PSF rips

def psf_exe(path):
    d = open(path, 'rb').read()
    rs, ps = struct.unpack_from('<II', d, 4)
    exe = zlib.decompress(d[16 + rs:16 + rs + ps])
    tags = []
    t = d[16 + rs + ps:]
    if t.startswith(b'[TAG]'):
        text = t[5:].decode('utf-8' if b'utf8=1' in t else 'cp1252', 'replace')
        for line in text.split('\n'):
            if '=' in line:
                k, v = line.split('=', 1)
                k = k.strip()
                if k.lower().startswith('_lib') or k.lower() == 'utf8':
                    continue
                tags.append((k, v.strip()))
    return struct.unpack_from('<I', exe, 0x18)[0], exe[0x800:], tags


def ff7_from_psf(path):
    addr, data, tags = psf_exe(path)
    i = data.find(b'AKAO')
    if i < 0:
        sys.exit('%s: no AKAO in the minipsf' % path)
    size = struct.unpack_from('<H', data, i + 6)[0]
    seq = data[i:i + 0x10 + size]
    owa = addr <= 0x801C0000 < addr + len(data) and data[0x801C0000 - addr] == 1
    return [chunk('SEQ ', seq)], tags, owa


def ff8_track_mask(program):
    # Concert rips: message 0x14 (0x80012EFC) with the mask in a1 (lui/ori)
    words = struct.unpack_from('<%dI' % (len(program) // 4), program)
    for i in range(len(words) - 1):
        if words[i] == 0x3C018001 and words[i + 1] == 0x34212EFC:
            near = words[max(0, i - 8):i + 10]
            high = [w & 0xFFFF for w in near if w >> 16 == 0x3C05]
            low = [w & 0xFFFF for w in near if w >> 16 == 0x34A5]
            if len(high) == 1 and len(low) == 1:
                return (high[0] << 16) | low[0]
            sys.exit('message 0x14 without its track mask')
    return None


def ff8_from_psf(path):
    addr, data, tags = psf_exe(path)
    # Concert rips: their program comes before the music block
    if not addr <= 0x80100000 < addr + len(data) - 16:
        sys.exit('%s: no music block at 0x80100000' % path)
    mask = ff8_track_mask(data[:0x80100000 - addr])
    if mask is not None:
        tags = [('_track_mask', '0x%X' % mask)] + tags
    data = data[0x80100000 - addr:]
    count, o_seq, o_chnl, o_bank = struct.unpack_from('<IIII', data, 0)
    if count != 2:
        sys.exit('%s: unexpected music block (%d entries)' % (path, count))
    bank = data[o_bank:]
    _, size, _, n = struct.unpack_from('<IIII', bank, 0x10)
    bank = bank[:BANK_HEADER + n * 0x10 + size]  # the rip keeps older data after it
    return [chunk('SEQ ', data[o_seq:o_chnl]), chunk('CHNL', data[o_chnl:o_bank]), chunk('BANK', bank)], tags


def ff8_bank(b, path):
    if b[:4] != b'AKAO' or len(b) < BANK_HEADER:
        sys.exit('%s: not an FF8 instrument bank' % path)
    _, size, _, n = struct.unpack_from('<IIII', b, 0x10)
    end = BANK_HEADER + n * 0x10 + size
    # The disc's music bank lacks its last 0x20 bytes (zeros)
    if len(b) < BANK_HEADER + n * 0x10 or len(b) + 0x20 < end:
        sys.exit('%s: not an FF8 instrument bank' % path)
    return b[:end] + bytes(max(0, end - len(b)))


def ff8_psflib_banks(path):
    # Banks loaded by the PSF main of the rips
    addr, data, _ = psf_exe(path)
    banks = []
    for bank in (0x800C0000, 0x800D0000):
        o = bank - addr
        if o < 0 or o + BANK_HEADER > len(data) or data[o:o + 4] != b'AKAO':
            sys.exit('%s: no instrument bank at 0x%08X' % (path, bank))
        banks.append(ff8_bank(data[o:], path))
    return banks


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('ff7-instr')
    p.add_argument('dat')
    p.add_argument('all')
    p.add_argument('--slot', type=lambda s: int(s, 0), required=True)
    p.add_argument('--lib', action='append')
    p.add_argument('-o', required=True)
    p = sub.add_parser('ff8-bank')
    p.add_argument('bank', nargs='+', help='bank files, or the PSF library of the rips')
    p.add_argument('--lib', action='append')
    p.add_argument('-o', required=True)
    p = sub.add_parser('from-psf')
    p.add_argument('psf')
    p.add_argument('--game', choices=DRIVERS, required=True)
    p.add_argument('--lib', action='append', help='for FF7, One-Winged Angel gets --owa-lib instead')
    p.add_argument('--owa-lib', help='FF7: library used when the rip loads INSTR2 (One-Winged Angel)')
    p.add_argument('-o', required=True)
    p = sub.add_parser('share-bank')
    p.add_argument('o', help='the .akaoi to create')
    p.add_argument('song', nargs='+', help='FF8 songs with the same bank and _lib')
    p = sub.add_parser('info')
    p.add_argument('file')
    a = ap.parse_args()

    if a.cmd == 'ff7-instr':
        dat, al = open(a.dat, 'rb').read(), open(a.all, 'rb').read()
        if len(dat) % 64:
            sys.exit('INSTR.DAT: size not a multiple of 64')
        addr, size = struct.unpack_from('<II', al, 0)
        if size + 16 != len(al):
            sys.exit('INSTR.ALL: the header size does not match the file')
        write(a.o, 'ff7', [chunk('IDAT', struct.pack('<I', a.slot) + dat), chunk('IALL', al)], lib_tags(a.lib))
    elif a.cmd == 'ff8-bank':
        chunks = []
        for path in a.bank:
            if open(path, 'rb').read(4) == b'PSF\x01':
                chunks += [chunk('BANK', b) for b in ff8_psflib_banks(path)]
            else:
                chunks.append(chunk('BANK', ff8_bank(open(path, 'rb').read(), path)))
        write(a.o, 'ff8', chunks, lib_tags(a.lib))
    elif a.cmd == 'from-psf':
        if a.game == 'ff7':
            chunks, tags, owa = ff7_from_psf(a.psf)
            libs = [a.owa_lib] if owa and a.owa_lib else a.lib
            if owa and not a.owa_lib:
                print('warning: the rip loads INSTR2 (One-Winged Angel): give --owa-lib')
        else:
            chunks, tags = ff8_from_psf(a.psf)
            libs = a.lib
        write(a.o, a.game, chunks, lib_tags(libs) + tags)
    elif a.cmd == 'share-bank':
        songs = []
        for path in a.song:
            magic, _, driver, chunks, tags = read(path)
            if magic != MAGIC['.akaom'] or driver != DRIVERS['ff8'] or [c[0] for c in chunks] != ['SEQ ', 'CHNL', 'BANK']:
                sys.exit('%s: not an FF8 song with its bank' % path)
            songs.append((path, chunks, tags))
        bank, libs = songs[0][1][2][1], [t for t in songs[0][2] if t[0].startswith('_lib')]
        for path, chunks, tags in songs:
            if chunks[2][1] != bank or [t for t in tags if t[0].startswith('_lib')] != libs:
                sys.exit('%s: another bank or _lib than %s' % (path, songs[0][0]))
        out_dir = os.path.dirname(os.path.abspath(a.o))
        if any(os.path.dirname(os.path.abspath(p)) != out_dir for p, _, _ in songs):
            sys.exit('the songs and the .akaoi must be in the same folder')
        # The .akaoi loads the libraries of the songs, then their bank
        write(a.o, 'ff8', [chunk('BANK', bank)], libs)
        for path, chunks, tags in songs:
            tags = [t for t in tags if not t[0].startswith('_lib')]
            write(path, 'ff8', [chunk(i, d) for i, d in chunks[:2]], [('_lib', os.path.basename(a.o))] + tags)
    else:
        magic, version, driver, chunks, tags = read(a.file)
        print('%s version %d, driver %d' % (magic[:3].decode(), version, driver))
        for ident, data in chunks:
            extra = ''
            if ident == 'IDAT':
                extra = ' first slot 0x%02X, %d entries' % (struct.unpack_from('<I', data)[0], (len(data) - 4) // 64)
            elif ident == 'IALL':
                extra = ' to SPU 0x%05X, %d bytes of samples' % struct.unpack_from('<II', data)
            elif ident == 'BANK':
                extra = ' to SPU 0x%05X, %d bytes of samples, instruments 0x%02X-0x%02X' % (
                    struct.unpack_from('<I', data, 0x10)[0], struct.unpack_from('<I', data, 0x14)[0],
                    struct.unpack_from('<I', data, 0x18)[0],
                    struct.unpack_from('<I', data, 0x18)[0] + struct.unpack_from('<I', data, 0x1C)[0] - 1)
                if len(data) != BANK_HEADER + struct.unpack_from('<I', data, 0x1C)[0] * 0x10 + struct.unpack_from('<I', data, 0x14)[0]:
                    extra += ' (SIZE MISMATCH)'
            print('  %s %7d bytes%s' % (ident, len(data), extra))
        for k, v in tags:
            print('  %s=%s' % (k, v))


if __name__ == '__main__':
    main()
