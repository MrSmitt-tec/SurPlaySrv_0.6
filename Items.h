#pragma once
#include "Wire.h"
#include "ProfileInventory.h"
#include <unordered_map>
#include <algorithm>

// attachments[slot] == 0  →  «default снят» (skhid DEFAULT_REMOVED)
static const uint32_t MOD_DEFAULT = 0xFFFFFFFF;

// порядок родителей раньше детей (без таблицы record_order — эвристика)
static int SlotOrder(const std::string& s){
    static const char* order[] = {
        "pistolgrip","forend","m24x15_muzzle","mag","buttstock","barrel",
        "charging_handle","scope_dovetail","fire_point","body_aim","aim"
    };
    for(int k=0;k<11;k++) if(s==order[k]) return k;
    return 100;
}

struct ItemCtx {
    const std::vector<ProfileItem>& all;
    const std::unordered_map<uint16_t,std::vector<SlotMod>>& defaults;
    std::unordered_map<uint32_t,const ProfileItem*> installedOn;

    ItemCtx(const std::vector<ProfileItem>& a,
            const std::unordered_map<uint16_t,std::vector<SlotMod>>& d): all(a), defaults(d) {
        for(const auto& w: all)
            for(const auto& att: w.attachments)
                if(att.second) installedOn[att.second] = &w;
    }
    const ProfileItem* find(uint32_t inst) const {
        for(const auto& it: all) if(it.id_inst==inst) return &it;
        return nullptr;
    }
};

static std::vector<uint32_t> ItemMods(const ProfileItem& p){
    std::vector<uint32_t> m;
    if((p.id_rar & 0xFFFF)==0x0138 && p.id_rar) m.push_back(p.id_rar);
    if(p.id_mod_1) m.push_back(p.id_mod_1);
    if(p.id_mod_2) m.push_back(p.id_mod_2);
    if(p.id_mod_3) m.push_back(p.id_mod_3);
    if(m.size()>8) m.resize(8);
    return m;
}

static bool IsModule(uint16_t dict, const std::unordered_map<uint16_t,uint8_t>& types){
    auto it = types.find(dict);
    return it!=types.end() && it->second>=41 && it->second<=53;
}

// ЕДИНСТВЕННАЯ запись предмета: 89, 87, 83 45 0F, ответы магазина
static void WriteItemRecord(W& w, const ProfileItem& p, const ItemCtx& ctx, bool module){
    uint32_t attached = 0; uint16_t bound = 0;
    if(module){
        auto io = ctx.installedOn.find(p.id_inst);
        if(io!=ctx.installedOn.end()) attached = io->second->id_inst;
        bound = p.id_owner;                       // dict привязки
    }
    bool stack = (p.id_qty!=0 && p.id_qty!=MOD_DEFAULT);
    uint32_t value = stack ? p.id_qty : (uint32_t)p.id_dict;

    w.u32(p.id_inst).u32(attached).u16(bound).u16(p.id_dict).u32(value);

    auto mods = ItemMods(p);
    w.u8((uint8_t)mods.size());
    for(uint32_t m: mods) w.mod(m);
    w.u8(0);                                      // n2
    w.u8(0);                                      // n3 decals

    if(module){ w.u8(0); return; }                // у модуля нет своих модулей

    // n4: установленные + default в пустых слотах
    struct Elem { uint16_t dict; uint32_t uid; std::string slot; std::vector<uint32_t> mods; };
    std::vector<Elem> es;
    for(const auto& att: p.attachments){
        if(att.second==0) continue;               // «default снят» — слот пуст
        const ProfileItem* m = ctx.find(att.second);
        if(!m) continue;
        if(att.first.size()>31) continue;
        es.push_back({m->id_dict, m->id_inst, att.first, ItemMods(*m)});
    }
    auto dm = ctx.defaults.find(p.id_dict);
    if(dm!=ctx.defaults.end()){
        for(const auto& b: dm->second){
            if(es.size()>=20 || b.slot.size()>31) continue;
            if(p.attachments.count(b.slot)) continue;         // занят или помечен снятым
            if(std::any_of(es.begin(),es.end(),[&](const Elem& e){return e.slot==b.slot;})) continue;
            es.push_back({b.dict, MOD_DEFAULT, b.slot, {}});
        }
    }
    std::stable_sort(es.begin(), es.end(), [](const Elem& a, const Elem& b){
        return SlotOrder(a.slot) < SlotOrder(b.slot);
    });

    w.u8((uint8_t)es.size());
    for(const auto& e: es){
        w.u16(e.dict).u32(e.uid).u32(0).str(e.slot);
        w.u8((uint8_t)e.mods.size());
        for(uint32_t m: e.mods) w.mod(m);
    }
}