#include "spu_bus.h"

#include <cstring>

extern "C" {
#include <highly_experimental/spu.h>
#include <highly_experimental/spucore.h>
}

constexpr uint32_t SPU_BASE = 0x1F801C00;
constexpr uint32_t REG_TRANSFER_ADDR = 0x1A6;

SpuBus::SpuBus()
{
    // Static tables only, identical for every instance (thread-safe initialization)
    static const bool spu_library_initialized = [] {
        spucore_init();
        spu_init();
        return true;
    }();
    (void)spu_library_initialized;
    _state.resize(spu_get_state_size(1));
    reset();
}

void SpuBus::reset() noexcept
{
    spu_clear_state(state(), 1);
    _time = 0;
}

void SpuBus::init_psyq_spu()
{
    static const uint8_t silent_block[16] = { 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07,
                                              0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07 };
    write(REG_TRANSFER_ADDR, 0x1000 >> 3);
    for (size_t i = 0; i < sizeof(silent_block); i += 2) {
        write(0x1A8, uint16_t(silent_block[i] | (silent_block[i + 1] << 8)));
    }
}

void SpuBus::write(uint32_t offset, uint16_t value) noexcept
{
    if (_log != nullptr) {
        fprintf(_log, "%llu W %08X %04X\n", static_cast<unsigned long long>(_time),
                unsigned(SPU_BASE + (offset & 0x1FE)), unsigned(value));
    }
    spu_sh(state(), SPU_BASE + (offset & 0x1FE), value);
}

uint16_t SpuBus::read(uint32_t offset) noexcept
{
    return spu_lh(state(), SPU_BASE + (offset & 0x1FE));
}

void SpuBus::upload(uint32_t spu_addr, const uint8_t *data, size_t size)
{
    std::vector<uint8_t> block((size + 63) & ~size_t(63), 0);
    if (size > 0) {
        memcpy(block.data(), data, size);
    }
    write(REG_TRANSFER_ADDR, uint16_t(spu_addr >> 3));
    spu_dma(state(), 0, block.data(), 0, 0xFFFFFFFF, uint32_t(block.size()), 1);
}

void SpuBus::download(uint32_t spu_addr, uint8_t *out, size_t size)
{
    std::vector<uint8_t> block((size + 3) & ~size_t(3), 0);
    write(REG_TRANSFER_ADDR, uint16_t(spu_addr >> 3));
    spu_dma(state(), 0, block.data(), 0, 0xFFFFFFFF, uint32_t(block.size()), 0);
    memcpy(out, block.data(), size);
}

void SpuBus::render(int16_t *buffer, uint32_t samples) noexcept
{
    spu_render(state(), buffer, samples);
    _time += samples;
}

void SpuBus::enable_reverb(bool enable) noexcept
{
    spu_enable_reverb(state(), enable ? 1 : 0);
}
