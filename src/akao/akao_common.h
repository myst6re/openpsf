#pragma once

// Helpers shared by the sound drivers

#include <cstddef>
#include <cstdint>

namespace akao {

inline uint32_t read_u32(const uint8_t *p) noexcept
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

// Low 32 bits of a signed product (mflo)
inline int32_t mul(int32_t a, int32_t b) noexcept
{
    return int32_t(uint32_t(int64_t(a) * int64_t(b)));
}

// Length argument of an opcode (0: 256)
inline uint16_t length_arg(uint8_t value) noexcept
{
    return value == 0 ? 0x100 : value;
}

// Tempo or pitch scale: 1 to 127 up to almost twice, 128 to 255 down to half
inline int32_t apply_scale(int32_t value, uint32_t scale) noexcept
{
    if (scale == 0) {
        return value;
    }
    return scale < 128 ? value + (mul(value, int32_t(scale)) >> 7)
                       : mul(value, int32_t(scale)) >> 8;
}

// Value of an LFO waveform; a 0, 0, offset entry loops
template<size_t N>
int16_t lfo_value(const int16_t (&waveforms)[N], uint32_t &pos, bool advance) noexcept
{
    uint32_t p = pos;
    if (waveforms[p] == 0 && waveforms[p + 1] == 0) {
        p += uint32_t(int32_t(waveforms[p + 2]));
    }
    const int16_t value = waveforms[p];
    if (advance) {
        pos = p + 1;
    }
    return value;
}

// Tempo or pitch scale of the game, with its transition (a step every 4 timer interrupts)
struct Fade
{
    int32_t value; // 8.16, the low byte of the integer part is used
    int32_t slope;
    uint16_t length; // Steps remaining

    uint8_t scale() const noexcept { return uint8_t(uint32_t(value) >> 16); }

    // To a scale, over steps (0: at once)
    void start(int8_t target_scale, uint16_t steps) noexcept
    {
        const int32_t target = int32_t(uint32_t(int32_t(target_scale)) << 16);
        length = steps;
        if (steps == 0) {
            value = target;
        } else {
            slope = int32_t(uint32_t(target) - uint32_t(value)) / int32_t(steps);
        }
    }
};

// A transition step of the tempo and the pitch, true when the pitch scale changes
inline bool step_scales(Fade &tempo, Fade &pitch) noexcept
{
    if (tempo.length != 0) {
        --tempo.length;
        tempo.value += tempo.slope;
    }
    if (pitch.length == 0) {
        return false;
    }
    --pitch.length;
    const int32_t value = pitch.value + pitch.slope;
    const bool changed = (uint32_t(value) & 0xFF0000) != (uint32_t(pitch.value) & 0xFF0000);
    pitch.value = value;
    return changed;
}

} // namespace akao
