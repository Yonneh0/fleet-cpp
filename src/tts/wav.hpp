// wav.hpp — the byte shape the TTS criterion speaks: one RIFF/WAVE file, one
// fmt chunk, one data chunk, 16-bit LE PCM mono. Floats clamp into int16 the
// way every sane recorder does; silence stays silence. Header-only so the suite
// and any later door or daemon pin the same bytes.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace fleet::tts {

inline void push_u16(std::vector<uint8_t>& v, uint16_t x) {
  v.push_back(static_cast<uint8_t>(x & 0xFF));
  v.push_back(static_cast<uint8_t>((x >> 8) & 0xFF));
}

inline void push_u32(std::vector<uint8_t>& v, uint32_t x) {
  for (int i = 0; i < 4; ++i)
    v.push_back(static_cast<uint8_t>((x >> (8 * i)) & 0xFF));
}

inline void push_tag(std::vector<uint8_t>& v, const char tag[4]) {
  for (int i = 0; i < 4; ++i)
    v.push_back(static_cast<uint8_t>(tag[i]));
}

// The whole container in one call: RIFF size is 36 + data, fmt is the canonical
// 16-byte PCM block, data is the clamped int16 payload.
inline std::vector<uint8_t> wav_bytes(const float* samples, int32_t n, int32_t rate) {
  std::vector<uint8_t> v;
  const uint32_t data = static_cast<uint32_t>(n) * 2u;
  v.reserve(44 + data);
  push_tag(v, "RIFF");
  push_u32(v, 36u + data);
  push_tag(v, "WAVE");
  push_tag(v, "fmt ");
  push_u32(v, 16);
  push_u16(v, 1); // PCM
  push_u16(v, 1); // mono
  push_u32(v, static_cast<uint32_t>(rate));
  push_u32(v, static_cast<uint32_t>(rate) * 2u); // byte rate
  push_u16(v, 2);                                // block align
  push_u16(v, 16);                               // bits
  push_tag(v, "data");
  push_u32(v, data);
  for (int32_t i = 0; i < n; ++i) {
    float s = samples[i];
    if (s > 1.0f)
      s = 1.0f;
    if (s < -1.0f)
      s = -1.0f;
    const int32_t q = static_cast<int32_t>(std::lrintf(s * 32767.0f));
    push_u16(v, static_cast<uint16_t>(static_cast<int16_t>(q)));
  }
  return v;
}

} // namespace fleet::tts