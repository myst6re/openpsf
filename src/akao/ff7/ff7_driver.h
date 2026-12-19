#pragma once

#include "akao_common.h"
#include "akao_driver.h"
#include "libspu.h"

#include <array>
#include <cstdint>
#include <vector>

namespace ff7 {

constexpr int MAX_INSTRUMENTS = 256;
using akao::VOICE_COUNT;

// One entry of INSTR.DAT (64 bytes), as in the driver's table at 0x80075F28
struct InstrumentAttr
{
    uint32_t addr; // 0x00: start of the sample (SPU RAM address)
    uint32_t loop_addr; // 0x04: loop start (SPU RAM address)
    uint8_t adsr_attack_rate; // 0x08
    uint8_t adsr_decay_rate; // 0x09
    uint8_t adsr_sustain_level; // 0x0A
    uint8_t adsr_sustain_rate; // 0x0B
    uint8_t adsr_release_rate; // 0x0C
    uint8_t adsr_attack_mode; // 0x0D
    uint8_t adsr_sustain_mode; // 0x0E
    uint8_t adsr_release_mode; // 0x0F
    uint32_t pitch[12]; // 0x10: pitch of each semitone of the reference octave
};
static_assert(sizeof(InstrumentAttr) == 64, "INSTR.DAT entries are 64 bytes");

// Bits of SpuVoiceAttr::update: the registers to write at the next timer
// interrupt
enum UpdateFlags : uint32_t {
    UPDATE_VOLUME_LEFT = 0x1,
    UPDATE_VOLUME_RIGHT = 0x2,
    UPDATE_VOLUME = 0x3,
    UPDATE_PITCH = 0x10,
    UPDATE_START_ADDR = 0x80,
    UPDATE_ATTACK_MODE = 0x100,
    UPDATE_SUSTAIN_MODE = 0x200,
    UPDATE_RELEASE_MODE = 0x400,
    UPDATE_ATTACK_RATE = 0x800,
    UPDATE_DECAY_RATE = 0x1000,
    UPDATE_SUSTAIN_RATE = 0x2000,
    UPDATE_RELEASE_RATE = 0x4000,
    UPDATE_SUSTAIN_LEVEL = 0x8000,
    UPDATE_LOOP_ADDR = 0x10000,
    UPDATE_ALL_BUT_RELEASE = 0x1BB80, // Instrument changed (alternate voice: keeps its release)
    UPDATE_INSTRUMENT = 0x1FF80, // Instrument changed
};

// Bits of Track::flags (effects of the channel)
enum TrackFlags : uint32_t {
    FLAG_VIBRATO = 0x1,
    FLAG_TREMOLO = 0x2,
    FLAG_PAN_LFO = 0x4,
    FLAG_DRUM_MODE = 0x8,
    FLAG_PLAYBACK_RATE_SIDE_CHAIN = 0x10, // Pitch of the previous channel
    FLAG_PITCH_VOLUME_SIDE_CHAIN = 0x20, // Volume from the pitch of the previous channel
    FLAG_OVERLAY_VOICE = 0x100,
    FLAG_ALTERNATE_VOICE = 0x200,
    FLAG_ALTERNATE_VOICE_ACTIVE = 0x400, // Odd notes play on the alternate voice
};

// What the driver writes to one SPU voice (at 0xDC in each channel)
struct SpuVoiceAttr
{
    uint32_t voice; // 0x00
    uint32_t update; // 0x04: UpdateFlags
    uint32_t addr; // 0x08: start of the sample
    uint32_t loop_addr; // 0x0C
    uint32_t attack_mode; // 0x10: libspu modes (SPU_VOICE_LINEARIncN...)
    uint32_t sustain_mode; // 0x14
    uint32_t release_mode; // 0x18
    uint16_t pitch; // 0x1C
    uint16_t attack_rate; // 0x1E
    uint16_t decay_rate; // 0x20
    uint16_t sustain_level; // 0x22
    uint16_t sustain_rate; // 0x24
    uint16_t release_rate; // 0x26
    int16_t volume_left; // 0x28
    int16_t volume_right; // 0x2A
};

// One channel of the sequence (0x108 bytes in the game, at 0x80096608).
// Positions in the sequence are offsets in Driver::_sequence, positions in
// the LFO waveforms are indexes in LFO_WAVEFORMS.
struct Track
{
    uint32_t addr; // 0x00: read position
    uint32_t loop_addrs[4]; // 0x04: start of each nested loop
    uint32_t drum_addr; // 0x14: drum kit (5 bytes per key)
    uint32_t vibrato_lfo; // 0x18
    uint32_t tremolo_lfo; // 0x1C
    uint32_t pan_lfo; // 0x20
    uint32_t overlay_voice; // 0x24
    uint32_t alternate_voice; // 0x28
    uint32_t master_volume; // 0x2C
    uint32_t pitch; // 0x30: pitch of the note
    int32_t pitch_bend; // 0x34: 16.16 (portamento, pitch bend slide)
    uint32_t flags; // 0x38: TrackFlags
    int32_t volume; // 0x44: 16.16, the high half is used
    int32_t volume_slope; // 0x48
    int32_t pitch_bend_slope; // 0x4C
    uint16_t length; // 0x56: ticks before the next note (low byte), before the key off (high byte)
    uint16_t instrument; // 0x58
    uint16_t volume_slide_length; // 0x5C
    uint16_t overlay_balance_slide_length; // 0x5E
    uint16_t pan; // 0x60: 8.8
    uint16_t pan_slide_length; // 0x62
    uint16_t pitch_bend_slide_counter; // 0x64
    uint16_t octave; // 0x66
    uint16_t pitch_bend_slide_length; // 0x68
    uint16_t previous_note; // 0x6A
    uint16_t portamento_speed; // 0x6C
    uint16_t legato_flags; // 0x6E: 1: legato, 2: legato for the current note, 4: full length notes
    uint16_t vibrato_delay; // 0x72
    uint16_t vibrato_delay_counter; // 0x74
    uint16_t vibrato_rate; // 0x76
    uint16_t vibrato_rate_counter; // 0x78
    uint16_t vibrato_form; // 0x7A
    uint16_t vibrato_max_amplitude; // 0x7C
    uint16_t vibrato_depth; // 0x7E: 8.8
    uint16_t vibrato_depth_slide_length; // 0x80
    int16_t vibrato_depth_slope; // 0x82
    uint16_t tremolo_delay; // 0x86
    uint16_t tremolo_delay_counter; // 0x88
    uint16_t tremolo_rate; // 0x8A
    uint16_t tremolo_rate_counter; // 0x8C
    uint16_t tremolo_form; // 0x8E
    uint16_t tremolo_depth; // 0x90: 8.8
    uint16_t tremolo_depth_slide_length; // 0x92
    int16_t tremolo_depth_slope; // 0x94
    uint16_t pan_lfo_rate; // 0x98
    uint16_t pan_lfo_rate_counter; // 0x9A
    uint16_t pan_lfo_form; // 0x9C
    uint16_t pan_lfo_depth; // 0x9E: 9.7
    uint16_t pan_lfo_depth_slide_length; // 0xA0
    int16_t pan_lfo_depth_slope; // 0xA2
    uint16_t noise_toggle_counter; // 0xA4
    uint16_t pitch_lfo_toggle_counter; // 0xA6
    uint16_t loop_layer; // 0xB8
    uint16_t loop_counts[4]; // 0xBA
    uint16_t previous_delta_time; // 0xC2
    uint16_t forced_length; // 0xC4
    uint16_t overlay_balance; // 0xC6: 8.8
    int16_t overlay_balance_slope; // 0xC8
    int16_t pan_slope; // 0xCA
    int16_t transpose; // 0xCC
    int16_t tuning; // 0xCE
    uint16_t note; // 0xD0
    int16_t pitch_bend_slide_amount; // 0xD2: in semitones
    int16_t previous_transpose; // 0xD4
    int16_t vibrato_amplitude; // 0xD6: pitch modulation (vibrato)
    int16_t tremolo_amplitude; // 0xD8: volume modulation (tremolo)
    int16_t pan_lfo_amplitude; // 0xDA: pan modulation
    SpuVoiceAttr spu; // 0xDC

    int16_t volume_high() const noexcept { return int16_t(uint32_t(volume) >> 16); }
    int16_t pitch_bend_high() const noexcept { return int16_t(uint32_t(pitch_bend) >> 16); }
};

// A message of the game for a Fade, handled at the end of the next interrupt
struct FadeMessage
{
    bool pending;
    int8_t value;
    uint16_t steps; // 0: at once
};

// The music player (0x8009A104)
struct Player
{
    uint32_t active_voices; // 0x04: channels being read
    uint32_t key_on_voices; // 0x08: voices to key on at the next interrupt
    uint32_t keyed_voices; // 0x0C: voices playing a note
    uint32_t key_off_voices; // 0x10: voices to key off at the end of the interrupt
    uint32_t tempo; // 0x18: 16.16, the high half is added to time_counter
    int32_t tempo_slope; // 0x1C
    uint32_t time_counter; // 0x20: a tick at each 0x10000
    uint32_t overlay_voices; // 0x24
    uint32_t alternate_voices; // 0x28
    uint32_t noise_voices; // 0x2C
    uint32_t reverb_voices; // 0x30
    uint32_t pitch_lfo_voices; // 0x34
    uint32_t spucnt; // 0x38: 0x10: noise clock to write, 0x80: reverb depth to write
    uint32_t reverb_type; // 0x3C
    int32_t reverb_depth; // 0x40: 16.16
    int32_t reverb_depth_slope; // 0x44
    uint16_t tempo_slide_length; // 0x48
    uint16_t condition_ack; // 0x4C: last condition matched (opcode 0xEF)
    uint16_t condition; // 0x4E: set by the game (opcode 0xEF)
    uint16_t reverb_depth_slide_length; // 0x50
    uint16_t noise_clock; // 0x52
    uint16_t beats_per_measure; // 0x56
    uint16_t beat; // 0x58
    uint16_t ticks_per_beat; // 0x5A
    uint16_t tick; // 0x5C
    uint16_t measure; // 0x5E
};

// The sound driver of Final Fantasy VII (PlayStation), music player only
class Driver : public AkaoDriverBase
{
public:
    bool load(const AkaoSong &song, SpuBus &spu, std::string &error) override;
    void start(SpuBus &spu) override;
    void timer_interrupt() override;
    uint32_t timer_period() const noexcept override { return TIMER_PERIOD; }
    bool is_playing() const noexcept override { return _player.active_voices != 0; }
    bool set_tempo(int8_t value, uint32_t transition_steps) override;
    int8_t tempo() const noexcept override { return int8_t(_tempo_scale.scale()); }
    bool set_pitch(int8_t value, uint32_t transition_steps) override;
    int8_t pitch() const noexcept override { return int8_t(_pitch_scale.scale()); }
    bool set_track_mask(uint32_t mask) override;
    bool set_muted_tracks(uint32_t mask) override;
    uint32_t song_tracks() const noexcept override
    {
        return _sequence.size() >= 4 ? akao::read_u32(_sequence.data()) & akao::ALL_VOICES : 0;
    }
    // The transitions advance every 4 timer interrupts
    uint32_t transition_step_period() const noexcept override { return TIMER_PERIOD * 4; }

    // RCnt2, every 0x43D1 * 8 CPU cycles
    static constexpr uint32_t TIMER_PERIOD = 0x43D1 * 8;

private:
    SpuBus *_spu = nullptr;
    std::array<InstrumentAttr, MAX_INSTRUMENTS> _instruments = {};
    // Song data after its header (channel mask, channel offsets, channels),
    // followed by a finish opcode
    std::vector<uint8_t> _sequence;
    uint16_t _reverb_type = 0;

    uint32_t _muted_voices = 0; // 0x80062FD8: voices at volume 0, those of the two masks below
    uint32_t _mask_muted_voices = 0; // Not in the track mask
    uint32_t _live_muted_voices = 0; // Muted tracks
    Player _player = {};
    std::array<Track, VOICE_COUNT> _tracks = {};

    // Globals of the driver
    akao::Fade _pitch_scale = {}; // 0x80062FE4, slope 0x80062F28, length 0x80062F40
    akao::Fade _tempo_scale = {}; // 0x80062FE8, slope 0x80062F30, length 0x80062F48
    uint16_t _transition_counter = 0; // 0x80062E0A
    bool _pending_play = false; // Message 0x10 (play music) posted
    FadeMessage _tempo_message = {}; // set_music_tempo, set_music_tempo_trans
    FadeMessage _pitch_message = {}; // set_music_pitch, set_music_pitch_trans

    // libspu state
    akao::LibSpu _libspu;
    uint32_t _noise_bits = 0, _reverb_bits = 0, _pitch_lfo_bits = 0;
    std::array<uint16_t, VOICE_COUNT> _adsr1 = {}, _adsr2 = {};

    uint8_t byte(uint32_t pos) const noexcept;
    uint8_t next_byte(Track &track) noexcept;

    // libspu
    void spu_set_voice_bits(bool on, uint32_t voices, uint32_t reg) noexcept;
    void spu_write_voice(uint32_t voice, const SpuVoiceAttr &attr, uint32_t &update) noexcept;

    // Driver
    void set_reverb_mode(uint16_t type) noexcept;
    void load_tracks() noexcept;
    void main() noexcept;
    void transitions() noexcept;
    void dsp_main() noexcept;
    void dsp_on_tick(Track &track, uint32_t voice_bit) noexcept;
    void dsp_overlay_voice(Track &track) noexcept;
    void calculate_volume_and_pitch(Track &track, uint32_t voice) noexcept;
    void key_off_voices() noexcept;
    uint32_t voices_bits(uint32_t voices) const noexcept;
    void update_noise_voices() noexcept;
    void update_reverb_voices() noexcept;
    void update_pitch_lfo_voices() noexcept;
    void dispatch_voice(Track &track, uint32_t voice_bit) noexcept;
    uint8_t read_next_note(Track &track) noexcept;
    void set_instrument(Track &track, uint8_t instrument) noexcept;
    uint32_t instrument_pitch(uint16_t instrument, uint32_t note) const noexcept;
    void execute_opcode(uint8_t opcode, Track &track, uint32_t voice_bit) noexcept;
    void finish_channel(Track &track, uint32_t voice_bit) noexcept;
};

} // namespace ff7
