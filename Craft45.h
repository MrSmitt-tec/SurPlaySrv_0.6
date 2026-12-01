#pragma once
#include <vector>
#include <cstdint>
#include <unordered_map>
#include "ProfileInventory.h"
#include "ModifierGenerator.h"

// pair = (grade<<16)|group  (как у тебя в id_mod_*)
static inline uint16_t PGroup(uint32_t p){ return p & 0xFFFF; }
static inline uint16_t PGrade(uint32_t p){ return (p>>16)&0xFFFF; }

struct CraftOffer { std::vector<uint32_t> rows; uint32_t old=0; bool gold=false; };
static std::unordered_map<uint32_t, CraftOffer> g_craftOffer;  // для 07/08
static std::unordered_map<uint32_t, CraftOffer> g_rerollOffer; // для 05/06

// ---- билдеры ответов (возвращают payload для Send83, начиная с sub-байта 0x45) ----
static std::vector<uint8_t> R_Craft(uint8_t result, uint32_t item, const std::vector<uint32_t>& offer){
    std::vector<uint8_t> p{0x45,0x07,result};
    auto u32=[&](uint32_t v){for(int i=0;i<4;i++)p.push_back((v>>(8*i))&0xFF);};
    auto u16=[&](uint16_t v){p.push_back(v&0xFF);p.push_back((v>>8)&0xFF);};
    u32(item);
    if(result!=0 && result!=2){          // как в skhid: не только ==1
        u32((uint32_t)offer.size());     // ← u32 count!
        for(uint32_t m:offer){ u16(PGroup(m)); u16(PGrade(m)); }
    }
    return p;
}
static std::vector<uint8_t> R_CraftDone(uint32_t item, uint32_t oldp, uint32_t newp){
    std::vector<uint8_t> p{0x45,0x08};
    auto u32=[&](uint32_t v){for(int i=0;i<4;i++)p.push_back((v>>(8*i))&0xFF);};
    auto u16=[&](uint16_t v){p.push_back(v&0xFF);p.push_back((v>>8)&0xFF);};
    u32(item); u16(PGroup(oldp)); u16(PGrade(oldp)); u16(PGroup(newp)); u16(PGrade(newp));
    return p;
}
static std::vector<uint8_t> R_Reroll(uint32_t item, const std::vector<uint32_t>& rows){
    std::vector<uint8_t> p{0x45,0x05};
    auto u32=[&](uint32_t v){for(int i=0;i<4;i++)p.push_back((v>>(8*i))&0xFF);};
    auto u16=[&](uint16_t v){p.push_back(v&0xFF);p.push_back((v>>8)&0xFF);};
    u32(item); for(int i=0;i<3;i++){uint32_t m=rows[i%rows.size()];u16(PGroup(m));u16(PGrade(m));}
    return p;
}
static std::vector<uint8_t> R_RerollDone(uint32_t item, uint32_t oldp, uint32_t newp){
    std::vector<uint8_t> p{0x45,0x06};
    auto u32=[&](uint32_t v){for(int i=0;i<4;i++)p.push_back((v>>(8*i))&0xFF);};
    auto u16=[&](uint16_t v){p.push_back(v&0xFF);p.push_back((v>>8)&0xFF);};
    u32(item); u16(PGroup(oldp)); u16(PGrade(oldp)); u16(PGroup(newp)); u16(PGrade(newp));
    return p;
}