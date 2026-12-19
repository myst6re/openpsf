#pragma once

#include "akao_common.h"
#include "akao_driver.h"
#include "libspu.h"

#include <array>
#include <cstdint>
#include <vector>

namespace ff8 {

constexpr int MAX_INSTRUMENTS = 256;
using akao::VOICE_COUNT;
constexpr int TRACK_COUNT = 32;

// Instrument (0x80073E68), with SPU RAM addresses
struct InstrumentAttr
{
    uint32_t addr; // 0x0: start of the sample (SPU RAM address)
    uint32_t loop_addr; // 0x4: loop start (SPU RAM address)
    int16_t fine_tune; // 0x8
    int16_t root_key; // 0xA: 0x3C = C4
    uint16_t adsr1; // 0xC: SPU ADSR registers, as written
    uint16_t adsr2; // 0xE
};
static_assert(sizeof(InstrumentAttr) == 16, "FF8 instrument entries are 16 bytes");

// What the driver writes to the registers of a voice (track + 0xF4)
struct SpuVoiceAttr
{
    uint32_t voice; // 0xF4: SPU voice of the track, 24: none
    uint32_t update; // 0xF8: registers to write (UPDATE_*)
    uint32_t addr; // 0xFC
    uint32_t loop_addr; // 0x100
    uint16_t pitch; // 0x104
    uint16_t adsr1; // 0x106
    uint16_t adsr2; // 0x108
    uint16_t volume_scale; // 0x10A: 0: none, else volume * scale / 128
    int16_t volume_left; // 0x10C
    int16_t volume_right; // 0x10E
};

// Bits of Track::flags
enum TrackFlags : uint32_t {
    FLAG_VIBRATO = 0x1,
    FLAG_TREMOLO = 0x2,
    FLAG_PAN_LFO = 0x4,
    FLAG_DRUM_MODE = 0x8,
    FLAG_PITCH_SIDE_CHAIN = 0x10, // Pitch from the voice of the previous channel
    FLAG_VOLUME_SIDE_CHAIN = 0x20, // Volume from the pitch of the previous channel
    FLAG_FULL_LENGTH = 0x40, // The notes are not shortened by 2 ticks
    FLAG_KEY_SPLIT = 0x1000,
    FLAG_LOOP_ENDS_CHANNEL = 0x200000, // Opcode 0xCA finishes the channel
    FLAG_ATTACK_RATE = 0x1000000, // Set by the channel, kept by the key split and the drums
    FLAG_SUSTAIN_RATE = 0x8000000, // Idem
    FLAG_RELEASE_RATE = 0x10000000 // Idem
};

// Bits of SpuVoiceAttr::update
enum UpdateFlags : uint32_t {
    UPDATE_VOLUME = 0x3,
    UPDATE_PITCH = 0x10,
    UPDATE_ADDR = 0x80,
    UPDATE_ADSR1 = 0x9900,
    UPDATE_ADSR2 = 0x6600,
    UPDATE_LOOP_ADDR = 0x10000
};

// Channel of the song (0x80070D60, 272 bytes each), game offsets
struct Track
{
    uint32_t addr; // 0x00: position in the sequence
    uint32_t loop_addr[4]; // 0x04
    uint32_t key_split_addr; // 0x14: regions of the key split (opcode 0xFE 0x14)
    uint32_t vibrato_pos; // 0x18: in LFO_WAVEFORMS
    uint32_t tremolo_pos; // 0x1C
    uint32_t pan_lfo_pos; // 0x20
    uint32_t pitch; // 0x28: pitch of the note
    int32_t pitch_slide; // 0x2C: 16.16, portamento
    uint32_t flags; // 0x30
    uint32_t volume; // 0x44: 16.16 (0x3FFF0000 at most)
    int32_t volume_slope; // 0x48
    int32_t pitch_slide_slope; // 0x4C
    int32_t tuning_delta; // 0x50: pitch added for the fine tuning
    uint32_t note_volume; // 0x58: volume set at each note (opcode 0xFE 0x19)
    int32_t note_volume_slope; // 0x5C
    uint16_t delta_time_counter; // 0x62: ticks before the next note
    uint16_t gate_time_counter; // 0x64: ticks before the key off
    uint8_t instrument; // 0x66
    uint16_t loop_counter[4]; // 0x70
    uint16_t channel_volume; // 0x80: 8.8
    uint16_t channel_volume_slide_length; // 0x82
    uint16_t volume_slide_length; // 0x86
    uint16_t note_volume_slide_length; // 0x88
    uint16_t pan; // 0x8C: 8.8, 0x80 = center
    uint16_t pan_slide_length; // 0x8E
    uint16_t pitch_slide_length; // 0x90
    uint16_t octave; // 0x92
    uint16_t portamento_length; // 0x94: opcode 0xA4
    uint16_t previous_key; // 0x96
    uint16_t auto_portamento_length; // 0x98: opcode 0xDA
    uint16_t legato; // 0x9A: 1: legato (next note), 2: legato (this note)
    uint16_t vibrato_delay; // 0x9E
    uint16_t vibrato_delay_counter; // 0xA0
    uint16_t vibrato_rate; // 0xA2
    uint16_t vibrato_rate_counter; // 0xA4
    uint16_t vibrato_form; // 0xA6
    uint16_t vibrato_amplitude; // 0xA8
    uint16_t vibrato_depth; // 0xAA: 0x8000: relative to the pitch
    uint16_t vibrato_depth_slide_length; // 0xAC
    uint16_t vibrato_depth_slope; // 0xAE
    uint16_t tremolo_delay; // 0xB2
    uint16_t tremolo_delay_counter; // 0xB4
    uint16_t tremolo_rate; // 0xB6
    uint16_t tremolo_rate_counter; // 0xB8
    uint16_t tremolo_form; // 0xBA
    uint16_t tremolo_depth; // 0xBC
    uint16_t tremolo_depth_slide_length; // 0xBE
    uint16_t tremolo_depth_slope; // 0xC0
    uint16_t pan_lfo_rate; // 0xC4
    uint16_t pan_lfo_rate_counter; // 0xC6
    uint16_t pan_lfo_form; // 0xC8
    uint16_t pan_lfo_depth; // 0xCA
    uint16_t pan_lfo_depth_slide_length; // 0xCC
    uint16_t pan_lfo_depth_slope; // 0xCE
    uint16_t noise_toggle_counter; // 0xD0
    uint16_t pitch_lfo_toggle_counter; // 0xD2
    uint16_t loop_layer; // 0xD4
    uint16_t previous_delta_time; // 0xD6
    int16_t forced_length; // 0xD8
    uint16_t channel_volume_slope; // 0xDA
    uint16_t pan_slope; // 0xE2
    int16_t transpose; // 0xE4
    int16_t tuning; // 0xE6
    int16_t key; // 0xE8: last key, without transposition
    int16_t portamento_semitones; // 0xEA
    int16_t previous_transpose; // 0xEC
    int16_t vibrato_value; // 0xEE
    int16_t tremolo_value; // 0xF0
    int16_t pan_lfo_value; // 0xF2
    SpuVoiceAttr spu; // 0xF4
};

// The music player (0x80073D70)
struct Player
{
    uint32_t flags; // 0x00: 0x400: instruments 0x40-0x7F moved to 0x60-0x9F
    uint32_t active_tracks; // 0x04: channels being read
    uint32_t priority_tracks; // 0x08: keep their voices (header + 0x24)
    uint32_t fixed_voice_tracks; // 0x0C: channel N on voice N (header + 0x28)
    uint32_t key_on_tracks; // 0x10: to key on at the next interrupt
    uint32_t keyed_tracks; // 0x14: playing a note
    uint32_t key_off_tracks; // 0x18: to key off at the next interrupt
    uint32_t tempo; // 0x20: 16.16, the high half is added to time_counter
    int32_t tempo_slope; // 0x24
    uint32_t time_counter; // 0x28: a tick at each 0x10000
    uint32_t key_split_table; // 0x30: position in the sequence, 0: none
    uint32_t drum_table; // 0x34: idem
    uint32_t noise_tracks; // 0x3C
    uint32_t reverb_tracks; // 0x40
    uint32_t pitch_lfo_tracks; // 0x44
    int32_t reverb_depth; // 0x48: depth << 12
    int32_t reverb_depth_slope; // 0x4C
    uint16_t reverb_depth_slide_length; // 0x5A
    uint16_t tempo_slide_length; // 0x5C
    uint16_t condition; // 0x60: set by the game (opcode 0xFE 0x07)
    uint16_t noise_clock; // 0x62
    uint16_t beats_per_measure; // 0x64
    uint16_t beat; // 0x66
    uint16_t ticks_per_beat; // 0x68
    uint16_t tick; // 0x6A
    uint16_t measure; // 0x6C
};

// The sound driver of Final Fantasy VIII (PlayStation), music player only
class Driver : public AkaoDriverBase
{
public:
    bool load(const AkaoSong &song, SpuBus &spu, std::string &error) override;
    void start(SpuBus &spu) override;
    void timer_interrupt() override;
    uint32_t timer_period() const noexcept override { return TIMER_PERIOD; }
    bool is_playing() const noexcept override { return _player.active_tracks != 0; }
    bool set_tempo(int8_t value, uint32_t transition_steps) override;
    int8_t tempo() const noexcept override { return int8_t(_tempo_scale.scale()); }
    bool set_pitch(int8_t value, uint32_t transition_steps) override;
    int8_t pitch() const noexcept override { return int8_t(_pitch_scale.scale()); }
    bool set_track_mask(uint32_t mask) override
    {
        _track_mask = mask;
        return true;
    }
    bool set_muted_tracks(uint32_t mask) override;
    bool set_skip_measure(uint16_t measure) override
    {
        _skip_measure = measure;
        return true;
    }
    uint32_t song_tracks() const noexcept override
    {
        return _sequence.size() >= 0x24 ? akao::read_u32(&_sequence[0x20]) : 0;
    }
    // The transitions advance every 4 timer interrupts
    uint32_t transition_step_period() const noexcept override { return TIMER_PERIOD * 4; }

    // RCnt2, every 17640 * 8 CPU cycles (240 Hz)
    static constexpr uint32_t TIMER_PERIOD = 17640 * 8;

private:
    SpuBus *_spu = nullptr;
    std::array<InstrumentAttr, MAX_INSTRUMENTS> _instruments = {};
    // The sequence from its AKAO header, followed by finish opcodes
    std::vector<uint8_t> _sequence;
    uint32_t _finish_addr = 0;
    uint32_t _track_mask = 0; // 0: all the tracks
    uint16_t _skip_measure = 0; // Of the message 0x12 (musicskip), 0: none
    uint32_t _skip_measures = 0; // 0x80074EB0: measures still to skip
    uint32_t _muted_tracks = 0; // At volume 0

    Player _player = {};
    std::array<Track, TRACK_COUNT> _tracks = {};

    // Globals of the driver
    uint32_t _spu_flags = 0; // 0x80077290: SPU_FLAG_*
    uint32_t _key_off_voices = 0; // 0x80075034: voices to key off at the next interrupt
    std::array<int16_t, VOICE_COUNT> _voice_envelopes = {}; // 0x80073CB4 (stride 8), 0x7FFF: in use
    akao::Fade _pitch_scale = {}; // 0x80077280, slope 0x80073DE8, length 0x80073E60
    akao::Fade _tempo_scale = {}; // 0x80077284, slope 0x80073DEC, length 0x80073E62
    uint16_t _interrupt_counter = 0; // 0x800516A4

    akao::LibSpu _libspu;

    uint8_t byte(uint32_t pos) const noexcept;
    uint8_t next_byte(Track &track) noexcept;
    int16_t next_s16(Track &track) noexcept;

    // libspu
    void write_volume(uint32_t base, const SpuVoiceAttr &attr) noexcept;
    void spu_write_voice(uint32_t voice, SpuVoiceAttr &attr) noexcept;
    void spu_update_voice(uint32_t voice, SpuVoiceAttr &attr) noexcept;

    // Driver
    void play() noexcept;
    void load_tracks(uint32_t mask) noexcept;
    void sequence() noexcept;
    void sequence_tick() noexcept;
    void transitions() noexcept;
    void key_off() noexcept;
    void dsp_main() noexcept;
    void refresh_voice_envelopes() noexcept;
    void release_voice(uint32_t voice) noexcept;
    uint32_t steal_voice() noexcept;
    void dsp_voices(uint32_t tracks, uint32_t fixed_tracks, uint32_t &key_on_voices) noexcept;
    uint32_t tracks_voices(uint32_t tracks) const noexcept;
    void calculate_volume_and_pitch(uint32_t index) noexcept;
    void dsp_on_tick(Track &track, uint32_t track_bit) noexcept;
    void dispatch(Track &track, uint32_t track_bit) noexcept;
    uint32_t next_note_kind(Track &track) noexcept;
    void key_split(Track &track, uint32_t key) noexcept;
    uint32_t drum_note(Track &track, uint32_t track_bit, uint32_t key) noexcept;
    uint32_t instrument_pitch(uint8_t instrument, int32_t key, int16_t tuning,
                              int32_t &tuning_delta) const noexcept;
    uint8_t instrument_index(uint8_t instrument) const noexcept;
    void set_instrument(Track &track, uint8_t instrument, uint32_t addr) noexcept;
    void set_region(Track &track, uint8_t instrument, uint32_t adsr) noexcept;
    void execute_opcode(uint32_t opcode, Track &track, uint32_t track_bit) noexcept;
    void execute_fe_opcode(uint32_t opcode, Track &track, uint32_t track_bit) noexcept;
    void finish_channel(Track &track, uint32_t track_bit) noexcept;
};

} // namespace ff8
