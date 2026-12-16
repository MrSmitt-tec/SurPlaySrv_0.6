
#pragma once
#include <vector>
#include <cstdint>

namespace fac {

// 96: bit f-1 = фракция f открыта; 0x0F = все четыре
inline std::vector<uint8_t> mask_96() { return std::vector<uint8_t>{0x0F}; }

// 8E: u8 n, n×{u32 faction, u32 unlocked, u32 points}, u8 active, u8 k
// active = 0 -> магазин пуст; запись фракции 0 — нули (как build.rs)
inline std::vector<uint8_t> factions_8e(uint8_t active, uint32_t points = 0) {
    std::vector<uint8_t> b;
    auto u8  = [&](uint8_t v){ b.push_back(v); };
    auto u32 = [&](uint32_t v){ for (int i=0;i<4;i++) b.push_back((v>>(8*i))&0xFF); };
    u8(7);
    u32(0); u32(0); u32(0);                       // фракция 0
    for (uint32_t f = 1; f <= 6; ++f) { u32(f); u32(10); u32(points); }
    u8(active);
    u8(0);                                        // battle: нет
    return b;
}

// 92 = тело 8E + u8 quests flag
inline std::vector<uint8_t> factions_92(uint8_t active, uint32_t points = 0) {
    auto b = factions_8e(active, points);
    b.push_back(1);
    return b;
}

} // namespace fac