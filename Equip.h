#pragma once
#include "Wire.h"
#include "ProfileInventory.h"

struct EquipEntry { uint32_t item; uint16_t dict; uint8_t from, to; uint32_t count, x; };

static bool ParseEquip45(const uint8_t* buf, int len, std::vector<EquipEntry>& out){
    if(len < 11 || buf[5]!=0x00) return false;
    R r(buf+6, len-6);
    uint32_t profile = r.u32();
    uint8_t n = r.u8();
    if(n > 32) return false;
    for(int k=0;k<n;k++){
        if(r.left() < 16) return false;
        EquipEntry e;
        e.item=r.u32(); e.dict=r.u16(); e.from=r.u8(); e.to=r.u8();
        e.count=r.u32(); e.x=r.u32();
        out.push_back(e);
    }
    return true;
}

// применяем ВСЕ entry по порядку; to==100 → снять, иначе → надеть в to
static void ApplyEquip45(ProfileBuilder& prof, ProfileInventory& inv,
                         const std::vector<EquipEntry>& es)
{
    for(const auto& e: es){
        if(e.to == 100){
            if(e.from < 23) prof.UnequipSlot(e.from);
        } else if(e.to < 23){
            uint16_t dict = e.dict ? e.dict : inv.GetDictByInst(e.item);
            if(dict) prof.EquipItem(dict, e.to, e.item);
        }
    }
}