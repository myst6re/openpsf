#pragma once

#include <cstdint>

namespace ff8 {

extern const uint16_t DELTA_TIME_TABLE[11];
extern const uint8_t OPCODE_LENGTHS[0x60];
extern const uint8_t FE_OPCODE_LENGTHS[0x20];
extern const uint32_t SEMITONE_PITCHES[12];
extern const int16_t PAN_VOLUMES[256];
constexpr uint32_t LFO_WAVEFORMS_SIZE = 1026;
extern const int16_t LFO_WAVEFORMS[LFO_WAVEFORMS_SIZE];
extern const uint16_t LFO_WAVEFORM_STARTS[16];

} // namespace ff8
