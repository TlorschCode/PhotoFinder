#pragma once
#include <array>
#include <cstdint>

using uint8 = uint8_t;
using uint16 = uint16_t;
using uint32 = uint32_t;
using uint64 = uint64_t;

using Hash = std::array<char, 16>;
using Blob = std::array<uint8_t, 768>;
