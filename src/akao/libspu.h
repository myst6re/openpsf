#pragma once

// The part of libspu (PlayStation library) used by the sound drivers, on the SpuBus

#include "spu_bus.h"

#include <cstdint>

namespace akao {

constexpr uint32_t VOICE_COUNT = 24;
constexpr uint32_t ALL_VOICES = 0xFFFFFF;

// SPU registers (offsets from 0x1F801C00)
constexpr uint32_t REG_MAIN_VOLUME_LEFT = 0x180;
constexpr uint32_t REG_MAIN_VOLUME_RIGHT = 0x182;
constexpr uint32_t REG_REVERB_VOLUME_LEFT = 0x184;
constexpr uint32_t REG_REVERB_VOLUME_RIGHT = 0x186;
constexpr uint32_t REG_KEY_ON = 0x188;
constexpr uint32_t REG_KEY_OFF = 0x18C;
constexpr uint32_t REG_PITCH_LFO = 0x190;
constexpr uint32_t REG_NOISE = 0x194;
constexpr uint32_t REG_REVERB = 0x198;
constexpr uint32_t REG_REVERB_WORK_AREA = 0x1A2;
constexpr uint32_t REG_SPUCNT = 0x1AA;
constexpr uint32_t REG_CD_VOLUME_LEFT = 0x1B0;
constexpr uint32_t REG_CD_VOLUME_RIGHT = 0x1B2;
constexpr uint32_t REG_EXTERN_VOLUME_LEFT = 0x1B4;
constexpr uint32_t REG_EXTERN_VOLUME_RIGHT = 0x1B6;
constexpr uint32_t REG_REVERB_PARAMS = 0x1C0;
constexpr uint16_t SPUCNT_REVERB = 0x80;

extern const uint16_t REVERB_PRESETS[10][32];
extern const uint16_t REVERB_WORK_AREA_STARTS[10];

class LibSpu
{
public:
    /*
     * SpuInit, with the key off only: written with its key on at the same sample, it would leave
     * the voices on in HE (for FF7, playing a silent block; for FF8, seen as busy)
     */
    void init(SpuBus &spu) noexcept;
    // SpuSetKey, and the other pairs of voice mask registers
    void write_mask(uint32_t reg, uint32_t voices) noexcept;
    // SpuSetReverbModeParam (depth to zero, preset, work area cleared), reverb on. type < 10.
    void set_reverb_mode(uint16_t type) noexcept;
    // SpuSetReverbDepth
    void set_reverb_depth(uint16_t depth) noexcept;
    // SpuSetNoiseClock
    void set_noise_clock(uint16_t clock) noexcept;
    // CD audio on (SpuSetCommonAttr)
    void enable_cd_audio() noexcept;

    SpuBus *bus() const noexcept { return _spu; }
    uint16_t reverb_mode() const noexcept { return _reverb_mode; }

private:
    SpuBus *_spu = nullptr;
    uint16_t _spucnt = 0;
    uint16_t _reverb_mode = 0;
};

} // namespace akao
