#include "ff7_driver.h"
#include "ff7_tables.h"

#include <cstring>

// Rewrite of the music part of the FF7 sound driver (AKAO), from the
// disassembly of the game (addresses of the original functions in comments).
// The arithmetic is the game's, overflows and rounding included: the SPU
// registers must get the same values.

namespace ff7 {

using namespace akao;

// Silent ADPCM block (with its end/loop flags), uploaded at 0x76FE0 by the
// driver: voices are parked on it
static const uint8_t EMPTY_ADPCM[32] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                         0x0C, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
constexpr uint32_t EMPTY_ADPCM_ADDR = 0x76FE0;
// Music volume (0x80062F5E, no fade)
constexpr int32_t MUSIC_VOLUME = 0x7F;

// libspu ADSR modes
constexpr uint32_t SPU_VOICE_LINEARIncN = 1;
constexpr uint32_t SPU_VOICE_EXPIncN = 5;
constexpr uint32_t SPU_VOICE_EXPDec = 7;

// Pitch of the reference octave (6) to the octave of the note
static uint32_t shift_octave(uint32_t pitch, uint32_t octave) noexcept
{
    if (octave >= 7) {
        return pitch << (octave - 6);
    }
    if (octave < 6) {
        return pitch >> (6 - octave);
    }
    return pitch;
}

// Fine tuning of a pitch (opcodes 0xD8 and 0xD9)
static uint32_t tune(uint32_t pitch, int16_t tuning) noexcept
{
    if (tuning == 0) {
        return pitch;
    }
    const uint32_t delta = uint32_t(mul(int32_t(pitch), tuning)) >> (tuning > 0 ? 7 : 8);
    return (pitch + delta) & 0xFFFF;
}

bool Driver::load(const AkaoSong &song, SpuBus &spu, std::string &error)
{
    _instruments = {};
    _sequence.clear();
    bool empty_uploaded = false, has_sequence = false;
    spu.init_psyq_spu();

    for (const AkaoChunk &chunk : song.chunks) {
        const std::vector<uint8_t> &d = chunk.data;
        if (chunk.is("IDAT")) {
            if (d.size() < 4 || (d.size() - 4) % sizeof(InstrumentAttr) != 0) {
                error = "Invalid IDAT chunk";
                return false;
            }
            const uint32_t first = read_u32(d.data());
            const size_t count = (d.size() - 4) / sizeof(InstrumentAttr);
            // The game copies the whole table, past the slots it uses
            for (size_t i = 0; i < count && first + i < MAX_INSTRUMENTS; ++i) {
                memcpy(&_instruments[first + i], d.data() + 4 + i * sizeof(InstrumentAttr),
                       sizeof(InstrumentAttr));
            }
        } else if (chunk.is("IALL")) {
            if (d.size() < 16) {
                error = "Invalid IALL chunk";
                return false;
            }
            const uint32_t addr = read_u32(d.data()), size = read_u32(d.data() + 4);
            if (size > d.size() - 16 || addr + size > 0x80000) {
                error = "Invalid IALL chunk";
                return false;
            }
            spu.upload(addr, d.data() + 16, size);
            if (!empty_uploaded) {
                // As the game: right after its main instrument set
                spu.upload(EMPTY_ADPCM_ADDR, EMPTY_ADPCM, sizeof(EMPTY_ADPCM));
                empty_uploaded = true;
            }
        } else if (chunk.is("SEQ ")) {
            if (d.size() < 0x14 || memcmp(d.data(), "AKAO", 4) != 0) {
                error = "Invalid SEQ chunk";
                return false;
            }
            // Header: "AKAO", u16 id, u16 size (after the header), u16 reverb type, date
            const size_t size = d[6] | (d[7] << 8);
            const size_t available = d.size() - 0x10;
            _sequence.assign(d.begin() + 0x10,
                             d.begin() + 0x10 + ptrdiff_t(size < available ? size : available));
            _reverb_type = uint16_t(d[8] | (d[9] << 8));
            has_sequence = true;
        }
    }

    if (!has_sequence || _sequence.size() < 4) {
        error = "No sequence (SEQ chunk)";
        return false;
    }
    // Out of the sequence, the channels read the finish opcode
    _sequence.push_back(0xA0);
    if (!empty_uploaded) {
        spu.upload(EMPTY_ADPCM_ADDR, EMPTY_ADPCM, sizeof(EMPTY_ADPCM));
    }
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

uint32_t Driver::instrument_pitch(uint16_t instrument, uint32_t note) const noexcept
{
    return _instruments[instrument].pitch[note % 12];
}

// libspu: SpuSetNoiseVoice, SpuSetReverbVoice and SpuSetPitchLFOVoice
void Driver::spu_set_voice_bits(bool on, uint32_t voices, uint32_t reg) noexcept
{
    uint32_t &bits =
            reg == REG_NOISE ? _noise_bits : (reg == REG_REVERB ? _reverb_bits : _pitch_lfo_bits);
    uint16_t low = uint16_t(bits), high = uint16_t(bits >> 16);
    if (on) {
        low |= uint16_t(voices);
        high |= uint16_t((voices >> 16) & 0xFF);
    } else {
        low &= uint16_t(~voices);
        high &= uint16_t(~((voices >> 16) & 0xFF));
    }
    bits = low | (uint32_t(high) << 16);
    _spu->write(reg, low);
    _spu->write(reg + 2, high);
}

// 0x8002E23C _AkaoWriteSpuRegisters (with libspu's SpuSetVoice*)
void Driver::spu_write_voice(uint32_t voice, const SpuVoiceAttr &attr, uint32_t &update) noexcept
{
    const uint32_t base = voice * 0x10;
    uint16_t &adsr1 = _adsr1[voice];
    uint16_t &adsr2 = _adsr2[voice];
    if (update & UPDATE_PITCH) {
        _spu->write(base + 0x4, attr.pitch);
    }
    if (update & UPDATE_VOLUME) {
        _spu->write(base + 0x0, uint16_t(attr.volume_left) & 0x7FFF);
        _spu->write(base + 0x2, uint16_t(attr.volume_right) & 0x7FFF);
    }
    if (update & UPDATE_START_ADDR) {
        _spu->write(base + 0x6, uint16_t(attr.addr >> 3));
    }
    if (update & UPDATE_LOOP_ADDR) {
        _spu->write(base + 0xE, uint16_t(attr.loop_addr >> 3));
    }
    if (update & (UPDATE_SUSTAIN_RATE | UPDATE_SUSTAIN_MODE)) {
        uint32_t mode;
        switch (attr.sustain_mode) {
        case SPU_VOICE_LINEARIncN:
            mode = 0;
            break;
        case SPU_VOICE_EXPIncN:
            mode = 0x200;
            break;
        case SPU_VOICE_EXPDec:
            mode = 0x300;
            break;
        default: // SPU_VOICE_LINEARDecN
            mode = 0x100;
            break;
        }
        adsr2 = uint16_t((adsr2 & 0x3F) | ((attr.sustain_rate | mode) << 6));
        _spu->write(base + 0xA, adsr2);
    }
    if (update & (UPDATE_ATTACK_RATE | UPDATE_ATTACK_MODE)) {
        const uint32_t mode = attr.attack_mode == SPU_VOICE_EXPIncN ? 0x80 : 0;
        adsr1 = uint16_t((adsr1 & 0xFF) | ((attr.attack_rate | mode) << 8));
        _spu->write(base + 0x8, adsr1);
    }
    if (update & (UPDATE_RELEASE_RATE | UPDATE_RELEASE_MODE)) {
        const uint32_t mode = attr.release_mode == SPU_VOICE_EXPDec ? 0x20 : 0;
        adsr2 = uint16_t((adsr2 & 0xFFC0) | attr.release_rate | mode);
        _spu->write(base + 0xA, adsr2);
    }
    if (update & (UPDATE_DECAY_RATE | UPDATE_SUSTAIN_LEVEL)) {
        adsr1 = uint16_t((adsr1 & 0xFF0F) | (attr.decay_rate << 4));
        _spu->write(base + 0x8, adsr1);
        adsr1 = uint16_t((adsr1 & 0xFFF0) | attr.sustain_level);
        _spu->write(base + 0x8, adsr1);
    }
    update &= ~uint32_t(UPDATE_INSTRUMENT | UPDATE_VOLUME | UPDATE_PITCH);
}

// The tracks out of the mask play at volume 0, so that their commands and the pitch
// modulation by their voices remain
bool Driver::set_track_mask(uint32_t mask)
{
    _mask_muted_voices = mask != 0 ? ~mask & ALL_VOICES : 0;
    _muted_voices = _mask_muted_voices | _live_muted_voices;
    return true;
}

// Idem, at once: the volumes of the voices are written again
bool Driver::set_muted_tracks(uint32_t mask)
{
    _live_muted_voices = mask & ALL_VOICES;
    const uint32_t muted = _mask_muted_voices | _live_muted_voices;
    if (muted != _muted_voices) {
        _muted_voices = muted;
        for (Track &t : _tracks) {
            t.spu.update |= UPDATE_VOLUME;
        }
    }
    return true;
}

// AkaoInitialize (0x8002988C) and _AkaoReset (0x800294BC), with what
// libspu's SpuInit leaves in the registers
void Driver::start(SpuBus &spu)
{
    _spu = &spu;
    _player = {};
    _tracks = {};
    _pending_play = true;
    _tempo_message = {};
    _pitch_message = {};
    _tempo_scale = {};
    _pitch_scale = {};
    _transition_counter = 0;
    _noise_bits = _reverb_bits = _pitch_lfo_bits = 0;
    _adsr1 = {};
    _adsr2 = {};
    _libspu.init(spu);

    // _AkaoReset: SpuSetCommonAttr
    spu.write(REG_MAIN_VOLUME_LEFT, 0x3FFF);
    spu.write(REG_MAIN_VOLUME_RIGHT, 0x3FFF);
    spu.write(REG_CD_VOLUME_LEFT, 0x7FFF);
    spu.write(REG_CD_VOLUME_RIGHT, 0x7FFF);
    spu.write(REG_EXTERN_VOLUME_LEFT, 0);
    spu.write(REG_EXTERN_VOLUME_RIGHT, 0);
    _libspu.enable_cd_audio();
    for (uint32_t v = 0; v < VOICE_COUNT; ++v) {
        _tracks[v].spu.voice = v;
        spu.write(v * 0x10 + 0x0, 0);
        spu.write(v * 0x10 + 0x2, 0);
    }

    // AkaoPostMessage (0x8002DA7C), message 0x10: the reverb is set at once,
    // the song is played at the next interrupt
    set_reverb_mode(_reverb_type);
}

// 0x80029AF0 AkaoSetReverbMode
void Driver::set_reverb_mode(uint16_t type) noexcept
{
    // akaoClearSpu
    _libspu.write_mask(REG_KEY_OFF, 0);
    update_reverb_voices();
    update_pitch_lfo_voices();
    update_noise_voices();

    if (type == _libspu.reverb_mode() || type >= 10) {
        return;
    }
    _player.reverb_type = type;
    _libspu.set_reverb_mode(type);
}

// 0x80029C48 _AkaoLoadTracks
void Driver::load_tracks() noexcept
{
    const uint32_t mask = read_u32(_sequence.data()) & ALL_VOICES;
    _player.key_off_voices |= ALL_VOICES;
    _player.active_voices = mask;
    uint32_t pos = 4;
    for (uint32_t v = 0; v < VOICE_COUNT; ++v) {
        if (!(mask & (1u << v))) {
            continue;
        }
        Track &t = _tracks[v];
        const uint32_t offset = byte(pos) | (byte(pos + 1) << 8);
        pos += 2;
        t.addr = pos + offset;
        t.length = 0x103;
        t.master_volume = 0x7F;
        set_instrument(t, 0x14);
        t.volume = 0x3FFF0000;
        t.overlay_balance = 0x4000;
        t.pan = 0x4000;
        t.drum_addr = 0;
        t.tuning = 0;
        t.transpose = 0;
        t.pitch_bend = 0;
        t.pitch_bend_slide_amount = 0;
        t.pitch_bend_slide_counter = 0;
        t.portamento_speed = 0;
        t.forced_length = 0;
        t.previous_delta_time = 0;
        t.overlay_balance_slide_length = 0;
        t.volume_slide_length = 0;
        t.pan_slide_length = 0;
        t.flags = 0;
        t.loop_layer = 0;
        t.legato_flags = 0;
        t.pan_lfo_amplitude = 0;
        t.pan_lfo_depth = 0;
        t.tremolo_depth = 0;
        t.vibrato_depth = 0;
        t.pan_lfo_depth_slide_length = 0;
        t.tremolo_depth_slide_length = 0;
        t.vibrato_depth_slide_length = 0;
        t.pitch_lfo_toggle_counter = 0;
        t.noise_toggle_counter = 0;
    }
    _player.tempo = 0xFFFF0000;
    _player.time_counter = 1;
    _player.tempo_slide_length = 0;
    _player.reverb_depth = 0;
    _player.reverb_depth_slide_length = 0;
    _player.reverb_depth_slope = 0;
    _player.spucnt = 0;
    _player.tick = 0;
    _player.ticks_per_beat = 0;
    _player.beat = 0;
    _player.measure = 0;
    _player.noise_voices = 0;
    _player.reverb_voices = 0;
    _player.pitch_lfo_voices = 0;
    _player.condition = 0;
    _player.condition_ack = 0;
    _player.keyed_voices = 0;
    _player.key_on_voices = 0;
    _player.alternate_voices = 0;
    _player.overlay_voices = 0;
    update_noise_voices();
    update_reverb_voices();
    update_pitch_lfo_voices();
}

// 0x80030234 _AkaoTimerCallback: one call of _AkaoMain (the game calls it
// once more when interrupts were missed)
void Driver::timer_interrupt()
{
    main();
}

// 0x800308D4 _AkaoMain (music player only)
void Driver::main() noexcept
{
    dsp_main();

    uint32_t voices = _player.active_voices;
    if (voices) {
        _player.time_counter +=
                uint32_t(apply_scale(int32_t(_player.tempo >> 16), _tempo_scale.scale()));
        if (_player.time_counter & 0xFFFF0000) {
            _player.time_counter &= 0xFFFF;
            for (uint32_t v = 0; voices != 0; ++v) {
                const uint32_t bit = 1u << v;
                if (!(voices & bit)) {
                    continue;
                }
                Track &t = _tracks[v];
                t.length = uint16_t(t.length + 0xFEFF);
                if ((t.length & 0xFF) == 0) {
                    dispatch_voice(t, bit);
                } else if ((t.length & 0xFF00) == 0) {
                    t.length |= 0x100;
                    _player.key_off_voices |= bit;
                    _player.keyed_voices &= ~bit;
                }
                dsp_on_tick(t, bit);
                voices ^= bit;
            }
            if (_player.tempo_slide_length) {
                --_player.tempo_slide_length;
                _player.tempo += uint32_t(_player.tempo_slope);
            }
            if (_player.reverb_depth_slide_length) {
                --_player.reverb_depth_slide_length;
                _player.reverb_depth += _player.reverb_depth_slope;
                _player.spucnt |= SPUCNT_REVERB;
            }
            if (_player.ticks_per_beat && ++_player.tick == _player.ticks_per_beat) {
                _player.tick = 0;
                if (++_player.beat == _player.beats_per_measure) {
                    _player.beat = 0;
                    ++_player.measure;
                }
            }
        }
    }

    // _AkaoDispatchMessages
    if (_pending_play) {
        _pending_play = false;
        load_tracks();
    }
    // Messages set_music_tempo (0x8002C5A8), set_music_tempo_trans (0x8002C5C8),
    // set_music_pitch (0x8002C6A4) and set_music_pitch_trans (0x8002C6C4)
    if (_tempo_message.pending) {
        _tempo_message.pending = false;
        _tempo_scale.start(_tempo_message.value, _tempo_message.steps);
    }
    if (_pitch_message.pending) {
        _pitch_message.pending = false;
        _pitch_scale.start(_pitch_message.value, _pitch_message.steps);
    }
    transitions();
    key_off_voices();
}

// 0x80030380: transitions asked by the game, every 4 calls (tempo and
// pitch; the music volume fades are not used)
void Driver::transitions() noexcept
{
    if ((++_transition_counter & 3) != 0) {
        return;
    }
    // A new pitch scale: the pitch of every voice is written again (an immediate change only
    // applies to the next pitch writes)
    if (step_scales(_tempo_scale, _pitch_scale)) {
        for (Track &t : _tracks) {
            t.spu.update |= UPDATE_PITCH;
        }
    }
}

bool Driver::set_tempo(int8_t value, uint32_t transition_steps)
{
    _tempo_message = { true, value,
                       uint16_t(transition_steps > 0x7FFF ? 0x7FFF : transition_steps) };
    return true;
}

bool Driver::set_pitch(int8_t value, uint32_t transition_steps)
{
    _pitch_message = { true, value,
                       uint16_t(transition_steps > 0x7FFF ? 0x7FFF : transition_steps) };
    return true;
}

// 0x8002F848 _AkaoDspMain (music player only)
void Driver::dsp_main() noexcept
{
    if (_player.spucnt & SPUCNT_REVERB) {
        _libspu.set_reverb_depth(uint16_t(uint32_t(_player.reverb_depth) >> 16));
        _player.spucnt ^= SPUCNT_REVERB;
    }
    if (_player.spucnt & 0x10) {
        _libspu.set_noise_clock(_player.noise_clock);
        _player.spucnt ^= 0x10;
    }

    uint32_t key_on = 0;
    if (_player.active_voices) {
        uint32_t voices = _player.active_voices & _player.keyed_voices;
        key_on |= _player.key_on_voices;
        for (uint32_t v = 0; voices != 0; ++v) {
            const uint32_t bit = 1u << v;
            if (!(voices & bit)) {
                continue;
            }
            voices ^= bit;
            Track &t = _tracks[v];
            calculate_volume_and_pitch(t, v);
            if (!t.spu.update) {
                continue;
            }
            if (_muted_voices & bit) {
                t.spu.volume_left = 0;
                t.spu.volume_right = 0;
            }
            if (t.flags & FLAG_OVERLAY_VOICE) {
                dsp_overlay_voice(t);
                continue;
            }
            if (t.flags & FLAG_ALTERNATE_VOICE) {
                if (_player.key_on_voices & bit) {
                    t.flags ^= FLAG_ALTERNATE_VOICE_ACTIVE;
                    t.spu.update |= 0x1FF93;
                }
                const uint32_t alternate_bit = 1u << t.alternate_voice;
                if (t.flags & FLAG_ALTERNATE_VOICE_ACTIVE) {
                    spu_write_voice(t.alternate_voice, t.spu, t.spu.update);
                    if (key_on & bit) {
                        key_on = (key_on | alternate_bit) & ~bit;
                    }
                    continue;
                }
            }
            spu_write_voice(t.spu.voice, t.spu, t.spu.update);
        }
        _player.key_on_voices = 0;
    }
    if (key_on) {
        _libspu.write_mask(REG_KEY_ON, key_on);
    }
}

// 0x8002ED34 _AkaoCalculateVolumeAndPitch
void Driver::calculate_volume_and_pitch(Track &t, uint32_t voice) noexcept
{
    // Previous channel, for the side chains (none before the first one)
    const uint16_t previous_pitch = voice > 0 ? _tracks[voice - 1].spu.pitch : 0;
    uint32_t volume = uint32_t(mul(t.volume_high(), int32_t(t.master_volume))) >> 7;

    if ((t.flags & FLAG_VIBRATO) && t.vibrato_delay_counter == 0 && --t.vibrato_rate_counter == 0) {
        t.vibrato_rate_counter = t.vibrato_rate;
        const int16_t value = lfo_value(LFO_WAVEFORMS, t.vibrato_lfo, true);
        const int32_t amplitude = mul(t.vibrato_max_amplitude, value) >> 16;
        if (amplitude != t.vibrato_amplitude) {
            t.vibrato_amplitude = int16_t(amplitude);
            t.spu.update |= UPDATE_PITCH;
            if (amplitude >= 0) {
                t.vibrato_amplitude = int16_t(amplitude * 2);
            }
        }
    }
    if ((t.flags & FLAG_TREMOLO) && t.tremolo_delay_counter == 0 && --t.tremolo_rate_counter == 0) {
        t.tremolo_rate_counter = t.tremolo_rate;
        int32_t amplitude = mul(int32_t(volume), t.tremolo_depth >> 8);
        const int16_t value = lfo_value(LFO_WAVEFORMS, t.tremolo_lfo, true);
        amplitude = int32_t(uint32_t(amplitude) << 9) >> 16;
        amplitude = mul(amplitude, value) >> 15;
        if (amplitude != t.tremolo_amplitude) {
            t.tremolo_amplitude = int16_t(amplitude);
            t.spu.update |= UPDATE_VOLUME;
        }
    }
    if ((t.flags & FLAG_PAN_LFO) && --t.pan_lfo_rate_counter == 0) {
        t.pan_lfo_rate_counter = t.pan_lfo_rate;
        const int16_t value = lfo_value(LFO_WAVEFORMS, t.pan_lfo, true);
        const int32_t amplitude = mul(t.pan_lfo_depth >> 8, value) >> 15;
        if (amplitude != t.pan_lfo_amplitude) {
            t.pan_lfo_amplitude = int16_t(amplitude);
            t.spu.update |= UPDATE_VOLUME;
        }
    }
    if (t.flags & FLAG_PITCH_VOLUME_SIDE_CHAIN) {
        const int32_t pitch = int32_t(uint32_t(previous_pitch) << 17) >> 16;
        t.spu.update |= UPDATE_VOLUME;
        volume = uint32_t(mul(pitch, int32_t(t.master_volume))) >> 7;
    }

    if (t.spu.update & UPDATE_VOLUME) {
        int32_t v = int32_t(volume) + t.tremolo_amplitude;
        v = mul(v, MUSIC_VOLUME) >> 7;
        const uint32_t pan = ((t.pan >> 8) + uint32_t(int32_t(t.pan_lfo_amplitude))) & 0xFF;
        t.spu.volume_left = int16_t(mul(v, VOLUME_TABLE_LR[pan]) >> 15);
        t.spu.volume_right = int16_t(mul(v, VOLUME_TABLE_LR[pan + 0x100]) >> 15);
    }

    int32_t pitch;
    if (t.flags & FLAG_PLAYBACK_RATE_SIDE_CHAIN) {
        pitch = int32_t(previous_pitch) + t.vibrato_amplitude + t.pitch_bend_high();
        t.spu.update |= UPDATE_PITCH;
    } else if (t.spu.update & UPDATE_PITCH) {
        pitch = t.vibrato_amplitude + int32_t(t.pitch) + t.pitch_bend_high();
    } else {
        return;
    }
    pitch = apply_scale(pitch, _pitch_scale.scale());
    t.spu.pitch = uint16_t(pitch & 0x3FFF);
}

// 0x8002F738 _AkaoDspOverlayVoice: the note is played by two voices, with
// two instruments mixed by the overlay balance
void Driver::dsp_overlay_voice(Track &t) noexcept
{
    Track &other = _tracks[t.overlay_voice];
    const int32_t balance = int16_t(t.overlay_balance);
    const int32_t first = int32_t((0x7F - (balance >> 8)) & 0xFFFF);
    const int32_t left = t.spu.volume_left, right = t.spu.volume_right;
    t.spu.volume_left = int16_t(mul(left, first) >> 8);
    other.spu.volume_left = int16_t(mul(left, balance) >> 16);
    t.spu.volume_right = int16_t(mul(right, first) >> 8);
    other.spu.volume_right = int16_t(mul(right, balance) >> 16);
    other.spu.pitch = t.spu.pitch;
    other.spu.update |= t.spu.update;
    spu_write_voice(t.spu.voice, t.spu, t.spu.update);
    spu_write_voice(t.overlay_voice, other.spu, other.spu.update);
}

// 0x8002E478 _AkaoDspOnTick: slides, LFO delays and toggles
void Driver::dsp_on_tick(Track &t, uint32_t voice_bit) noexcept
{
    if (t.volume_slide_length) {
        --t.volume_slide_length;
        const int32_t volume = t.volume + t.volume_slope;
        if ((uint32_t(volume) & 0xFFE00000) != (uint32_t(t.volume) & 0xFFE00000)) {
            t.spu.update |= UPDATE_VOLUME;
        }
        t.volume = volume;
    }
    if (t.overlay_balance_slide_length) {
        --t.overlay_balance_slide_length;
        const uint32_t balance =
                uint32_t(int32_t(int16_t(t.overlay_balance)) + t.overlay_balance_slope);
        if ((t.flags & FLAG_OVERLAY_VOICE) && (balance & 0xFF00) != (t.overlay_balance & 0xFF00u)) {
            t.spu.update |= UPDATE_VOLUME;
        }
        t.overlay_balance = uint16_t(balance);
    }
    if (t.pan_slide_length) {
        --t.pan_slide_length;
        const uint32_t pan = t.pan + uint32_t(int32_t(t.pan_slope));
        if ((pan & 0xFF00) != (t.pan & 0xFF00u)) {
            t.spu.update |= UPDATE_VOLUME;
        }
        t.pan = uint16_t(pan);
    }
    if (t.vibrato_delay_counter) {
        --t.vibrato_delay_counter;
    }
    if (t.tremolo_delay_counter) {
        --t.tremolo_delay_counter;
    }
    if (t.noise_toggle_counter && --t.noise_toggle_counter == 0) {
        _player.noise_voices ^= voice_bit;
        _player.spucnt |= 0x10;
        update_noise_voices();
    }
    if (t.pitch_lfo_toggle_counter && --t.pitch_lfo_toggle_counter == 0) {
        _player.pitch_lfo_voices ^= voice_bit;
        update_pitch_lfo_voices();
    }
    if (t.vibrato_depth_slide_length) {
        --t.vibrato_depth_slide_length;
        t.vibrato_depth = uint16_t(t.vibrato_depth + t.vibrato_depth_slope);
        const uint32_t depth = (t.vibrato_depth & 0x7F00) >> 8;
        const uint32_t pitch = (t.vibrato_depth & 0x8000) ? t.pitch : (t.pitch * 15) >> 8;
        t.vibrato_max_amplitude = uint16_t(uint32_t(mul(int32_t(depth), int32_t(pitch))) >> 7);
        if (t.vibrato_delay_counter == 0 && t.vibrato_rate_counter != 1) {
            uint32_t pos = t.vibrato_lfo;
            const int32_t amplitude =
                    mul(t.vibrato_max_amplitude, lfo_value(LFO_WAVEFORMS, pos, false)) >> 16;
            if (amplitude != t.vibrato_amplitude) {
                t.vibrato_amplitude = int16_t(amplitude);
                t.spu.update |= UPDATE_PITCH;
                if (amplitude >= 0) {
                    t.vibrato_amplitude = int16_t(amplitude * 2);
                }
            }
        }
    }
    if (t.tremolo_depth_slide_length) {
        --t.tremolo_depth_slide_length;
        t.tremolo_depth = uint16_t(t.tremolo_depth + t.tremolo_depth_slope);
        if (t.tremolo_delay_counter == 0 && t.tremolo_rate_counter != 1) {
            uint32_t pos = t.tremolo_lfo;
            const int16_t value = lfo_value(LFO_WAVEFORMS, pos, false);
            const uint32_t volume = uint32_t(mul(t.volume_high(), int32_t(t.master_volume))) >> 7;
            int32_t amplitude = mul(int32_t(volume), t.tremolo_depth >> 8);
            amplitude = int32_t(uint32_t(amplitude) << 9) >> 16;
            amplitude = mul(amplitude, value) >> 15;
            if (amplitude != t.tremolo_amplitude) {
                t.tremolo_amplitude = int16_t(amplitude);
                t.spu.update |= UPDATE_VOLUME;
            }
        }
    }
    if (t.pan_lfo_depth_slide_length) {
        t.pan_lfo_depth = uint16_t(t.pan_lfo_depth + t.pan_lfo_depth_slope);
        --t.pan_lfo_depth_slide_length;
        if (t.pan_lfo_rate_counter != 1) {
            uint32_t pos = t.pan_lfo;
            const int32_t amplitude =
                    mul(t.pan_lfo_depth >> 8, lfo_value(LFO_WAVEFORMS, pos, false)) >> 15;
            if (amplitude != t.pan_lfo_amplitude) {
                t.pan_lfo_amplitude = int16_t(amplitude);
                t.spu.update |= UPDATE_VOLUME;
            }
        }
    }
    if (t.pitch_bend_slide_counter) {
        --t.pitch_bend_slide_counter;
        const int32_t bend = t.pitch_bend + t.pitch_bend_slope;
        if ((uint32_t(bend) & 0xFFFF0000) != (uint32_t(t.pitch_bend) & 0xFFFF0000)) {
            t.spu.update |= UPDATE_PITCH;
        }
        t.pitch_bend = bend;
    }
}

// 0x8002FDA0 getVoicesBits: the voices and their overlay or alternate voices
uint32_t Driver::voices_bits(uint32_t voices) const noexcept
{
    uint32_t result = voices;
    for (uint32_t v = 0; voices != 0; ++v) {
        const uint32_t bit = 1u << v;
        if (!(voices & bit)) {
            continue;
        }
        voices ^= bit;
        const Track &t = _tracks[v];
        if (t.flags & FLAG_OVERLAY_VOICE) {
            result |= 1u << t.overlay_voice;
        } else if (t.flags & FLAG_ALTERNATE_VOICE) {
            result |= 1u << t.alternate_voice;
        }
    }
    return result;
}

// 0x8002FE48: key off of the voices whose notes ended
void Driver::key_off_voices() noexcept
{
    uint32_t voices = 0;
    if (_player.active_voices) {
        if (_player.key_off_voices) {
            voices = voices_bits(_player.key_off_voices);
        }
        _player.key_off_voices = 0;
    }
    if (voices) {
        _libspu.write_mask(REG_KEY_OFF, voices);
    }
}

// 0x8002FF4C _AkaoSpuNoiseVoice
void Driver::update_noise_voices() noexcept
{
    const uint32_t voices = voices_bits(_player.noise_voices);
    spu_set_voice_bits(true, voices, REG_NOISE);
    spu_set_voice_bits(false, voices ^ ALL_VOICES, REG_NOISE);
}

// 0x80030038 _AkaoSpuReverbVoice
void Driver::update_reverb_voices() noexcept
{
    const uint32_t voices = voices_bits(_player.reverb_voices);
    spu_set_voice_bits(true, voices, REG_REVERB);
    spu_set_voice_bits(false, voices ^ ALL_VOICES, REG_REVERB);
}

// 0x80030148 _AkaoSpuPitchLFOVoice
void Driver::update_pitch_lfo_voices() noexcept
{
    const uint32_t voices = voices_bits(_player.pitch_lfo_voices);
    spu_set_voice_bits(true, voices, REG_PITCH_LFO);
    spu_set_voice_bits(false, voices ^ ALL_VOICES, REG_PITCH_LFO);
}

// 0x80031820 AkaoSetInstrument
void Driver::set_instrument(Track &t, uint8_t instrument) noexcept
{
    const InstrumentAttr &i = _instruments[instrument];
    t.instrument = instrument;
    t.spu.addr = i.addr;
    t.spu.loop_addr = i.loop_addr;
    t.spu.attack_mode = i.adsr_attack_mode;
    t.spu.sustain_mode = i.adsr_sustain_mode;
    t.spu.release_mode = i.adsr_release_mode;
    t.spu.attack_rate = i.adsr_attack_rate;
    t.spu.decay_rate = i.adsr_decay_rate;
    t.spu.sustain_level = i.adsr_sustain_level;
    t.spu.sustain_rate = i.adsr_sustain_rate;
    t.spu.update |= UPDATE_INSTRUMENT;
    t.spu.release_rate = i.adsr_release_rate;
}

// 0x800318BC _AkaoReadNextNote: looks ahead for the next note (opcodes
// skipped, jumps and loops followed), to know whether the current note is
// tied to it
uint8_t Driver::read_next_note(Track &t) noexcept
{
    uint32_t pos = t.addr;
    uint32_t layer = t.loop_layer & 3;
    // The game would hang on a loop without notes
    for (int guard = 0; guard < 0x10000; ++guard) {
        const uint8_t op = byte(pos);
        if (op < 0x9A) {
            if (op >= 143) { // Rest
                t.portamento_speed = 0;
                t.legato_flags &= 0xFFFA;
            }
            return op;
        }
        if (op < 0xA0) {
            return 0xA0;
        }
        const uint8_t length = OPCODE_LENGTHS[op - 0xA0];
        if (length != 0) {
            pos += length;
            continue;
        }
        ++pos;
        switch (op) {
        case 0xC9: // Return to loop point up to N times
            if (byte(pos) == t.loop_counts[layer] + 1u) {
                ++pos;
                layer = (layer + 0xFFFF) & 3;
            } else {
                pos = t.loop_addrs[layer];
            }
            break;
        case 0xCA: // Return to loop point
            pos = t.loop_addrs[layer];
            break;
        case 0xF0: // Jump on the Nth repeat
        case 0xF1: // Break the loop on the Nth repeat
            if (byte(pos) == t.loop_counts[layer] + 1u) {
                const int16_t offset = int16_t(byte(pos + 1) | (byte(pos + 2) << 8));
                pos += 3 + uint32_t(int32_t(offset));
                layer = (layer + 0xFFFF) & 3;
            } else {
                pos += 3;
            }
            break;
        case 0xCB: // Reset sound effects
        case 0xCD: // Legato off
        case 0xD1: // Full length notes off
        case 0xDB: // Portamento off
            t.portamento_speed = 0;
            t.legato_flags &= 0xFFFA;
            break;
        case 0xEE: { // Jump
            const int16_t offset = int16_t(byte(pos) | (byte(pos + 1) << 8));
            pos += 2 + uint32_t(int32_t(offset));
            break;
        }
        case 0xEF: { // Conditional jump
            const uint8_t condition = byte(pos++);
            if (_player.condition < condition) {
                pos += 2;
            } else {
                const int16_t offset = int16_t(byte(pos) | (byte(pos + 1) << 8));
                pos += 2 + uint32_t(int32_t(offset));
            }
            break;
        }
        default: // Finish channel, unknown
            t.portamento_speed = 0;
            t.legato_flags &= 0xFFFA;
            return 0xA0;
        }
    }
    return 0xA0;
}

// 0x80030E7C _AkaoDispatchVoice: reads the opcodes up to the next note
void Driver::dispatch_voice(Track &t, uint32_t voice_bit) noexcept
{
    uint8_t op;
    for (;;) {
        op = next_byte(t);
        if (op < 0xA0) {
            break;
        }
        execute_opcode(op, t, voice_bit);
        if (op == 0xA0) {
            return;
        }
    }

    const uint8_t next = read_next_note(t);
    if (t.forced_length) {
        t.length = uint16_t(t.forced_length * 0x101);
    }
    if (t.length & 0xFF) {
        // Length set by an opcode: the gate ends 2 ticks earlier, except
        // before a tie or with legato
        if (next >= 143 || (next < 132 && !(t.legato_flags & 5))) {
            t.length = uint16_t(t.length - 0x200);
        }
    } else {
        uint16_t length = DELTA_TIME_TABLE[op % 11];
        if (!(uint8_t(next - 132) < 11) && !(t.legato_flags & 5)) {
            length = uint16_t(length - 0x200);
        }
        t.length = length;
    }
    t.previous_delta_time = t.length & 0xFF;

    if (op >= 143) { // Rest
        t.portamento_speed = 0;
        t.vibrato_amplitude = 0;
        t.tremolo_amplitude = 0;
        t.legato_flags &= ~2;
        return;
    }

    if (op < 132) { // Note (132 to 142: tie)
        const uint32_t note = op / 11;
        uint32_t pitch;
        if (t.flags & FLAG_DRUM_MODE) {
            _player.key_on_voices |= voice_bit;
            const uint32_t key = t.drum_addr + (note % 12) * 5;
            const uint8_t instrument = byte(key);
            if (instrument != t.instrument) {
                const InstrumentAttr &i = _instruments[instrument];
                t.instrument = instrument;
                t.spu.addr = i.addr;
                t.spu.loop_addr = i.loop_addr;
                t.spu.attack_rate = i.adsr_attack_rate;
                t.spu.decay_rate = i.adsr_decay_rate;
                t.spu.sustain_level = i.adsr_sustain_level;
                t.spu.sustain_rate = i.adsr_sustain_rate;
                t.spu.attack_mode = i.adsr_attack_mode;
                t.spu.sustain_mode = i.adsr_sustain_mode;
                if (!(t.flags & FLAG_ALTERNATE_VOICE)) {
                    t.spu.release_rate = i.adsr_release_rate;
                    t.spu.update |= UPDATE_INSTRUMENT;
                    t.spu.release_mode = i.adsr_release_mode;
                } else {
                    t.spu.update |= UPDATE_ALL_BUT_RELEASE;
                }
            }
            const uint32_t drum_note = byte(key + 1);
            pitch = shift_octave(instrument_pitch(instrument, drum_note), drum_note / 12);
            t.volume = int32_t((uint32_t(byte(key + 2)) | (uint32_t(byte(key + 3)) << 8)) << 16);
            t.pan = uint16_t(byte(key + 4) << 8);
        } else {
            uint32_t n = note + t.octave * 12u;
            if (t.portamento_speed && t.previous_note) {
                // Portamento: slide from the previous note
                const uint32_t from =
                        (t.previous_note & 0xFF) + (uint16_t(t.previous_transpose) & 0xFF);
                const uint32_t target = (n & 0xFF) + uint16_t(t.transpose);
                t.pitch_bend_slide_length = t.portamento_speed;
                t.pitch_bend_slide_amount =
                        int16_t(target - t.previous_note - uint16_t(t.previous_transpose));
                t.note = uint16_t(t.previous_note
                                  - (uint16_t(t.transpose) - uint16_t(t.previous_transpose)));
                n = from;
            } else {
                t.note = uint16_t(n & 0xFF);
                n = (n & 0xFF) + (uint16_t(t.transpose) & 0xFF);
            }
            n &= 0xFF;
            if (!(t.legato_flags & 2)) {
                _player.key_on_voices |= voice_bit;
                if (t.flags & FLAG_OVERLAY_VOICE) {
                    _player.key_on_voices |= 1u << t.overlay_voice;
                }
                t.pitch_bend_slide_counter = 0;
            }
            pitch = shift_octave(instrument_pitch(t.instrument, n % 12), n / 12);
        }

        _player.keyed_voices |= voice_bit;
        t.spu.update |= UPDATE_VOLUME | UPDATE_PITCH;
        pitch = tune(pitch, t.tuning);
        t.pitch = pitch;
        if (t.flags & FLAG_VIBRATO) {
            const uint32_t depth = (t.vibrato_depth & 0x7F00) >> 8;
            const uint32_t base = (t.vibrato_depth & 0x8000) ? pitch : (pitch * 15) >> 8;
            t.vibrato_max_amplitude = uint16_t(uint32_t(mul(int32_t(depth), int32_t(base))) >> 7);
            t.vibrato_lfo = LFO_WAVEFORM_STARTS[t.vibrato_form & 0xF];
            t.vibrato_delay_counter = t.vibrato_delay;
            t.vibrato_rate_counter = 1;
        }
        if (t.flags & FLAG_TREMOLO) {
            t.tremolo_lfo = LFO_WAVEFORM_STARTS[t.tremolo_form & 0xF];
            t.tremolo_delay_counter = t.tremolo_delay;
            t.tremolo_rate_counter = 1;
        }
        if (t.flags & FLAG_PAN_LFO) {
            t.pan_lfo = LFO_WAVEFORM_STARTS[t.pan_lfo_form & 0xF];
            t.pan_lfo_rate_counter = 1;
        }
        t.vibrato_amplitude = 0;
        t.tremolo_amplitude = 0;
        t.pitch_bend = 0;
    }

    // Notes and ties
    t.legato_flags = uint16_t((t.legato_flags & ~2) | ((t.legato_flags & 1) << 1));
    if (t.pitch_bend_slide_amount) {
        t.note = uint16_t(t.note + t.pitch_bend_slide_amount);
        const uint32_t n = ((t.note & 0xFF) + (uint16_t(t.transpose) & 0xFF)) & 0xFF;
        const uint32_t target =
                shift_octave(tune(instrument_pitch(t.instrument, n % 12), t.tuning) << 16, n / 12);
        t.pitch_bend_slide_counter = t.pitch_bend_slide_length;
        const int32_t from = int32_t((t.pitch << 16) + uint32_t(t.pitch_bend));
        t.pitch_bend_slope = int32_t(target - uint32_t(from)) / t.pitch_bend_slide_counter;
        t.pitch_bend_slide_amount = 0;
    }
    t.previous_note = t.note;
    t.previous_transpose = t.transpose;
}

// 0x80033894 opcodeFinishChannel (0xA0)
void Driver::finish_channel(Track &t, uint32_t voice_bit) noexcept
{
    const uint32_t mask = voice_bit ^ ALL_VOICES;
    _player.active_voices &= mask;
    _player.noise_voices &= mask;
    _player.pitch_lfo_voices &= mask;
    _player.reverb_voices &= mask;
    if (t.flags & FLAG_OVERLAY_VOICE) {
        _player.overlay_voices &= ~(1u << t.overlay_voice);
    }
    if (t.flags & FLAG_ALTERNATE_VOICE) {
        _player.alternate_voices &= ~(1u << t.alternate_voice);
    }
    t.flags = 0;
    _player.spucnt |= 0x10;
    update_noise_voices();
    update_reverb_voices();
    update_pitch_lfo_voices();
}

// Opcodes 0xA0 to 0xFF (jump table at 0x80049AA8)
void Driver::execute_opcode(uint8_t op, Track &t, uint32_t voice_bit) noexcept
{
    Player &p = _player;
    auto overlay_track = [this, &t]() -> Track * {
        return (t.flags & FLAG_OVERLAY_VOICE) ? &_tracks[t.overlay_voice] : nullptr;
    };
    auto read_s16 = [this, &t]() -> int16_t {
        const uint8_t low = next_byte(t);
        return int16_t(low | (next_byte(t) << 8));
    };
    auto change_instrument_pitch = [this, &t](uint8_t instrument) {
        // Same note with the new instrument
        const uint32_t from = _instruments[t.instrument].pitch[0];
        t.spu.update |= UPDATE_PITCH;
        if (from != 0) {
            t.pitch = uint32_t(mul(int32_t(t.pitch), int32_t(_instruments[instrument].pitch[0])))
                    / from;
        }
    };
    auto vibrato_max_amplitude = [&t]() {
        const int32_t depth = (t.vibrato_depth & 0x7F00) >> 8;
        const int32_t pitch =
                (t.vibrato_depth & 0x8000) ? int32_t(t.pitch) : mul(int32_t(t.pitch), 15) >> 8;
        t.vibrato_max_amplitude = uint16_t(mul(depth, pitch) >> 7);
    };

    switch (op) {
    case 0xA0: // Finish channel
        finish_channel(t, voice_bit);
        break;
    case 0xA1: { // Load instrument
        const uint8_t instrument = next_byte(t);
        if (t.flags & FLAG_OVERLAY_VOICE) {
            p.overlay_voices &= ~(1u << t.overlay_voice);
            t.flags &= ~uint32_t(FLAG_OVERLAY_VOICE);
        }
        change_instrument_pitch(instrument);
        if (t.flags & FLAG_ALTERNATE_VOICE) {
            const InstrumentAttr &i = _instruments[instrument];
            t.instrument = instrument;
            t.spu.addr = i.addr;
            t.spu.loop_addr = i.loop_addr;
            t.spu.attack_rate = i.adsr_attack_rate;
            t.spu.decay_rate = i.adsr_decay_rate;
            t.spu.sustain_level = i.adsr_sustain_level;
            t.spu.sustain_rate = i.adsr_sustain_rate;
            t.spu.attack_mode = i.adsr_attack_mode;
            t.spu.update |= UPDATE_ALL_BUT_RELEASE;
            t.spu.sustain_mode = i.adsr_sustain_mode;
        } else {
            set_instrument(t, instrument);
        }
        break;
    }
    case 0xA2: { // Overwrite next note length
        const uint8_t length = next_byte(t);
        t.forced_length = 0;
        t.length = uint16_t(length | (length << 8));
        t.previous_delta_time = length;
        break;
    }
    case 0xA3: // Channel master volume
        t.master_volume = next_byte(t);
        t.spu.update |= UPDATE_VOLUME;
        break;
    case 0xA4: // Pitch bend slide
        t.pitch_bend_slide_length = length_arg(next_byte(t));
        t.pitch_bend_slide_amount = int8_t(next_byte(t));
        break;
    case 0xA5: // Set octave
        t.octave = next_byte(t);
        break;
    case 0xA6: // Increase octave
        t.octave = (t.octave + 1) & 0xF;
        break;
    case 0xA7: // Decrease octave
        t.octave = (t.octave + 0xFFFF) & 0xF;
        break;
    case 0xA8: // Channel volume
        t.volume = int32_t(uint32_t(int32_t(int8_t(next_byte(t)))) << 23);
        t.volume_slide_length = 0;
        t.spu.update |= UPDATE_VOLUME;
        break;
    case 0xA9: { // Channel volume slide
        t.volume_slide_length = length_arg(next_byte(t));
        const int32_t target = int32_t(uint32_t(int32_t(int8_t(next_byte(t)))) << 23);
        t.volume = int32_t(uint32_t(t.volume) & 0xFFFF0000);
        t.volume_slope = int32_t(uint32_t(target) - uint32_t(t.volume)) / t.volume_slide_length;
        break;
    }
    case 0xAA: // Channel pan
        t.pan = uint16_t(next_byte(t) << 8);
        t.pan_slide_length = 0;
        t.spu.update |= UPDATE_VOLUME;
        break;
    case 0xAB: { // Channel pan slide
        t.pan_slide_length = length_arg(next_byte(t));
        t.pan &= 0xFF00;
        const int32_t target = int32_t(next_byte(t)) << 8;
        t.pan_slope = int16_t((target - int32_t(t.pan)) / t.pan_slide_length);
        break;
    }
    case 0xAC: { // Noise clock frequency
        const uint8_t clock = next_byte(t);
        if (clock & 0xC0) {
            p.noise_clock = (p.noise_clock + (clock & 0x3F)) & 0x3F;
        } else {
            p.noise_clock = clock;
        }
        p.spucnt |= 0x10;
        break;
    }
    case 0xAD: // ADSR attack rate
        t.spu.attack_rate = next_byte(t);
        t.spu.update |= UPDATE_ATTACK_RATE | UPDATE_ATTACK_MODE;
        if (Track *o = overlay_track()) {
            o->spu.attack_rate = t.spu.attack_rate;
        }
        break;
    case 0xAE: // ADSR decay rate
        t.spu.decay_rate = next_byte(t);
        t.spu.update |= UPDATE_DECAY_RATE;
        if (Track *o = overlay_track()) {
            o->spu.decay_rate = t.spu.decay_rate;
        }
        break;
    case 0xAF: // ADSR sustain level
        t.spu.sustain_level = next_byte(t);
        t.spu.update |= UPDATE_SUSTAIN_LEVEL;
        if (Track *o = overlay_track()) {
            o->spu.sustain_level = t.spu.sustain_level;
        }
        break;
    case 0xB0: // ADSR decay rate and sustain level
        execute_opcode(0xAE, t, voice_bit);
        execute_opcode(0xAF, t, voice_bit);
        break;
    case 0xB1: // ADSR sustain rate
        t.spu.sustain_rate = next_byte(t);
        t.spu.update |= UPDATE_SUSTAIN_RATE | UPDATE_SUSTAIN_MODE;
        if (Track *o = overlay_track()) {
            o->spu.sustain_rate = t.spu.sustain_rate;
        }
        break;
    case 0xB2: // ADSR release rate
        t.spu.release_rate = next_byte(t);
        t.spu.update |= UPDATE_RELEASE_RATE | UPDATE_RELEASE_MODE;
        if (Track *o = overlay_track()) {
            o->spu.release_rate = t.spu.release_rate;
        }
        break;
    case 0xB3: { // ADSR reset (from the instrument)
        const InstrumentAttr &i = _instruments[t.instrument];
        t.spu.attack_rate = i.adsr_attack_rate;
        t.spu.decay_rate = i.adsr_decay_rate;
        t.spu.sustain_level = i.adsr_sustain_level;
        t.spu.sustain_rate = i.adsr_sustain_rate;
        t.spu.release_rate = i.adsr_release_rate;
        t.spu.attack_mode = i.adsr_attack_mode;
        t.spu.sustain_mode = i.adsr_sustain_mode;
        t.spu.release_mode = i.adsr_release_mode;
        t.spu.update |= 0xFF00;
        if (Track *o = overlay_track()) {
            o->spu.attack_rate = t.spu.attack_rate;
            o->spu.decay_rate = t.spu.decay_rate;
            o->spu.sustain_level = t.spu.sustain_level;
            o->spu.sustain_rate = t.spu.sustain_rate;
            o->spu.release_rate = t.spu.release_rate;
            o->spu.attack_mode = t.spu.attack_mode;
            o->spu.sustain_mode = t.spu.sustain_mode;
            o->spu.release_mode = t.spu.release_mode;
        }
        break;
    }
    case 0xB4: { // Vibrato (pitch LFO of the channel)
        t.flags |= FLAG_VIBRATO;
        t.vibrato_delay = next_byte(t);
        t.vibrato_rate = length_arg(next_byte(t));
        t.vibrato_form = next_byte(t);
        {
            // Only the low half of the pitch here
            const int32_t depth = (t.vibrato_depth & 0x7F00) >> 8;
            const int32_t pitch = int32_t(t.pitch & 0xFFFF);
            t.vibrato_max_amplitude = uint16_t(
                    mul(depth, (t.vibrato_depth & 0x8000) ? pitch : (pitch * 15) >> 8) >> 7);
        }
        t.vibrato_delay_counter = t.vibrato_delay;
        t.vibrato_rate_counter = 1;
        t.vibrato_lfo = LFO_WAVEFORM_STARTS[t.vibrato_form & 0xF];
        break;
    }
    case 0xB5: // Vibrato depth
        t.vibrato_depth = uint16_t(next_byte(t) << 8);
        vibrato_max_amplitude();
        break;
    case 0xB6: // Vibrato off
        t.vibrato_amplitude = 0;
        t.flags &= ~uint32_t(FLAG_VIBRATO);
        t.spu.update |= UPDATE_PITCH;
        break;
    case 0xB7: // ADSR attack mode
        t.spu.attack_mode = next_byte(t);
        t.spu.update |= UPDATE_ATTACK_MODE;
        if (Track *o = overlay_track()) {
            o->spu.attack_mode = t.spu.attack_mode;
        }
        break;
    case 0xB8: { // Tremolo (volume LFO of the channel)
        t.flags |= FLAG_TREMOLO;
        t.tremolo_delay = next_byte(t);
        t.tremolo_rate = length_arg(next_byte(t));
        t.tremolo_form = next_byte(t);
        t.tremolo_delay_counter = t.tremolo_delay;
        t.tremolo_rate_counter = 1;
        t.tremolo_lfo = LFO_WAVEFORM_STARTS[t.tremolo_form & 0xF];
        break;
    }
    case 0xB9: // Tremolo depth
        t.tremolo_depth = uint16_t(next_byte(t) << 8);
        break;
    case 0xBA: // Tremolo off
        t.tremolo_amplitude = 0;
        t.flags &= ~uint32_t(FLAG_TREMOLO);
        t.spu.update |= UPDATE_VOLUME;
        break;
    case 0xBB: // ADSR sustain mode
        t.spu.sustain_mode = next_byte(t);
        t.spu.update |= UPDATE_SUSTAIN_MODE;
        if (Track *o = overlay_track()) {
            o->spu.sustain_mode = t.spu.sustain_mode;
        }
        break;
    case 0xBC: // Pan LFO
        t.flags |= FLAG_PAN_LFO;
        t.pan_lfo_rate = length_arg(next_byte(t));
        t.pan_lfo_form = next_byte(t);
        t.pan_lfo_rate_counter = 1;
        t.pan_lfo = LFO_WAVEFORM_STARTS[t.pan_lfo_form & 0xF];
        break;
    case 0xBD: // Pan LFO depth
        t.pan_lfo_depth = uint16_t(next_byte(t) << 7);
        break;
    case 0xBE: // Pan LFO off
        t.pan_lfo_amplitude = 0;
        t.flags &= ~uint32_t(FLAG_PAN_LFO);
        t.spu.update |= UPDATE_VOLUME;
        break;
    case 0xBF: // ADSR release mode
        t.spu.release_mode = next_byte(t);
        t.spu.update |= UPDATE_RELEASE_MODE;
        if (Track *o = overlay_track()) {
            o->spu.release_mode = t.spu.release_mode;
        }
        break;
    case 0xC0: // Transpose (absolute)
        t.transpose = int8_t(next_byte(t));
        break;
    case 0xC1: // Transpose (relative)
        t.transpose = int16_t(t.transpose + int8_t(next_byte(t)));
        break;
    case 0xC2: // Reverb on
        p.reverb_voices |= voice_bit;
        update_reverb_voices();
        break;
    case 0xC3: // Reverb off
        p.reverb_voices &= ~voice_bit;
        update_reverb_voices();
        break;
    case 0xC4: // Noise on
        p.noise_voices |= voice_bit;
        p.spucnt |= 0x10;
        update_noise_voices();
        break;
    case 0xC5: // Noise off
        p.noise_voices &= ~voice_bit;
        p.spucnt |= 0x10;
        update_noise_voices();
        t.noise_toggle_counter = 0;
        break;
    case 0xC6: // Frequency modulation (pitch LFO by the previous voice) on
        p.pitch_lfo_voices |= voice_bit;
        update_pitch_lfo_voices();
        break;
    case 0xC7: // Frequency modulation off
        p.pitch_lfo_voices &= ~voice_bit;
        update_pitch_lfo_voices();
        t.pitch_lfo_toggle_counter = 0;
        break;
    case 0xC8: // Loop point
        t.loop_layer = (t.loop_layer + 1) & 3;
        t.loop_addrs[t.loop_layer] = t.addr;
        t.loop_counts[t.loop_layer] = 0;
        break;
    case 0xC9: { // Return to loop point up to N times
        const uint16_t count = length_arg(next_byte(t));
        if (++t.loop_counts[t.loop_layer & 3] == count) {
            t.loop_layer = (t.loop_layer + 0xFFFF) & 3;
        } else {
            t.addr = t.loop_addrs[t.loop_layer & 3];
        }
        break;
    }
    case 0xCA: // Return to loop point
        ++t.loop_counts[t.loop_layer & 3];
        t.addr = t.loop_addrs[t.loop_layer & 3];
        break;
    case 0xCB: // Reset sound effects
        t.flags &= ~uint32_t(0x37);
        execute_opcode(0xC5, t, voice_bit);
        execute_opcode(0xC7, t, voice_bit);
        execute_opcode(0xC3, t, voice_bit);
        t.legato_flags &= 0xFFFA;
        break;
    case 0xCC: // Legato on
        t.legato_flags = 1;
        break;
    case 0xCD: // Legato off (the look ahead of the previous note did it)
    case 0xD1: // Full length notes off (idem)
        break;
    case 0xCE: { // Noise on, toggled after N ticks
        const uint8_t ticks = next_byte(t);
        t.noise_toggle_counter = ticks ? uint16_t(ticks + 1) : 0x101;
        execute_opcode(0xC4, t, voice_bit);
        break;
    }
    case 0xCF: { // Toggle noise after N ticks
        const uint8_t ticks = next_byte(t);
        t.noise_toggle_counter = ticks ? uint16_t(ticks + 1) : 0x101;
        break;
    }
    case 0xD0: // Full length notes on
        t.legato_flags = 4;
        break;
    case 0xD2: { // Frequency modulation on, toggled after N ticks
        const uint8_t ticks = next_byte(t);
        t.pitch_lfo_toggle_counter = ticks ? uint16_t(ticks + 1) : 0x101;
        execute_opcode(0xC6, t, voice_bit);
        break;
    }
    case 0xD3: { // Toggle frequency modulation after N ticks
        const uint8_t ticks = next_byte(t);
        t.pitch_lfo_toggle_counter = ticks ? uint16_t(ticks + 1) : 0x101;
        break;
    }
    case 0xD4: // Playback rate side chain on
        t.flags |= FLAG_PLAYBACK_RATE_SIDE_CHAIN;
        break;
    case 0xD5: // Playback rate side chain off
        t.flags &= ~uint32_t(FLAG_PLAYBACK_RATE_SIDE_CHAIN);
        break;
    case 0xD6: // Pitch-volume side chain on
        t.flags |= FLAG_PITCH_VOLUME_SIDE_CHAIN;
        break;
    case 0xD7: // Pitch-volume side chain off
        t.flags &= ~uint32_t(FLAG_PITCH_VOLUME_SIDE_CHAIN);
        break;
    case 0xD8: // Fine tuning (absolute)
        t.tuning = int8_t(next_byte(t));
        break;
    case 0xD9: // Fine tuning (relative)
        t.tuning = int16_t(t.tuning + int8_t(next_byte(t)));
        break;
    case 0xDA: // Portamento on
        t.portamento_speed = length_arg(next_byte(t));
        t.previous_transpose = 0;
        t.previous_note = 0;
        t.legato_flags = 1;
        break;
    case 0xDB: // Portamento off
        t.portamento_speed = 0;
        break;
    case 0xDC: { // Fix note length (relative to the previous one)
        const int8_t delta = int8_t(next_byte(t));
        uint16_t length = 0;
        if (delta != 0) {
            length = uint16_t(delta + t.previous_delta_time);
            if (int16_t(length) <= 0) {
                length = 1;
            } else if (int16_t(length) >= 256) {
                length = 0xFF;
            }
        }
        t.forced_length = length;
        break;
    }
    case 0xDD: { // Vibrato depth slide
        t.vibrato_depth_slide_length = length_arg(next_byte(t));
        const int32_t target = int32_t(next_byte(t)) << 8;
        t.vibrato_depth_slope = int16_t((target - t.vibrato_depth) / t.vibrato_depth_slide_length);
        break;
    }
    case 0xDE: { // Tremolo depth slide
        t.tremolo_depth_slide_length = length_arg(next_byte(t));
        const int32_t target = int32_t(next_byte(t)) << 8;
        t.tremolo_depth_slope = int16_t((target - t.tremolo_depth) / t.tremolo_depth_slide_length);
        break;
    }
    case 0xDF: { // Pan LFO depth slide
        t.pan_lfo_depth_slide_length = length_arg(next_byte(t));
        const int32_t target = int32_t(next_byte(t)) << 7;
        t.pan_lfo_depth_slope = int16_t((target - t.pan_lfo_depth) / t.pan_lfo_depth_slide_length);
        break;
    }
    case 0xE8: { // Tempo
        const uint32_t low = next_byte(t);
        p.tempo = (low << 16) | (uint32_t(next_byte(t)) << 24);
        p.tempo_slide_length = 0;
        break;
    }
    case 0xE9: { // Tempo slide
        p.tempo_slide_length = length_arg(next_byte(t));
        const uint32_t low = next_byte(t);
        const uint32_t target = (low << 16) | (uint32_t(next_byte(t)) << 24);
        p.tempo &= 0xFFFF0000;
        p.tempo_slope = int32_t(target - p.tempo) / p.tempo_slide_length;
        break;
    }
    case 0xEA: { // Reverb depth
        const uint32_t low = next_byte(t);
        p.reverb_depth = int32_t((low << 16) | (uint32_t(next_byte(t)) << 24));
        p.reverb_depth_slide_length = 0;
        p.spucnt |= SPUCNT_REVERB;
        break;
    }
    case 0xEB: { // Reverb depth slide
        p.reverb_depth_slide_length = length_arg(next_byte(t));
        const uint32_t low = next_byte(t);
        const uint32_t target = (low << 16) | (uint32_t(next_byte(t)) << 24);
        p.reverb_depth = int32_t(uint32_t(p.reverb_depth) & 0xFFFF0000);
        p.reverb_depth_slope =
                int32_t(target - uint32_t(p.reverb_depth)) / p.reverb_depth_slide_length;
        break;
    }
    case 0xEC: { // Drum mode on
        const int16_t offset = read_s16();
        t.flags |= FLAG_DRUM_MODE;
        t.drum_addr = t.addr + uint32_t(int32_t(offset));
        break;
    }
    case 0xED: // Drum mode off
        t.flags &= ~uint32_t(FLAG_DRUM_MODE);
        break;
    case 0xEE: { // Jump
        const int16_t offset = read_s16();
        t.addr += uint32_t(int32_t(offset));
        break;
    }
    case 0xEF: { // Jump if the condition (set by the game) is reached
        const uint8_t condition = next_byte(t);
        if (p.condition != 0 && p.condition >= condition) {
            const int16_t offset = read_s16();
            t.addr += uint32_t(int32_t(offset));
            p.condition_ack = condition;
        } else {
            t.addr += 2;
        }
        break;
    }
    case 0xF0: // Jump on the Nth repeat
    case 0xF1: { // Break the loop on the Nth repeat
        const uint16_t count = length_arg(next_byte(t));
        const int16_t offset = read_s16();
        if (t.loop_counts[t.loop_layer & 3] + 1u == count) {
            t.addr += uint32_t(int32_t(offset));
            if (op == 0xF1) {
                t.loop_layer = (t.loop_layer + 0xFFFF) & 3;
            }
        }
        break;
    }
    case 0xF2: { // Load instrument without its attack (sample replaced by silence)
        const uint8_t instrument = next_byte(t);
        const InstrumentAttr &i = _instruments[instrument];
        change_instrument_pitch(instrument);
        t.instrument = instrument;
        t.spu.addr = EMPTY_ADPCM_ADDR;
        t.spu.loop_addr = i.loop_addr;
        t.spu.attack_rate = i.adsr_attack_rate;
        t.spu.decay_rate = i.adsr_decay_rate;
        t.spu.sustain_level = i.adsr_sustain_level;
        t.spu.sustain_rate = i.adsr_sustain_rate;
        t.spu.attack_mode = i.adsr_attack_mode;
        t.spu.sustain_mode = i.adsr_sustain_mode;
        if (t.flags & FLAG_ALTERNATE_VOICE) {
            t.spu.update |= UPDATE_ALL_BUT_RELEASE;
        } else {
            t.spu.release_rate = i.adsr_release_rate;
            t.spu.update |= UPDATE_INSTRUMENT;
            t.spu.release_mode = i.adsr_release_mode;
        }
        break;
    }
    case 0xF3: // Pause (for the game)
        break;
    case 0xF4: { // Overlay voice on (a second voice, with a second instrument)
        uint32_t voice = 0, bit = 1;
        if (!(t.flags & FLAG_OVERLAY_VOICE)) {
            const uint32_t used = p.active_voices | p.overlay_voices | p.alternate_voices;
            while (used & bit) {
                bit <<= 1;
                ++voice;
                if (!(bit & ALL_VOICES)) {
                    break;
                }
            }
        } else {
            voice = t.overlay_voice;
            bit = 1u << voice;
        }
        if (!(bit & ALL_VOICES)) {
            // No voice available (the arguments are not read)
            break;
        }
        p.overlay_voices |= bit;
        t.overlay_voice = voice;
        t.flags |= FLAG_OVERLAY_VOICE;
        const uint8_t first = next_byte(t);
        const uint8_t second = next_byte(t);
        set_instrument(t, first);
        set_instrument(_tracks[voice], second);
        break;
    }
    case 0xF5: // Overlay voice off
        if (t.flags & FLAG_OVERLAY_VOICE) {
            t.flags &= ~uint32_t(FLAG_OVERLAY_VOICE);
            p.overlay_voices &= ~(1u << t.overlay_voice);
        }
        break;
    case 0xF6: // Overlay balance
        t.overlay_balance = uint16_t(next_byte(t) << 8);
        t.overlay_balance_slide_length = 0;
        if (t.flags & FLAG_OVERLAY_VOICE) {
            t.spu.update |= UPDATE_VOLUME;
        }
        break;
    case 0xF7: { // Overlay balance slide
        t.overlay_balance_slide_length = length_arg(next_byte(t));
        t.overlay_balance &= 0xFF00;
        const int32_t target = int32_t(next_byte(t)) << 8;
        t.overlay_balance_slope =
                int16_t((target - int16_t(t.overlay_balance)) / t.overlay_balance_slide_length);
        break;
    }
    case 0xF8: { // Alternate voice on (a second voice for odd notes)
        t.spu.release_rate = next_byte(t);
        if (t.flags & FLAG_ALTERNATE_VOICE) {
            break;
        }
        const uint32_t used = p.active_voices | p.overlay_voices | p.alternate_voices;
        uint32_t voice = 0, bit = 1;
        while ((used & bit) && (bit & ALL_VOICES)) {
            bit <<= 1;
            ++voice;
        }
        if (bit & ALL_VOICES) {
            p.alternate_voices |= bit;
            t.alternate_voice = voice;
            t.flags |= FLAG_ALTERNATE_VOICE;
        }
        break;
    }
    case 0xF9: // Alternate voice off
        p.alternate_voices &= ~(1u << t.alternate_voice);
        t.flags &= ~uint32_t(FLAG_ALTERNATE_VOICE);
        t.spu.update |= UPDATE_RELEASE_RATE | UPDATE_RELEASE_MODE;
        t.spu.release_rate = _instruments[t.instrument].adsr_release_rate;
        break;
    case 0xFD: // Time signature
        p.ticks_per_beat = next_byte(t);
        p.tick = 0;
        p.beat = 0;
        p.beats_per_measure = next_byte(t);
        break;
    case 0xFE: { // Measure number
        const uint8_t low = next_byte(t);
        p.measure = uint16_t(low | (next_byte(t) << 8));
        break;
    }
    default: // 0xE0 to 0xE7, 0xFA to 0xFC, 0xFF: finish the channel
        finish_channel(t, voice_bit);
        break;
    }
}

} // namespace ff7
