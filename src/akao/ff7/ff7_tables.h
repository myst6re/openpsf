#pragma once

#include <cstdint>

namespace ff7 {

extern const int16_t VOLUME_TABLE_LR[512];
extern const uint16_t DELTA_TIME_TABLE[11];
extern const uint8_t OPCODE_LENGTHS[0x60];
constexpr uint32_t LFO_WAVEFORMS_SIZE = 708;
extern const int16_t LFO_WAVEFORMS[LFO_WAVEFORMS_SIZE];
extern const uint16_t LFO_WAVEFORM_STARTS[16];

} // namespace ff7
