#pragma once

// The PS1 SPU of Highly Experimental, driven through its registers as the
// game's sound driver does (writes to 0x1F801C00-0x1F801DFF and transfers).

#include <cstdint>
#include <cstdio>
#include <vector>

class SpuBus
{
public:
    SpuBus();
    SpuBus(const SpuBus &) = delete;
    SpuBus &operator=(const SpuBus &) = delete;

    // Clears the registers and the 512 KiB of SPU RAM
    void reset() noexcept;
    // What SpuInit() of the PlayStation library leaves in SPU RAM: the
    // 16-byte silent looping block at 0x1000
    void init_psyq_spu();
    // Register at 0x1F801C00 + offset (offset 0x000 to 0x1FE)
    void write(uint32_t offset, uint16_t value) noexcept;
    uint16_t read(uint32_t offset) noexcept;
    // Transfer to SPU RAM, as the driver's DMA: whole blocks of 64 bytes,
    // the end of the last block filled with zeros
    void upload(uint32_t spu_addr, const uint8_t *data, size_t size);
    void download(uint32_t spu_addr, uint8_t *out, size_t size);
    // Stereo 16-bit samples at 44100 Hz, half scale (as Highly Experimental)
    void render(int16_t *buffer, uint32_t samples) noexcept;
    void enable_reverb(bool enable) noexcept;
    // Debug: logs the register writes ("<sample> W <address> <value>"), as
    // the logging build of Highly Experimental used for comparisons
    void set_log(FILE *log) noexcept { _log = log; }

private:
    std::vector<uint8_t> _state;
    FILE *_log = nullptr;
    uint64_t _time = 0;
    void *state() noexcept { return _state.data(); }
};
