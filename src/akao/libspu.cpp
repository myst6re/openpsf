#include "libspu.h"

#include <vector>

namespace akao {

void LibSpu::init(SpuBus &spu) noexcept
{
    _spu = &spu;
    _spucnt = 0xC000;
    _reverb_mode = 0;
    spu.write(REG_REVERB_VOLUME_RIGHT, 0);
    spu.write(REG_REVERB_VOLUME_LEFT, 0);
    spu.write(REG_MAIN_VOLUME_RIGHT, 0);
    spu.write(REG_MAIN_VOLUME_LEFT, 0);
    spu.write(REG_CD_VOLUME_LEFT, 0);
    spu.write(REG_CD_VOLUME_RIGHT, 0);
    spu.write(REG_EXTERN_VOLUME_LEFT, 0);
    spu.write(REG_EXTERN_VOLUME_RIGHT, 0);
    spu.write(REG_REVERB_WORK_AREA, 0xFFFE);
    spu.write(REG_SPUCNT, _spucnt);
    for (uint32_t v = 0; v < VOICE_COUNT; ++v) {
        const uint32_t base = v * 0x10;
        spu.write(base + 0x0, 0);
        spu.write(base + 0x2, 0);
        spu.write(base + 0x4, 0x3FFF);
        spu.write(base + 0x6, 0x1000 >> 3);
        spu.write(base + 0x8, 0);
        spu.write(base + 0xA, 0);
    }
    write_mask(REG_KEY_OFF, ALL_VOICES);
}

void LibSpu::write_mask(uint32_t reg, uint32_t voices) noexcept
{
    _spu->write(reg, uint16_t(voices));
    _spu->write(reg + 2, uint16_t(voices >> 16));
}

void LibSpu::set_reverb_mode(uint16_t type) noexcept
{
    _reverb_mode = type;
    // SpuSetReverb(SPU_OFF)
    _spucnt &= ~SPUCNT_REVERB;
    _spu->write(REG_SPUCNT, _spucnt);
    _spu->write(REG_REVERB_VOLUME_LEFT, 0);
    _spu->write(REG_REVERB_VOLUME_RIGHT, 0);
    for (uint32_t i = 0; i < 32; ++i) {
        _spu->write(REG_REVERB_PARAMS + i * 2, REVERB_PRESETS[type][i]);
    }
    const uint32_t start = uint32_t(REVERB_WORK_AREA_STARTS[type]) << 3;
    const std::vector<uint8_t> zeros(0x80000 - start, 0);
    _spu->upload(start, zeros.data(), zeros.size());
    _spu->write(REG_REVERB_WORK_AREA, REVERB_WORK_AREA_STARTS[type]);
    // SpuSetReverb(SPU_ON)
    _spucnt |= SPUCNT_REVERB;
    _spu->write(REG_SPUCNT, _spucnt);
}

void LibSpu::set_reverb_depth(uint16_t depth) noexcept
{
    _spu->write(REG_REVERB_VOLUME_LEFT, depth);
    _spu->write(REG_REVERB_VOLUME_RIGHT, depth);
}

void LibSpu::set_noise_clock(uint16_t clock) noexcept
{
    _spucnt = uint16_t((_spucnt & 0xC0FF) | (clock << 8));
    _spu->write(REG_SPUCNT, _spucnt);
}

void LibSpu::enable_cd_audio() noexcept
{
    _spucnt |= 0x1;
    _spu->write(REG_SPUCNT, _spucnt);
}

} // namespace akao
