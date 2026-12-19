#pragma once

#include "akao_container.h"
#include "spu_bus.h"

#include <memory>
#include <string>

// Sound driver of a game: reads the song and writes the SPU registers, as the game does
class AkaoDriverBase
{
public:
    virtual ~AkaoDriverBase() = default;
    // Loads the instruments (to SPU RAM) and the sequence of a song
    virtual bool load(const AkaoSong &song, SpuBus &spu, std::string &error) = 0;
    // Initializes the driver and the SPU, starts the song at the next timer interrupt
    virtual void start(SpuBus &spu) { (void)spu; }
    // What the driver does at each interrupt of its timer
    virtual void timer_interrupt() { }
    // Timer period in CPU cycles (768 per sample), 0 when the driver cannot play
    virtual uint32_t timer_period() const noexcept { return 0; }
    // False once the song is finished (all its channels)
    virtual bool is_playing() const noexcept { return false; }
    // See OpenAkao::set_tempo, over transition_steps (0: at once), false when not supported
    virtual bool set_tempo(int8_t value, uint32_t transition_steps)
    {
        (void)value;
        (void)transition_steps;
        return false;
    }
    virtual int8_t tempo() const noexcept { return 0; }
    // Pitch change, idem (see OpenAkao::set_pitch)
    virtual bool set_pitch(int8_t value, uint32_t transition_steps)
    {
        (void)value;
        (void)transition_steps;
        return false;
    }
    virtual int8_t pitch() const noexcept { return 0; }
    // See OpenAkao::set_track_mask, from the next start, false when not supported
    virtual bool set_track_mask(uint32_t mask)
    {
        (void)mask;
        return false;
    }
    // Tracks at volume 0 (bit N: track N), at once, false when not supported
    virtual bool set_muted_tracks(uint32_t mask)
    {
        (void)mask;
        return false;
    }
    // See OpenAkao::set_skip_measure, from the next start, false when not supported
    virtual bool set_skip_measure(uint16_t measure)
    {
        (void)measure;
        return false;
    }
    // Tracks of the loaded song (bit N: track N)
    virtual uint32_t song_tracks() const noexcept { return 0; }
    // Duration of a transition step, in CPU cycles (0: no transitions)
    virtual uint32_t transition_step_period() const noexcept { return 0; }
};

std::unique_ptr<AkaoDriverBase> akao_create_driver(AkaoDriver driver);
