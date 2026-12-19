#include "ff8_driver.h"
#include "ff8_tables.h"

#include <cstring>

/*
 * Music player of the FF8 sound driver, with the game's arithmetic (addresses: original functions).
 * Not implemented: sound effects, second music player, mono and random tuning options.
 */

namespace ff8 {

using namespace akao;

constexpr size_t BANK_HEADER = 0x40;

// Silent ADPCM blocks at 0x1010 (opcode 0xFE 0x0A)
static const uint8_t DRIVER_BLOCK[64] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x0C, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x07, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77
};
constexpr uint32_t DRIVER_BLOCK_ADDR = 0x1010;

// Bits of Driver::_spu_flags
constexpr uint32_t SPU_FLAG_NOISE_CLOCK = 0x10;
constexpr uint32_t SPU_FLAG_REVERB_DEPTH = 0x80;
constexpr uint32_t SPU_FLAG_VOICE_BITS = 0x100;

// Volume argument of an opcode (signed byte), as the high bits of a volume
static uint32_t volume_arg(uint8_t value) noexcept
{
    return uint32_t(int32_t(int8_t(value))) << 23;
}

// Music volume (0x80073DC0, no fade)
constexpr int32_t MUSIC_VOLUME = 0x7F;

// Reverb of the driver, before the one of the song (Studio Large)
constexpr uint16_t DEFAULT_REVERB_MODE = 4;

bool Driver::load(const AkaoSong &song, SpuBus &spu, std::string &error)
{
    _instruments = {};
    _sequence.clear();
    spu.init_psyq_spu();
    spu.upload(DRIVER_BLOCK_ADDR, DRIVER_BLOCK, sizeof(DRIVER_BLOCK));

    size_t seq_chunk = song.chunks.size(), bank_before = song.chunks.size();
    for (size_t c = 0; c < song.chunks.size(); ++c) {
        const AkaoChunk &chunk = song.chunks[c];
        const std::vector<uint8_t> &d = chunk.data;
        if (chunk.is("BANK")) {
            if (seq_chunk == song.chunks.size()) {
                bank_before = c;
            }
            // 0x80014860: header (0x40 bytes), instruments, samples
            if (d.size() < 0x20 || memcmp(d.data(), "AKAO", 4) != 0) {
                error = "Invalid BANK chunk";
                return false;
            }
            const uint32_t spu_addr = read_u32(&d[0x10]);
            const uint32_t size = read_u32(&d[0x14]);
            const uint32_t first = read_u32(&d[0x18]);
            const uint32_t count = read_u32(&d[0x1C]);
            const size_t samples = BANK_HEADER + size_t(count) * 16;
            if (count > MAX_INSTRUMENTS || first >= MAX_INSTRUMENTS || samples + size > d.size()
                || spu_addr + size > 0x80000) {
                error = "Invalid BANK chunk";
                return false;
            }
            for (uint32_t i = 0; i < count && first + i < MAX_INSTRUMENTS; ++i) {
                InstrumentAttr &instr = _instruments[first + i];
                memcpy(&instr, &d[BANK_HEADER + i * 16], 16);
                instr.addr += spu_addr;
                instr.loop_addr += spu_addr;
            }
            spu.upload(spu_addr, &d[samples], size);
        } else if (chunk.is("SEQ ")) {
            if (d.size() < 0x40 || memcmp(d.data(), "AKAO", 4) != 0) {
                error = "Invalid SEQ chunk";
                return false;
            }
            _sequence = d;
            seq_chunk = c;
        }
    }
    /*
     * CHNL and the song's bank follow the sequence: drum and key split tables can read past its
     * end. A bank shared by songs is in their .akaoi: the last one loaded before the sequence.
     */
    const size_t n = song.chunks.size();
    if (seq_chunk + 1 < n && song.chunks[seq_chunk + 1].is("CHNL")) {
        const std::vector<uint8_t> &chnl = song.chunks[seq_chunk + 1].data;
        _sequence.insert(_sequence.end(), chnl.begin(), chnl.end());
        const size_t bank = seq_chunk + 2 < n && song.chunks[seq_chunk + 2].is("BANK")
                ? seq_chunk + 2
                : bank_before;
        if (bank < n) {
            const std::vector<uint8_t> &d = song.chunks[bank].data;
            _sequence.insert(_sequence.end(), d.begin(), d.end());
        }
    }

    if (_sequence.empty()) {
        error = "No sequence (SEQ chunk)";
        return false;
    }
    // Channels absent from the song read finish opcodes (0x800517F0)
    _finish_addr = uint32_t(_sequence.size());
    _sequence.insert(_sequence.end(), 4, 0xA0);
    return true;
}

uint8_t Driver::byte(uint32_t pos) const noexcept
{
    // Out of the sequence: the channel finishes
    return pos < _sequence.size() ? _sequence[pos] : 0xA0;
}

uint8_t Driver::next_byte(Track &track) noexcept
{
    return byte(track.addr++);
}

int16_t Driver::next_s16(Track &track) noexcept
{
    const uint32_t lo = byte(track.addr), hi = byte(track.addr + 1);
    return int16_t(lo | (hi << 8));
}

// 0x80014E50: volume of a voice, with the volume scale of the instrument
void Driver::write_volume(uint32_t base, const SpuVoiceAttr &attr) noexcept
{
    int32_t left = attr.volume_left, right = attr.volume_right;
    if (attr.volume_scale != 0) {
        left = mul(left, attr.volume_scale) >> 7;
        right = mul(right, attr.volume_scale) >> 7;
    }
    _spu->write(base + 0x0, uint16_t(left & 0x7FFF));
    _spu->write(base + 0x2, uint16_t(right & 0x7FFF));
}

// 0x80014FFC: all the registers of a voice (key on)
void Driver::spu_write_voice(uint32_t voice, SpuVoiceAttr &attr) noexcept
{
    const uint32_t base = voice * 0x10;
    attr.update = 0;
    write_volume(base, attr);
    _spu->write(base + 0x4, attr.pitch);
    _spu->write(base + 0x6, uint16_t(attr.addr >> 3));
    _spu->write(base + 0x8, attr.adsr1);
    _spu->write(base + 0xA, attr.adsr2);
    _spu->write(base + 0xE, uint16_t(attr.loop_addr >> 3));
}

// 0x800150A8: the registers of a voice that changed
void Driver::spu_update_voice(uint32_t voice, SpuVoiceAttr &attr) noexcept
{
    const uint32_t base = voice * 0x10;
    const uint32_t update = attr.update;
    attr.update = 0;
    if (update & UPDATE_PITCH) {
        _spu->write(base + 0x4, attr.pitch);
    }
    if (update & UPDATE_VOLUME) {
        write_volume(base, attr);
    }
    if (update & UPDATE_ADDR) {
        _spu->write(base + 0x6, uint16_t(attr.addr >> 3));
    }
    if (update & UPDATE_LOOP_ADDR) {
        _spu->write(base + 0xE, uint16_t(attr.loop_addr >> 3));
    }
    if (update & UPDATE_ADSR2) {
        _spu->write(base + 0xA, attr.adsr2);
    }
    if (update & UPDATE_ADSR1) {
        _spu->write(base + 0x8, attr.adsr1);
    }
}

// SpuInit, driver init (0x80014C30, 0x80014974), then the song
void Driver::start(SpuBus &spu)
{
    _spu = &spu;
    _player = {};
    _tracks = {};
    _spu_flags = 0;
    _key_off_voices = 0;
    _voice_envelopes = {};
    _pitch_scale = {};
    _tempo_scale = {};
    _interrupt_counter = 0;
    _libspu.init(spu);

    // 0x80014974
    for (Track &t : _tracks) {
        t.spu.voice = VOICE_COUNT;
    }
    spu.write(REG_MAIN_VOLUME_LEFT, 0x3FFF);
    spu.write(REG_MAIN_VOLUME_RIGHT, 0x3FFF);
    spu.write(REG_CD_VOLUME_LEFT, 0x7FFF);
    spu.write(REG_CD_VOLUME_RIGHT, 0x7FFF);
    _libspu.enable_cd_audio();
    _player.reverb_depth = 0x3FFF000;
    _spu_flags |= SPU_FLAG_REVERB_DEPTH;
    _libspu.set_reverb_mode(DEFAULT_REVERB_MODE);

    play();
}

// Messages 0x10 (0x80018158) and 0x14 (0x800181D4: tracks of a mask, plus track 0)
void Driver::play() noexcept
{
    // 0x8001A198: the reverb of the song, if it changes
    const uint16_t type = uint16_t(byte(8) | (byte(9) << 8));
    if (type != _libspu.reverb_mode() && type < 10) {
        _libspu.set_reverb_mode(type);
    }
    load_tracks(_track_mask != 0 ? _track_mask | 1 : 0xFFFFFFFF);
    // 0x80018610: message 0x12 (musicskip), the measure to start at
    _skip_measures = _skip_measure != 0 ? _skip_measure - 1u : 0;
}

// The tracks play at volume 0 (not in the game), at once: the volumes are written again
bool Driver::set_muted_tracks(uint32_t mask)
{
    if (mask != _muted_tracks) {
        _muted_tracks = mask;
        for (Track &t : _tracks) {
            t.spu.update |= UPDATE_VOLUME;
        }
    }
    return true;
}

// 0x8001708C: header and channels of the song, those of the mask
void Driver::load_tracks(uint32_t mask) noexcept
{
    const uint32_t song_tracks = read_u32(&_sequence[0x20]);
    _key_off_voices |= ALL_VOICES;
    _player.key_off_tracks = 0;
    _player.active_tracks |= song_tracks & mask;
    _player.priority_tracks = read_u32(&_sequence[0x24]);
    _player.fixed_voice_tracks = read_u32(&_sequence[0x28]);
    _player.flags = read_u32(&_sequence[0x14]) == 0 ? 0x400 : 0;
    const uint32_t key_split = read_u32(&_sequence[0x30]), drums = read_u32(&_sequence[0x34]);
    _player.key_split_table = key_split != 0 ? 0x30 + key_split : 0;
    _player.drum_table = drums != 0 ? 0x34 + drums : 0;

    uint32_t pos = 0x40;
    for (uint32_t i = 0; i < TRACK_COUNT; ++i) {
        Track &t = _tracks[i];
        const uint32_t bit = 1u << i;
        if (song_tracks & mask & bit) {
            t.addr = pos + uint32_t(byte(pos) | (byte(pos + 1) << 8));
            pos += 2;
            t.delta_time_counter = 4;
            t.gate_time_counter = 2;
            t.channel_volume = 0x7F00;
            t.volume = 0x3FFF0000;
            t.tuning = 0;
            t.transpose = 0;
            t.auto_portamento_length = 0;
            t.pitch_slide = 0;
            t.portamento_semitones = 0;
            t.pitch_slide_length = 0;
            t.forced_length = 0;
            t.previous_delta_time = 0;
            t.pan = 0x8000;
            t.pan_slide_length = 0;
            t.volume_slide_length = 0;
            t.tuning_delta = 0;
            t.note_volume_slide_length = 0;
            t.legato = 0;
            t.pan_lfo_value = 0;
            t.loop_layer = 0;
            t.pan_lfo_depth = 0;
            t.tremolo_depth = 0;
            t.vibrato_depth = 0;
            t.pan_lfo_depth_slide_length = 0;
            t.tremolo_depth_slide_length = 0;
            t.flags = (_player.fixed_voice_tracks & bit) ? 0u : uint32_t(FLAG_FULL_LENGTH);
            t.vibrato_depth_slide_length = 0;
            t.pitch_lfo_toggle_counter = 0;
            t.noise_toggle_counter = 0;
            // 0x8001C1DC: instrument 0
            t.instrument = 0;
            set_instrument(t, 0, _instruments[0].addr);
        } else {
            if (song_tracks & bit) {
                pos += 2;
            }
            t.delta_time_counter = 3;
            t.gate_time_counter = 1;
            t.addr = _finish_addr;
            t.spu.update |= 0x4400;
            t.spu.adsr2 = uint16_t((t.spu.adsr2 & 0xFFE0) | 5);
        }
        t.spu.voice = VOICE_COUNT;
    }
    _player.tempo = 0xFFFF0000;
    _player.time_counter = 1;
    _player.tempo_slide_length = 0;
    _player.tick = 0;
    _player.ticks_per_beat = 0;
    _player.beat = 0;
    _player.measure = 0;
    _player.noise_tracks = 0;
    _player.reverb_tracks = 0;
    _player.pitch_lfo_tracks = 0;
    _player.condition = 0;
    _player.keyed_tracks = 0;
    _player.key_on_tracks = 0;
    _spu_flags = SPU_FLAG_VOICE_BITS;
}

// 0x8001C1A8: the sample and the envelope of an instrument
void Driver::set_instrument(Track &track, uint8_t instrument, uint32_t addr) noexcept
{
    const InstrumentAttr &instr = _instruments[instrument];
    track.spu.addr = addr;
    track.spu.loop_addr = instr.loop_addr;
    track.spu.adsr1 = instr.adsr1;
    track.spu.update |= 0x1FF80;
    track.spu.adsr2 = instr.adsr2;
}

// 0x8001B400: instruments 0x40-0x7F at 0x60-0x9F, without bank index (header + 0x14)
uint8_t Driver::instrument_index(uint8_t instrument) const noexcept
{
    if ((_player.flags & 0x400) && instrument >= 0x40 && instrument < 0x80) {
        return uint8_t(instrument + 0x20);
    }
    return instrument;
}

// 0x8001B690: pitch of a key, and tuning delta (only shifted without tuning)
uint32_t Driver::instrument_pitch(uint8_t instrument, int32_t key, int16_t tuning,
                                  int32_t &tuning_delta) const noexcept
{
    const InstrumentAttr &instr = _instruments[instrument];
    const int32_t root = instr.root_key;
    int32_t index = (key - root) % 12;
    if (index < 0) {
        index += 12;
    }
    const uint32_t semitone = SEMITONE_PITCHES[index];
    int32_t pitch;
    if (instr.fine_tune == 0) {
        pitch = int32_t(semitone << 8);
    } else if (instr.fine_tune < 0) {
        pitch = int32_t((semitone * uint16_t(instr.fine_tune)) >> 8);
    } else {
        pitch = int32_t((uint32_t(mul(int32_t(semitone), instr.fine_tune)) >> 7) + (semitone << 8));
    }
    const uint32_t t = uint8_t(tuning);
    if (t != 0) {
        const uint32_t product = uint32_t(mul(pitch, int32_t(t)));
        tuning_delta = t < 128 ? int32_t(product >> 7) : int32_t((product >> 8) - uint32_t(pitch));
    }
    if (key < root) {
        do {
            tuning_delta >>= 1;
            key += 12;
            pitch >>= 1;
        } while (key < root);
    } else {
        const int32_t octaves = (key - root) / 12;
        if (octaves != 0) {
            pitch = int32_t(uint32_t(pitch) << (octaves & 31));
            tuning_delta = int32_t(uint32_t(tuning_delta) << (octaves & 31));
        }
    }
    tuning_delta >>= 8;
    return uint32_t(pitch >> 8) & 0xFFFF;
}

void Driver::timer_interrupt()
{
    // 0x8001AD60, without catching up on missed interrupts
    ++_interrupt_counter;
    if (_player.key_off_tracks != 0 || _key_off_voices != 0) {
        key_off();
    }
    if (_spu_flags != 0 || _player.keyed_tracks != 0) {
        dsp_main();
    }
    if (_player.active_tracks != 0) {
        sequence();
    }
    if ((_interrupt_counter & 3) == 0) {
        transitions();
    }
}

// 0x80016A1C: the voices of channels
uint32_t Driver::tracks_voices(uint32_t tracks) const noexcept
{
    uint32_t voices = 0;
    for (uint32_t i = 0; tracks != 0 && i < TRACK_COUNT; ++i) {
        const uint32_t bit = 1u << i;
        if (tracks & bit) {
            if (_tracks[i].spu.voice < VOICE_COUNT) {
                voices |= 1u << _tracks[i].spu.voice;
            }
            tracks &= ~bit;
        }
    }
    return voices;
}

// 0x80016A7C
void Driver::key_off() noexcept
{
    uint32_t voices = 0;
    uint32_t tracks = _player.key_off_tracks;
    if (tracks & _player.priority_tracks) {
        voices |= tracks_voices(tracks & _player.priority_tracks);
        tracks &= ~_player.priority_tracks;
        _player.key_off_tracks &= ~_player.priority_tracks;
    }
    if (tracks != 0) {
        voices |= tracks_voices(tracks);
        _player.key_off_tracks = 0;
    }
    voices |= _key_off_voices;
    _key_off_voices = 0;
    if (voices != 0) {
        _libspu.write_mask(REG_KEY_OFF, voices);
    }
}

// 0x80016280: the channels on a voice lose it
void Driver::release_voice(uint32_t voice) noexcept
{
    for (Track &t : _tracks) {
        if (t.spu.voice == voice) {
            t.spu.voice = VOICE_COUNT;
        }
    }
}

// 0x80016344: the voices still sounding (SpuGetVoiceEnvelope)
void Driver::refresh_voice_envelopes() noexcept
{
    const uint32_t busy = _player.active_tracks & _player.fixed_voice_tracks;
    for (uint32_t v = 0; v < VOICE_COUNT; ++v) {
        if (busy & (1u << v)) {
            _voice_envelopes[v] = 0x7FFF;
            continue;
        }
        _voice_envelopes[v] = int16_t(_spu->read(v * 0x10 + 0xC));
        if (_voice_envelopes[v] == 0) {
            release_voice(v);
        } else if (_player.priority_tracks != 0) {
            // 0x80016300: the voices of the priority channels are kept
            for (uint32_t i = 0; i < TRACK_COUNT; ++i) {
                if (_tracks[i].spu.voice == v && (_player.priority_tracks & (1u << i))) {
                    _voice_envelopes[v] = 0x7FFF;
                    break;
                }
            }
        }
    }
}

// 0x80015F4C: the quietest voice, 24 when all are in use
uint32_t Driver::steal_voice() noexcept
{
    int16_t min = 0x7FFF;
    uint32_t voice = VOICE_COUNT;
    for (uint32_t v = 0; v < VOICE_COUNT; ++v) {
        if (_voice_envelopes[v] < min) {
            min = _voice_envelopes[v];
            voice = v;
        }
    }
    if (min == 0x7FFF) {
        return VOICE_COUNT;
    }
    release_voice(voice);
    return voice;
}

// 0x800164D8
void Driver::dsp_main() noexcept
{
    uint32_t key_on_voices = 0;
    if (_player.active_tracks & _player.key_on_tracks) {
        refresh_voice_envelopes();
    }
    uint32_t tracks = _player.active_tracks & _player.keyed_tracks;
    const uint32_t fixed = tracks & _player.fixed_voice_tracks;
    if (tracks & _player.priority_tracks) {
        dsp_voices(tracks & _player.priority_tracks, fixed, key_on_voices);
        tracks &= ~_player.priority_tracks;
        _player.key_on_tracks &= ~_player.priority_tracks;
    }
    if (tracks != 0) {
        dsp_voices(tracks, fixed, key_on_voices);
        _player.key_on_tracks = 0;
    }

    const uint32_t flags = _spu_flags;
    if (flags & SPU_FLAG_REVERB_DEPTH) {
        _libspu.set_reverb_depth(uint16_t(uint32_t(_player.reverb_depth) << 4 >> 16));
        _spu_flags &= ~SPU_FLAG_REVERB_DEPTH;
    }
    if (flags & SPU_FLAG_NOISE_CLOCK) {
        _libspu.set_noise_clock(_player.noise_clock);
        _spu_flags &= ~SPU_FLAG_NOISE_CLOCK;
    }
    if (flags & SPU_FLAG_VOICE_BITS) {
        // 0x80016C28
        const uint32_t active = _player.active_tracks;
        _libspu.write_mask(REG_REVERB, tracks_voices(active & _player.reverb_tracks));
        _libspu.write_mask(REG_NOISE, tracks_voices(active & _player.noise_tracks));
        _libspu.write_mask(REG_PITCH_LFO, tracks_voices(active & _player.pitch_lfo_tracks));
        _spu_flags &= ~SPU_FLAG_VOICE_BITS;
    }
    if (key_on_voices != 0) {
        _libspu.write_mask(REG_KEY_ON, key_on_voices);
    }
}

// 0x80015FE0: the registers of the voices, a voice for each note
void Driver::dsp_voices(uint32_t tracks, uint32_t fixed_tracks, uint32_t &key_on_voices) noexcept
{
    const uint32_t key_on = _player.key_on_tracks & tracks;
    for (uint32_t i = 0; tracks != 0 && i < TRACK_COUNT; ++i) {
        const uint32_t bit = 1u << i;
        if (!(tracks & bit)) {
            continue;
        }
        tracks &= ~bit;
        calculate_volume_and_pitch(i);
        Track &t = _tracks[i];
        if (t.spu.update == 0) {
            continue;
        }
        if (key_on & bit) {
            uint32_t voice = VOICE_COUNT;
            if (fixed_tracks & bit) {
                voice = i;
            } else {
                for (uint32_t v = 0; v < VOICE_COUNT; ++v) {
                    if (_voice_envelopes[v] == 0) {
                        voice = v;
                        break;
                    }
                }
                if (voice == VOICE_COUNT) {
                    voice = steal_voice();
                }
                if (voice < VOICE_COUNT) {
                    _voice_envelopes[voice] = 0x7FFF;
                }
            }
            t.spu.voice = voice;
            if (voice < VOICE_COUNT) {
                key_on_voices |= 1u << voice;
                spu_write_voice(voice, t.spu);
                _spu_flags |= SPU_FLAG_VOICE_BITS;
            }
        } else if (t.spu.voice < VOICE_COUNT) {
            spu_update_voice(t.spu.voice, t.spu);
        }
    }
}

// 0x80015668: LFOs, volume and pitch of a channel
void Driver::calculate_volume_and_pitch(uint32_t index) noexcept
{
    Track &t = _tracks[index];
    const uint32_t flags = t.flags;
    int32_t volume = mul(int16_t(t.volume >> 16), t.channel_volume >> 8) >> 7;

    if ((flags & FLAG_VIBRATO) && t.vibrato_delay_counter == 0) {
        if (--t.vibrato_rate_counter == 0) {
            t.vibrato_rate_counter = t.vibrato_rate;
            const int16_t value = int16_t(
                    mul(t.vibrato_amplitude, lfo_value(LFO_WAVEFORMS, t.vibrato_pos, true)) >> 16);
            if (value != t.vibrato_value) {
                t.vibrato_value = value;
                t.spu.update |= UPDATE_PITCH;
                if (value >= 0) {
                    t.vibrato_value = int16_t(value * 2);
                }
            }
        }
    }
    if ((flags & FLAG_TREMOLO) && t.tremolo_delay_counter == 0) {
        if (--t.tremolo_rate_counter == 0) {
            t.tremolo_rate_counter = t.tremolo_rate;
            const int32_t depth = int32_t(uint32_t(mul(volume, t.tremolo_depth >> 8)) << 9) >> 16;
            const int16_t value =
                    int16_t(mul(depth, lfo_value(LFO_WAVEFORMS, t.tremolo_pos, true)) >> 15);
            if (value != t.tremolo_value) {
                t.tremolo_value = value;
                t.spu.update |= UPDATE_VOLUME;
            }
        }
    }
    if (flags & FLAG_PAN_LFO) {
        if (--t.pan_lfo_rate_counter == 0) {
            t.pan_lfo_rate_counter = t.pan_lfo_rate;
            const int16_t value = int16_t(
                    mul(t.pan_lfo_depth >> 8, lfo_value(LFO_WAVEFORMS, t.pan_lfo_pos, true)) >> 15);
            if (value != t.pan_lfo_value) {
                t.pan_lfo_value = value;
                t.spu.update |= UPDATE_VOLUME;
            }
        }
    }
    // The first channel has no previous one
    const uint16_t previous_pitch = index > 0 ? _tracks[index - 1].spu.pitch : 0;
    if (flags & FLAG_VOLUME_SIDE_CHAIN) {
        volume = mul(int16_t(previous_pitch << 1), t.channel_volume >> 8) >> 7;
        t.spu.update |= UPDATE_VOLUME;
    }
    if (t.spu.update & UPDATE_VOLUME) {
        volume = mul(volume + t.tremolo_value, MUSIC_VOLUME) >> 7;
        const uint32_t pan = ((t.pan >> 8) + uint32_t(int32_t(t.pan_lfo_value))) & 0xFF;
        t.spu.volume_left = int16_t(mul(volume, PAN_VOLUMES[pan]) >> 15);
        t.spu.volume_right = int16_t(mul(volume, PAN_VOLUMES[pan ^ 0xFF]) >> 15);
        if (_muted_tracks & (1u << index)) {
            t.spu.volume_left = 0;
            t.spu.volume_right = 0;
        }
    }
    const uint32_t pitch_scale = _pitch_scale.scale();
    if (flags & FLAG_PITCH_SIDE_CHAIN) {
        const int32_t pitch =
                int32_t(previous_pitch) + t.vibrato_value + int16_t(uint32_t(t.pitch_slide) >> 16);
        t.spu.pitch =
                uint16_t((uint16_t(t.tuning_delta) + apply_scale(pitch, pitch_scale)) & 0x3FFF);
        t.spu.update |= UPDATE_PITCH;
    } else if (t.spu.update & UPDATE_PITCH) {
        const int32_t pitch =
                int32_t(t.pitch) + t.vibrato_value + int16_t(uint32_t(t.pitch_slide) >> 16);
        t.spu.pitch =
                uint16_t((uint16_t(t.tuning_delta) + apply_scale(pitch, pitch_scale)) & 0x3FFF);
    }
}

// 0x800151C4: slides and counters of a channel, at each tick
void Driver::dsp_on_tick(Track &t, uint32_t bit) noexcept
{
    if (t.volume_slide_length != 0) {
        --t.volume_slide_length;
        const uint32_t volume = t.volume + uint32_t(t.volume_slope);
        if ((volume & 0xFFE00000) != (t.volume & 0xFFE00000)) {
            t.spu.update |= UPDATE_VOLUME;
        }
        t.volume = volume;
    }
    if (t.pan_slide_length != 0) {
        --t.pan_slide_length;
        const uint32_t pan = t.pan + uint32_t(int32_t(int16_t(t.pan_slope)));
        if ((pan & 0xFF00) != (t.pan & 0xFF00u)) {
            t.spu.update |= UPDATE_VOLUME;
        }
        t.pan = uint16_t(pan);
    }
    if (t.channel_volume_slide_length != 0) {
        --t.channel_volume_slide_length;
        const uint32_t volume =
                t.channel_volume + uint32_t(int32_t(int16_t(t.channel_volume_slope)));
        if ((volume & 0x7F00) != (t.channel_volume & 0x7F00u)) {
            t.spu.update |= UPDATE_VOLUME;
        }
        t.channel_volume = uint16_t(volume);
    }
    if (t.vibrato_delay_counter != 0) {
        --t.vibrato_delay_counter;
    }
    if (t.tremolo_delay_counter != 0) {
        --t.tremolo_delay_counter;
    }
    if (t.noise_toggle_counter != 0 && --t.noise_toggle_counter == 0) {
        _player.noise_tracks ^= bit;
        _spu_flags |= SPU_FLAG_VOICE_BITS | SPU_FLAG_NOISE_CLOCK;
    }
    if (t.pitch_lfo_toggle_counter != 0 && --t.pitch_lfo_toggle_counter == 0) {
        _player.pitch_lfo_tracks ^= bit;
        _spu_flags |= SPU_FLAG_VOICE_BITS;
    }
    if (t.vibrato_depth_slide_length != 0) {
        --t.vibrato_depth_slide_length;
        t.vibrato_depth = uint16_t(t.vibrato_depth + t.vibrato_depth_slope);
        const uint32_t depth = (t.vibrato_depth & 0x7F00) >> 8;
        const uint32_t base = (t.vibrato_depth & 0x8000) ? t.pitch : (t.pitch * 15) >> 8;
        t.vibrato_amplitude = uint16_t(uint32_t(mul(int32_t(depth), int32_t(base))) >> 7);
        if (t.vibrato_delay_counter == 0 && t.vibrato_rate_counter != 1) {
            uint32_t pos = t.vibrato_pos;
            const int16_t value =
                    int16_t(mul(t.vibrato_amplitude, lfo_value(LFO_WAVEFORMS, pos, false)) >> 16);
            if (value != t.vibrato_value) {
                t.vibrato_value = value;
                t.spu.update |= UPDATE_PITCH;
                if (value >= 0) {
                    t.vibrato_value = int16_t(value * 2);
                }
            }
        }
    }
    if (t.tremolo_depth_slide_length != 0) {
        --t.tremolo_depth_slide_length;
        t.tremolo_depth = uint16_t(t.tremolo_depth + t.tremolo_depth_slope);
        if (t.tremolo_delay_counter == 0 && t.tremolo_rate_counter != 1) {
            uint32_t pos = t.tremolo_pos;
            const int32_t volume = mul(int16_t(t.volume >> 16), t.channel_volume >> 8) >> 7;
            const int32_t depth = int32_t(uint32_t(mul(volume, t.tremolo_depth >> 8)) << 9) >> 16;
            const int16_t value = int16_t(mul(depth, lfo_value(LFO_WAVEFORMS, pos, false)) >> 15);
            if (value != t.tremolo_value) {
                t.tremolo_value = value;
                t.spu.update |= UPDATE_VOLUME;
            }
        }
    }
    if (t.pan_lfo_depth_slide_length != 0) {
        --t.pan_lfo_depth_slide_length;
        t.pan_lfo_depth = uint16_t(t.pan_lfo_depth + t.pan_lfo_depth_slope);
        if (t.pan_lfo_rate_counter != 1) {
            uint32_t pos = t.pan_lfo_pos;
            const int16_t value =
                    int16_t(mul(t.pan_lfo_depth >> 8, lfo_value(LFO_WAVEFORMS, pos, false)) >> 15);
            if (value != t.pan_lfo_value) {
                t.pan_lfo_value = value;
                t.spu.update |= UPDATE_VOLUME;
            }
        }
    }
    if (t.pitch_slide_length != 0) {
        --t.pitch_slide_length;
        const uint32_t slide = uint32_t(t.pitch_slide) + uint32_t(t.pitch_slide_slope);
        if ((slide & 0xFFFF0000) != (uint32_t(t.pitch_slide) & 0xFFFF0000)) {
            t.spu.update |= UPDATE_PITCH;
        }
        t.pitch_slide = int32_t(slide);
    }
}

// 0x8001AA28: a tick of the song, when the time counter overflows
void Driver::sequence() noexcept
{
    _player.time_counter +=
            uint32_t(apply_scale(int32_t(_player.tempo >> 16), _tempo_scale.scale()));
    if (!(_player.time_counter & 0xFFFF0000)) {
        return;
    }
    _player.time_counter &= 0xFFFF;
    /*
     * The ticks run at once while measures are skipped (musicskip): no voices meanwhile, the
     * notes keyed at the end play. Without measures, the game would hang: stops skipping.
     */
    uint32_t ticks = 0;
    for (;;) {
        const uint32_t skipped = _skip_measures;
        sequence_tick();
        if (_skip_measures == 0) {
            break;
        }
        ticks = _skip_measures != skipped ? 0 : ticks + 1;
        if (ticks == 0x10000) {
            _skip_measures = 0;
            break;
        }
    }
}

void Driver::sequence_tick() noexcept
{
    uint32_t tracks = _player.active_tracks;
    for (uint32_t i = 0; tracks != 0 && i < TRACK_COUNT; ++i) {
        const uint32_t bit = 1u << i;
        if (!(tracks & bit)) {
            continue;
        }
        Track &t = _tracks[i];
        --t.delta_time_counter;
        --t.gate_time_counter;
        if (t.delta_time_counter == 0) {
            dispatch(t, bit);
        } else if (t.gate_time_counter == 0) {
            _player.key_off_tracks |= bit;
        }
        dsp_on_tick(t, bit);
        tracks &= ~bit;
    }

    if (_player.tempo_slide_length != 0) {
        --_player.tempo_slide_length;
        _player.tempo += uint32_t(_player.tempo_slope);
    }
    if (_player.reverb_depth_slide_length != 0) {
        --_player.reverb_depth_slide_length;
        _player.reverb_depth += _player.reverb_depth_slope;
        _spu_flags |= SPU_FLAG_REVERB_DEPTH;
    }
    if (_player.ticks_per_beat != 0 && ++_player.tick == _player.ticks_per_beat) {
        _player.tick = 0;
        if (++_player.beat == _player.beats_per_measure) {
            _player.beat = 0;
            ++_player.measure;
            if (_skip_measures != 0) {
                --_skip_measures;
            }
        }
    }
}

// 0x8001A674: every 4 interrupts
void Driver::transitions() noexcept
{
    if (step_scales(_tempo_scale, _pitch_scale)) {
        for (Track &t : _tracks) {
            t.spu.update |= UPDATE_PITCH;
        }
    }
}

// Messages 0xD0 and 0xD1 (0x80019918, 0x80019934)
bool Driver::set_tempo(int8_t value, uint32_t transition_steps)
{
    _tempo_scale.start(value, uint16_t(transition_steps > 0xFFFF ? 0xFFFF : transition_steps));
    return true;
}

// Messages 0xD4 and 0xD5 (0x80019A10, 0x80019A2C)
bool Driver::set_pitch(int8_t value, uint32_t transition_steps)
{
    _pitch_scale.start(value, uint16_t(transition_steps > 0xFFFF ? 0xFFFF : transition_steps));
    return true;
}

/*
 * 0x8001B1F4: next event, without reading it: note (< 132), tie (< 143), rest (< 154), else 160.
 * Clears the legato when no note follows.
 */
uint32_t Driver::next_note_kind(Track &t) noexcept
{
    uint32_t pos = t.addr;
    uint32_t layer = t.loop_layer;
    for (int guard = 0; guard < 0x10000; ++guard) {
        uint32_t op = byte(pos);
        if (op < 0x9A) {
            if (op >= 0x8F) {
                t.legato &= 0xFFFA;
            }
            return op;
        }
        if (op < 0xA0) {
            return 160;
        }
        const uint32_t length = OPCODE_LENGTHS[op - 0xA0];
        if (length != 0) {
            pos += length;
            continue;
        }
        switch (op) {
        case 0xC9: // Loop
            if (byte(pos + 1) == uint32_t(t.loop_counter[layer] + 1)) {
                pos += 2;
                layer = (layer - 1) & 3;
                continue;
            }
            pos = t.loop_addr[layer];
            continue;
        case 0xCA: // Loop forever
            if (!(t.flags & FLAG_LOOP_ENDS_CHANNEL)) {
                pos = t.loop_addr[layer];
                continue;
            }
            break;
        case 0xCB:
        case 0xCD:
        case 0xD1:
        case 0xDB:
            pos += 1;
            t.legato &= 0xFFFA;
            continue;
        case 0xFC: // Tie
            return 132;
        case 0xFD: // Rest
            return 143;
        case 0xFE: {
            pos += 1;
            const uint32_t op2 = byte(pos);
            const uint32_t length2 = op2 < 0x20 ? FE_OPCODE_LENGTHS[op2] : 0;
            if (length2 != 0) {
                pos += length2;
                continue;
            }
            if (op2 == 6) { // Jump
                pos += 1;
            } else if (op2 == 7) { // Conditional jump
                pos += 1;
                const uint32_t condition = byte(pos);
                pos += 1;
                if (_player.condition < condition) {
                    pos += 2;
                    continue;
                }
            } else if (op2 == 8 || op2 == 9) { // Jump at the last loop
                pos += 1;
                if (byte(pos) != uint32_t(t.loop_counter[layer] + 1)) {
                    pos += 3;
                    continue;
                }
                pos += 1;
                layer = (layer - 1) & 3;
            } else {
                // Read as an opcode, from its second byte
                continue;
            }
            pos += uint32_t(int32_t(int16_t(byte(pos) | (byte(pos + 1) << 8))));
            continue;
        }
        default:
            if (op >= 0xF0 && op <= 0xFB) { // Note with its length
                return 131;
            }
            break;
        }
        t.legato &= 0xFFFA;
        return 160;
    }
    return 160;
}

// 0x8001B42C: the instrument of the key, with a key split (opcode 0xFE 0x14)
void Driver::key_split(Track &t, uint32_t key) noexcept
{
    /*
     * Regions of 8 bytes: instrument, lowest key, highest key, attack rate, sustain rate,
     * sustain mode (0: end of the list), release rate, volume
     */
    uint32_t region;
    if (uint32_t(int32_t(t.key)) < key || t.key == 0xFF) {
        region = t.key_split_addr;
        if (byte(region + 13) != 0) {
            for (int guard = 0; guard < 0x10000; ++guard) {
                if (byte(region + 2) >= key) {
                    break;
                }
                const bool last = byte(region + 21) == 0;
                region += 8;
                if (last) {
                    break;
                }
            }
        }
    } else if (key < uint32_t(int32_t(t.key))) {
        region = t.key_split_addr;
        if (byte(region + 13) != 0) {
            for (int guard = 0; guard < 0x10000; ++guard) {
                if (key < byte(region + 9)) {
                    break;
                }
                const bool last = byte(region + 21) == 0;
                region += 8;
                if (last) {
                    break;
                }
            }
        }
    } else {
        return;
    }
    set_region(t, byte(region), region + 3);
}

// Instrument and envelope of a key split region or a drum key (5 bytes at adsr, from the attack
// rate)
void Driver::set_region(Track &t, uint8_t instrument, uint32_t adsr) noexcept
{
    const uint32_t flags = t.flags;
    t.instrument = instrument_index(instrument);
    const InstrumentAttr &instr = _instruments[t.instrument];
    t.spu.addr = instr.addr;
    t.spu.loop_addr = instr.loop_addr;
    const uint16_t adsr1 =
            (flags & FLAG_ATTACK_RATE) ? (t.spu.adsr1 & 0x7F00) : uint16_t(byte(adsr) << 8);
    t.spu.adsr1 = uint16_t(adsr1 | (instr.adsr1 & 0x80FF));
    uint16_t adsr2 = t.spu.adsr2;
    if (flags & FLAG_SUSTAIN_RATE) {
        adsr2 &= 0x3FDF;
    } else {
        adsr2 = uint16_t((adsr2 & 0x201F) | (byte(adsr + 1) << 6));
    }
    switch (byte(adsr + 2)) {
    case 5:
        adsr2 |= 0x8000;
        break;
    case 3:
        adsr2 |= 0x4000;
        break;
    case 7:
        adsr2 |= 0xC000;
        break;
    default:
        break;
    }
    if (!(flags & FLAG_RELEASE_RATE)) {
        adsr2 = uint16_t((adsr2 & 0xFFE0) | byte(adsr + 3));
    }
    t.spu.adsr2 = uint16_t(adsr2 | (instr.adsr2 & 0x20));
    t.spu.volume_scale = byte(adsr + 4);
}

// 0x8001B820: a note of the drum kit (opcode 0xFE 0x04), its pitch
uint32_t Driver::drum_note(Track &t, uint32_t bit, uint32_t key) noexcept
{
    // Keys of 8 bytes: instrument, key, attack, sustain, mode, release, volume, pan (bit 7: reverb)
    const uint32_t drum = _player.drum_table + key * 8;
    _player.key_on_tracks |= bit;
    if (_player.keyed_tracks & bit) {
        _player.key_off_tracks |= bit;
    }
    set_region(t, byte(drum), drum + 2);
    const uint32_t pitch = instrument_pitch(t.instrument, byte(drum + 1), t.tuning, t.tuning_delta);
    const uint8_t pan = byte(drum + 7);
    t.pan = uint16_t(((pan & 0x7F) + 64) << 8);
    if (pan & 0x80) {
        _player.reverb_tracks |= bit;
    } else {
        _player.reverb_tracks &= ~bit;
    }
    _spu_flags |= SPU_FLAG_VOICE_BITS;
    return pitch;
}

// 0x8001BAA8: reads the opcodes until a note
void Driver::dispatch(Track &t, uint32_t bit) noexcept
{
    uint32_t op = 0;
    for (int guard = 0; guard < 0x10000; ++guard) {
        op = next_byte(t);
        if (op >= 0xA0) {
            if (op == 0xFE) {
                execute_fe_opcode(next_byte(t), t, bit);
            } else if (op >= 0xF0 && op <= 0xFD) {
                // Note with its length
                op = 11 * (op - 0xF0);
                t.delta_time_counter = next_byte(t);
            } else {
                if (op == 0xFF) {
                    op = 0xA0;
                } else if (op == 0xCA && (t.flags & FLAG_LOOP_ENDS_CHANNEL)) {
                    _key_off_voices |= bit;
                    op = 0xA0;
                }
                execute_opcode(op, t, bit);
            }
        }
        if (op < 161) {
            break;
        }
    }
    if (op >= 161) {
        finish_channel(t, bit);
        op = 160;
    }
    if (op == 160) {
        _player.key_off_tracks |= bit;
        return;
    }

    // Note, tie or rest (11 lengths each)
    const uint32_t next = next_note_kind(t);
    if (t.forced_length != 0) {
        t.gate_time_counter = uint16_t(t.forced_length);
        t.delta_time_counter = uint16_t(t.forced_length);
    }
    if (t.delta_time_counter != 0) {
        if (next >= 143 || (next < 132 && (t.legato & 5) == 0)) {
            t.gate_time_counter -= 2;
        }
    } else {
        const uint16_t length = DELTA_TIME_TABLE[op % 11];
        t.delta_time_counter = length;
        t.gate_time_counter =
                (next - 132 < 11 || (t.legato & 5) != 0) ? length : uint16_t(length - 2);
    }
    if (t.flags & FLAG_FULL_LENGTH) {
        t.gate_time_counter = t.delta_time_counter;
    }
    t.spu.update |= 0x4000;
    t.previous_delta_time = t.delta_time_counter;

    if (op >= 143) {
        // Rest
        _player.keyed_tracks &= ~bit;
        if (t.spu.voice < VOICE_COUNT) {
            _player.key_off_tracks |= bit;
        }
        t.auto_portamento_length = 0;
        t.vibrato_value = 0;
        t.tremolo_value = 0;
        t.legato &= 0xFFFD;
        return;
    }

    if (op < 132) {
        // Note
        uint32_t key = op / 11 + t.octave * 12u;
        uint32_t pitch;
        if (t.flags & FLAG_DRUM_MODE) {
            pitch = drum_note(t, bit, key);
        } else {
            if (!(t.legato & 2)) {
                if (t.flags & FLAG_KEY_SPLIT) {
                    key_split(t, key);
                }
                _player.key_on_tracks |= bit;
                if (_player.keyed_tracks & bit) {
                    _player.key_off_tracks |= bit;
                }
                if (t.note_volume_slide_length != 0) {
                    t.volume_slide_length = t.note_volume_slide_length;
                    t.volume = t.note_volume;
                    t.volume_slope = t.note_volume_slope;
                }
                t.pitch_slide_length = 0;
            }
            if (t.auto_portamento_length != 0 && t.previous_key != 0) {
                // From the previous note
                t.portamento_length = t.auto_portamento_length;
                const int32_t from = int32_t(t.previous_key) + t.previous_transpose;
                t.portamento_semitones = int16_t(t.transpose + int32_t(key) - t.previous_key
                                                 - uint16_t(t.previous_transpose));
                t.key = int16_t(t.previous_key
                                - (uint16_t(t.transpose) - uint16_t(t.previous_transpose)));
                key = uint32_t(from);
            } else {
                t.key = int16_t(key);
                key += uint32_t(int32_t(t.transpose));
            }
            pitch = instrument_pitch(t.instrument, int32_t(key), t.tuning, t.tuning_delta);
        }
        t.pitch = pitch;
        _player.keyed_tracks |= bit;
        t.spu.update |= 0x13;
        const uint32_t flags = t.flags;
        if (flags & FLAG_VIBRATO) {
            const uint32_t depth = (t.vibrato_depth & 0x7F00) >> 8;
            const uint32_t base = (t.vibrato_depth & 0x8000) ? pitch : (pitch * 15) >> 8;
            t.vibrato_amplitude = uint16_t(uint32_t(mul(int32_t(depth), int32_t(base))) >> 7);
            if (!(t.legato & 2)) {
                t.vibrato_rate_counter = 1;
                t.vibrato_delay_counter = t.vibrato_delay;
                t.vibrato_pos = LFO_WAVEFORM_STARTS[t.vibrato_form & 0xF];
            }
        }
        if ((flags & FLAG_TREMOLO) && !(t.legato & 2)) {
            t.tremolo_rate_counter = 1;
            t.tremolo_delay_counter = t.tremolo_delay;
            t.tremolo_pos = LFO_WAVEFORM_STARTS[t.tremolo_form & 0xF];
        }
        t.vibrato_value = 0;
        t.tremolo_value = 0;
        t.pitch_slide = 0;
    }

    // Note or tie
    t.legato = uint16_t((t.legato & 0xFFFD) | ((t.legato & 1) << 1));
    if (t.portamento_semitones != 0) {
        t.key = int16_t(t.key + t.portamento_semitones);
        int32_t unused = 0;
        const uint32_t target =
                instrument_pitch(t.instrument, int32_t(t.key) + t.transpose, t.tuning, unused)
                << 16;
        t.pitch_slide_length = t.portamento_length;
        const uint32_t current = (t.pitch << 16) + uint32_t(t.pitch_slide);
        t.pitch_slide_slope = int32_t(target - current) / t.pitch_slide_length;
        t.portamento_semitones = 0;
    }
    t.previous_key = uint16_t(t.key);
    t.previous_transpose = t.transpose;
}

// 0x8001C2C8
void Driver::finish_channel(Track &t, uint32_t bit) noexcept
{
    const uint32_t keep = ~bit;
    _player.active_tracks &= keep;
    _player.keyed_tracks &= keep;
    _player.priority_tracks &= keep;
    _player.fixed_voice_tracks &= keep;
    _player.noise_tracks &= keep;
    _player.reverb_tracks &= keep;
    _player.pitch_lfo_tracks &= keep;
    t.flags = 0;
    _spu_flags |= SPU_FLAG_VOICE_BITS | SPU_FLAG_NOISE_CLOCK;
}

// The opcodes 0xA0 to 0xFF (table at 0x80052698), but 0xFE
void Driver::execute_opcode(uint32_t op, Track &t, uint32_t bit) noexcept
{
    switch (op) {
    case 0xA0: // Finish the channel
        finish_channel(t, bit);
        break;
    case 0xA1: { // Instrument
        const uint8_t instrument = instrument_index(next_byte(t));
        set_instrument(t, instrument, _instruments[instrument].addr);
        t.instrument = instrument;
        t.spu.volume_scale = 0;
        t.flags &= 0xE6FFEFF7;
        break;
    }
    case 0xA2: { // Length of the next note
        const uint8_t length = next_byte(t);
        t.forced_length = 0;
        t.gate_time_counter = length;
        t.delta_time_counter = length;
        t.previous_delta_time = length;
        break;
    }
    case 0xA3: // Channel volume
        t.channel_volume = uint16_t(next_byte(t) << 8);
        t.spu.update |= UPDATE_VOLUME;
        break;
    case 0xA4: // Portamento of the next note
        t.portamento_length = length_arg(next_byte(t));
        t.portamento_semitones = int8_t(next_byte(t));
        break;
    case 0xA5: // Octave
        t.octave = next_byte(t);
        break;
    case 0xA6: // Octave up
        t.octave = (t.octave + 1) & 0xF;
        break;
    case 0xA7: // Octave down
        t.octave = (t.octave - 1) & 0xF;
        break;
    case 0xA8: // Volume
        t.volume = volume_arg(next_byte(t));
        t.volume_slide_length = 0;
        t.note_volume_slide_length = 0;
        t.spu.update |= UPDATE_VOLUME;
        break;
    case 0xA9: { // Volume slide
        t.volume_slide_length = length_arg(next_byte(t));
        const uint32_t from = t.volume & 0xFFFF0000;
        t.volume_slope = (int32_t(volume_arg(next_byte(t)) - from)) / t.volume_slide_length;
        t.volume = from;
        t.note_volume_slide_length = 0;
        break;
    }
    case 0xAA: // Pan
        t.pan = uint16_t(((next_byte(t) + 64) & 0xFF) << 8);
        t.pan_slide_length = 0;
        t.spu.update |= UPDATE_VOLUME;
        break;
    case 0xAB: { // Pan slide
        t.pan_slide_length = length_arg(next_byte(t));
        const int32_t from = t.pan & 0xFF00;
        const int32_t to = ((next_byte(t) + 64) & 0xFF) << 8;
        t.pan_slope = uint16_t((to - from) / t.pan_slide_length);
        t.pan = uint16_t(from);
        break;
    }
    case 0xAC: { // Noise clock
        const uint8_t clock = next_byte(t);
        if (clock & 0xC0) {
            _player.noise_clock = (_player.noise_clock + (clock & 0x3F)) & 0x3F;
        } else {
            _player.noise_clock = clock;
        }
        _spu_flags |= SPU_FLAG_NOISE_CLOCK;
        break;
    }
    case 0xAD: // Attack rate
        t.spu.adsr1 = uint16_t((t.spu.adsr1 & 0x80FF) | (next_byte(t) << 8));
        t.spu.update |= 0x900;
        t.flags |= FLAG_ATTACK_RATE;
        break;
    case 0xAE: // Decay rate
        t.spu.adsr1 = uint16_t((t.spu.adsr1 & 0xFF0F) | (next_byte(t) << 4));
        t.spu.update |= 0x1000;
        break;
    case 0xAF: // Sustain level
        t.spu.adsr1 = uint16_t((t.spu.adsr1 & 0xFFF0) | next_byte(t));
        t.spu.update |= 0x8000;
        break;
    case 0xB0: // Decay rate and sustain level
        execute_opcode(0xAE, t, bit);
        execute_opcode(0xAF, t, bit);
        break;
    case 0xB1: // Sustain rate
        t.spu.adsr2 = uint16_t((t.spu.adsr2 & 0xE03F) | (next_byte(t) << 6));
        t.spu.update |= 0x2200;
        t.flags |= FLAG_SUSTAIN_RATE;
        break;
    case 0xB2: // Release rate
        t.spu.adsr2 = uint16_t((t.spu.adsr2 & 0xFFE0) | next_byte(t));
        t.spu.update |= 0x4400;
        t.flags |= FLAG_RELEASE_RATE;
        break;
    case 0xB3: { // Envelope of the instrument
        const InstrumentAttr &instr = _instruments[t.instrument];
        t.spu.adsr1 = instr.adsr1;
        t.spu.update |= 0xFF00;
        t.flags &= 0xE6FFFFFF;
        t.spu.adsr2 = instr.adsr2;
        break;
    }
    case 0xB4: { // Vibrato
        t.flags |= FLAG_VIBRATO;
        t.vibrato_delay = next_byte(t);
        t.vibrato_rate = length_arg(next_byte(t));
        t.vibrato_form = next_byte(t);
        const uint32_t depth = (t.vibrato_depth & 0x7F00) >> 8;
        const uint32_t pitch = t.pitch & 0xFFFF;
        const int32_t base = (t.vibrato_depth & 0x8000) ? int32_t(pitch) : int32_t(pitch * 15) >> 8;
        t.vibrato_amplitude = uint16_t(uint32_t(mul(int32_t(depth), base)) >> 7);
        t.vibrato_rate_counter = 1;
        t.vibrato_delay_counter = t.vibrato_delay;
        t.vibrato_pos = LFO_WAVEFORM_STARTS[t.vibrato_form & 0xF];
        break;
    }
    case 0xB5: { // Vibrato depth
        t.vibrato_depth = uint16_t(next_byte(t) << 8);
        const uint32_t depth = (t.vibrato_depth & 0x7F00) >> 8;
        const int32_t base =
                (t.vibrato_depth & 0x8000) ? int32_t(t.pitch) : int32_t(t.pitch * 15) >> 8;
        t.vibrato_amplitude = uint16_t(uint32_t(mul(int32_t(depth), base)) >> 7);
        break;
    }
    case 0xB6: // Vibrato off
        t.vibrato_value = 0;
        t.flags &= ~uint32_t(FLAG_VIBRATO);
        t.spu.update |= UPDATE_PITCH;
        break;
    case 0xB7: // Attack mode
        t.spu.adsr1 &= 0x7FFF;
        if (next_byte(t) == 5) {
            t.spu.adsr1 |= 0x8000;
        }
        t.spu.update |= 0x100;
        break;
    case 0xB8: // Tremolo
        t.flags |= FLAG_TREMOLO;
        t.tremolo_delay = next_byte(t);
        t.tremolo_rate = length_arg(next_byte(t));
        t.tremolo_form = next_byte(t);
        t.tremolo_rate_counter = 1;
        t.tremolo_delay_counter = t.tremolo_delay;
        t.tremolo_pos = LFO_WAVEFORM_STARTS[t.tremolo_form & 0xF];
        break;
    case 0xB9: // Tremolo depth
        t.tremolo_depth = uint16_t((next_byte(t) & 0x7F) << 8);
        break;
    case 0xBA: // Tremolo off
        t.tremolo_value = 0;
        t.flags &= ~uint32_t(FLAG_TREMOLO);
        t.spu.update |= UPDATE_VOLUME;
        break;
    case 0xBB: { // Sustain mode
        const uint8_t mode = next_byte(t);
        t.spu.adsr2 &= 0x3FFF;
        if (mode == 5) {
            t.spu.adsr2 |= 0x8000;
        } else if (mode == 3) {
            t.spu.adsr2 |= 0x4000;
        } else if (mode == 7) {
            t.spu.adsr2 |= 0xC000;
        }
        t.spu.update |= 0x200;
        break;
    }
    case 0xBC: // Pan LFO
        t.flags |= FLAG_PAN_LFO;
        t.pan_lfo_rate = length_arg(next_byte(t));
        t.pan_lfo_form = next_byte(t);
        t.pan_lfo_rate_counter = 1;
        t.pan_lfo_pos = LFO_WAVEFORM_STARTS[t.pan_lfo_form & 0xF];
        break;
    case 0xBD: // Pan LFO depth
        t.pan_lfo_depth = uint16_t(next_byte(t) << 7);
        break;
    case 0xBE: // Pan LFO off
        t.pan_lfo_value = 0;
        t.flags &= ~uint32_t(FLAG_PAN_LFO);
        t.spu.update |= UPDATE_VOLUME;
        break;
    case 0xBF: // Release mode
        t.spu.adsr2 &= 0xFFDF;
        if (next_byte(t) == 7) {
            t.spu.adsr2 |= 0x20;
        }
        t.spu.update |= 0x400;
        break;
    case 0xC0: // Transpose
        t.transpose = int8_t(next_byte(t));
        break;
    case 0xC1: // Relative transpose
        t.transpose = int16_t(t.transpose + int8_t(next_byte(t)));
        break;
    case 0xC2: // Reverb on
        _player.reverb_tracks |= bit;
        _spu_flags |= SPU_FLAG_VOICE_BITS;
        break;
    case 0xC3: // Reverb off
        _player.reverb_tracks &= ~bit;
        _spu_flags |= SPU_FLAG_VOICE_BITS;
        break;
    case 0xC4: // Noise on
        _player.noise_tracks |= bit;
        _spu_flags |= SPU_FLAG_VOICE_BITS | SPU_FLAG_NOISE_CLOCK;
        break;
    case 0xC5: // Noise off
        _player.noise_tracks &= ~bit;
        _spu_flags |= SPU_FLAG_VOICE_BITS | SPU_FLAG_NOISE_CLOCK;
        t.noise_toggle_counter = 0;
        break;
    case 0xC6: // Pitch LFO on
        _player.pitch_lfo_tracks |= bit;
        _spu_flags |= SPU_FLAG_VOICE_BITS;
        break;
    case 0xC7: // Pitch LFO off
        _player.pitch_lfo_tracks &= ~bit;
        _spu_flags |= SPU_FLAG_VOICE_BITS;
        t.pitch_lfo_toggle_counter = 0;
        break;
    case 0xC8: // Loop start
        t.loop_layer = (t.loop_layer + 1) & 3;
        t.loop_addr[t.loop_layer] = t.addr;
        t.loop_counter[t.loop_layer] = 0;
        break;
    case 0xC9: { // Loop
        const uint16_t count = length_arg(next_byte(t));
        if (++t.loop_counter[t.loop_layer] == count) {
            t.loop_layer = (t.loop_layer - 1) & 3;
        } else {
            t.addr = t.loop_addr[t.loop_layer];
        }
        break;
    }
    case 0xCA: // Loop forever
        ++t.loop_counter[t.loop_layer];
        t.addr = t.loop_addr[t.loop_layer];
        break;
    case 0xCB: // Effects off
        t.flags &= 0xFFFFFFC8;
        execute_opcode(0xC5, t, bit);
        execute_opcode(0xC7, t, bit);
        execute_opcode(0xC3, t, bit);
        t.legato &= 0xFFFA;
        break;
    case 0xCC: // Legato
        t.legato = 1;
        break;
    case 0xCE: { // Noise on, toggled after a delay
        const uint8_t delay = next_byte(t);
        t.noise_toggle_counter = uint16_t(delay + 1);
        if (delay == 0) {
            t.noise_toggle_counter = 257;
        }
        execute_opcode(0xC4, t, bit);
        break;
    }
    case 0xCF: { // Noise toggled after a delay
        const uint8_t delay = next_byte(t);
        t.noise_toggle_counter = uint16_t(delay != 0 ? delay + 1 : 257);
        break;
    }
    case 0xD2: { // Pitch LFO on, toggled after a delay
        const uint8_t delay = next_byte(t);
        t.pitch_lfo_toggle_counter = uint16_t(delay != 0 ? delay + 1 : 257);
        execute_opcode(0xC6, t, bit);
        break;
    }
    case 0xD3: { // Pitch LFO toggled after a delay
        const uint8_t delay = next_byte(t);
        t.pitch_lfo_toggle_counter = uint16_t(delay != 0 ? delay + 1 : 257);
        break;
    }
    case 0xD4:
        t.flags |= FLAG_PITCH_SIDE_CHAIN;
        break;
    case 0xD5:
        t.flags &= ~uint32_t(FLAG_PITCH_SIDE_CHAIN);
        break;
    case 0xD6:
        t.flags |= FLAG_VOLUME_SIDE_CHAIN;
        break;
    case 0xD7:
        t.flags &= ~uint32_t(FLAG_VOLUME_SIDE_CHAIN);
        break;
    case 0xD8: // Tuning
    case 0xD9: { // Relative tuning
        const int8_t tuning = int8_t(next_byte(t));
        t.tuning = op == 0xD8 ? tuning : int16_t(t.tuning + tuning);
        const uint32_t product = uint32_t(mul(int32_t(t.pitch), uint8_t(t.tuning)));
        t.tuning_delta = t.tuning >= 0 ? int32_t(product >> 7) : int32_t((product >> 8) - t.pitch);
        t.spu.update |= UPDATE_PITCH;
        break;
    }
    case 0xDA: // Portamento from the previous note
        t.auto_portamento_length = length_arg(next_byte(t));
        t.previous_transpose = 0;
        t.previous_key = 0;
        t.legato = 1;
        break;
    case 0xDB: // Portamento off
        t.auto_portamento_length = 0;
        break;
    case 0xDC: { // Length of the next notes, from the last one
        int32_t length = int8_t(next_byte(t));
        if (length != 0) {
            length += int16_t(t.previous_delta_time);
            if (length <= 0) {
                length = 1;
            } else if (length >= 256) {
                length = 255;
            }
        }
        t.forced_length = int16_t(length);
        break;
    }
    case 0xDD: { // Vibrato depth slide
        const uint16_t length = length_arg(next_byte(t));
        const int32_t to = next_byte(t) << 8;
        t.vibrato_depth_slide_length = length;
        t.vibrato_depth_slope = uint16_t((to - t.vibrato_depth) / length);
        break;
    }
    case 0xDE: { // Tremolo depth slide
        const uint16_t length = length_arg(next_byte(t));
        const int32_t to = (next_byte(t) & 0x7F) << 8;
        t.tremolo_depth_slide_length = length;
        t.tremolo_depth_slope = uint16_t((to - t.tremolo_depth) / length);
        break;
    }
    case 0xDF: { // Pan LFO depth slide
        const uint16_t length = length_arg(next_byte(t));
        const int32_t to = next_byte(t) << 7;
        t.pan_lfo_depth_slide_length = length;
        t.pan_lfo_depth_slope = uint16_t((to - t.pan_lfo_depth) / length);
        break;
    }
    case 0xCD:
    case 0xD0:
    case 0xD1:
    case 0xE0: // Nothing (0xE0: a flag for the sound effects)
        break;
    default: // 0xE1 to 0xFF: finish the channel
        finish_channel(t, bit);
        break;
    }
}

// The opcodes 0xFE 0x00 to 0xFE 0x1F (table at 0x80052818)
void Driver::execute_fe_opcode(uint32_t op, Track &t, uint32_t bit) noexcept
{
    switch (op) {
    case 0x00: // Tempo
        _player.tempo = (uint32_t(next_byte(t)) << 16) | (uint32_t(next_byte(t)) << 24);
        _player.tempo_slide_length = 0;
        break;
    case 0x01: { // Tempo slide
        _player.tempo_slide_length = length_arg(next_byte(t));
        const uint32_t to = (uint32_t(byte(t.addr)) << 16) | (uint32_t(byte(t.addr + 1)) << 24);
        t.addr += 2;
        const uint32_t from = _player.tempo & 0xFFFF0000;
        _player.tempo_slope = int32_t(to - from) / _player.tempo_slide_length;
        _player.tempo = from;
        break;
    }
    case 0x02: { // Reverb depth (without the game's smoothing option)
        const uint32_t lo = next_byte(t);
        const int32_t hi = int8_t(next_byte(t));
        _player.reverb_depth_slide_length = 0;
        _player.reverb_depth = int32_t((uint32_t(hi) << 20) | (lo << 12));
        _spu_flags |= SPU_FLAG_REVERB_DEPTH;
        break;
    }
    case 0x03: { // Reverb depth slide
        _player.reverb_depth_slide_length = length_arg(next_byte(t));
        const uint32_t lo = next_byte(t);
        const int32_t hi = int8_t(next_byte(t));
        const int32_t to = int32_t((uint32_t(hi) << 20) | (lo << 12));
        const int32_t from = int32_t(uint32_t(_player.reverb_depth) & 0xFFFFF000);
        _player.reverb_depth_slope = (to - from) / int16_t(_player.reverb_depth_slide_length);
        _player.reverb_depth = from;
        break;
    }
    case 0x04: // Drum kit on
        if (_player.drum_table != 0) {
            t.flags = (t.flags & 0xE6FFEFF7) | FLAG_DRUM_MODE;
        }
        break;
    case 0x05: // Drum kit off
        t.spu.volume_scale = 0;
        t.flags &= ~uint32_t(FLAG_DRUM_MODE);
        break;
    case 0x06: // Jump
        t.addr += uint32_t(int32_t(next_s16(t)));
        break;
    case 0x07: { // Jump if the condition of the game is reached
        const uint32_t condition = next_byte(t);
        if (_player.condition < condition) {
            t.addr += 2;
        } else {
            t.addr += uint32_t(int32_t(next_s16(t)));
        }
        break;
    }
    case 0x08: // Jump at the last loop
    case 0x09: { // Idem, out of the loop
        const uint16_t count = length_arg(next_byte(t));
        if (uint32_t(t.loop_counter[t.loop_layer] + 1) == count) {
            t.addr += uint32_t(int32_t(next_s16(t)));
            if (op == 0x09) {
                t.loop_layer = (t.loop_layer - 1) & 3;
            }
        } else {
            t.addr += 2;
        }
        break;
    }
    case 0x0A: { // Instrument, without its sample
        const uint8_t instrument = instrument_index(next_byte(t));
        set_instrument(t, instrument, DRIVER_BLOCK_ADDR);
        t.instrument = instrument;
        t.spu.volume_scale = 0;
        t.flags &= 0xE6FFEFF7;
        break;
    }
    case 0x0B: // Sound effect (left out)
        t.addr += 4;
        break;
    case 0x0E: // Sound effects only
    case 0x10:
        t.addr += 1;
        break;
    case 0x0C:
    case 0x0F: // Sound effects only
        t.addr += 2;
        break;
    case 0x12: { // Channel volume slide
        t.channel_volume_slide_length = length_arg(next_byte(t));
        const int32_t from = t.channel_volume & 0x7F00;
        t.channel_volume_slope =
                uint16_t(((next_byte(t) << 8) - from) / t.channel_volume_slide_length);
        t.channel_volume = uint16_t(from);
        break;
    }
    case 0x14: { // Key split
        const uint8_t split = next_byte(t);
        if (_player.key_split_table == 0) {
            break;
        }
        const int16_t offset = int16_t(byte(_player.key_split_table + split * 2u)
                                       | (byte(_player.key_split_table + split * 2u + 1) << 8));
        if (offset < 0) {
            t.spu.volume_scale = 0;
            t.flags &= ~uint32_t(FLAG_KEY_SPLIT);
        } else {
            t.key_split_addr = _player.key_split_table + uint32_t(offset) + 32;
            t.key = 0xFF;
            t.flags = (t.flags & 0xE6FFEFF7) | FLAG_KEY_SPLIT;
        }
        break;
    }
    case 0x15: // Time signature
        _player.ticks_per_beat = next_byte(t);
        _player.beats_per_measure = next_byte(t);
        _player.tick = 0;
        _player.beat = 0;
        break;
    case 0x16: // Measure number
        _player.measure = next_byte(t);
        _player.measure = uint16_t(_player.measure | (next_byte(t) << 8));
        break;
    case 0x17: // Sound effects only, then reverb on
    case 0x18:
        t.addr += op - 0x16;
        execute_opcode(0xC2, t, bit);
        break;
    case 0x19: { // Volume slide at each note
        t.note_volume = volume_arg(next_byte(t));
        t.note_volume_slide_length = length_arg(next_byte(t));
        const int32_t to = int32_t(int8_t(next_byte(t))) << 23;
        t.note_volume_slope = int32_t(uint32_t(to) - t.note_volume) / t.note_volume_slide_length;
        break;
    }
    case 0x1A:
        t.flags |= FLAG_FULL_LENGTH;
        break;
    case 0x1B:
        t.flags &= ~uint32_t(FLAG_FULL_LENGTH);
        break;
    case 0x1C: // Random tuning of the game (left out: an option of the game)
        t.addr += 1;
        break;
    case 0x1D:
        _player.priority_tracks |= bit;
        break;
    case 0x1E:
        _player.priority_tracks &= ~bit;
        break;
    case 0x0D:
    case 0x11: // Nothing
        break;
    default: // 0x13, 0x1F, and above: finish the channel
        finish_channel(t, bit);
        break;
    }
}

} // namespace ff8
