#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <cstdio>
#include <unordered_map>
#include <set>
#include <algorithm>
#include "ProfileInventory.h"
#include "ModuleSlots.h"

// ---------- writer ----------
struct IW {
    std::vector<uint8_t> b;
    void u8 (uint8_t v){ b.push_back(v); }
    void u16(uint16_t v){ b.push_back(v&0xFF); b.push_back((v>>8)&0xFF); }
    void u32(uint32_t v){ for(int i=0;i<4;i++) b.push_back((v>>(8*i))&0xFF); }
    void str(const std::string& s){
        b.push_back((uint8_t)s.size());
        for(char c : s) b.push_back((uint8_t)c);
    }
};

struct AmmoInfo { uint16_t clip = 0, bags = 1; };
static std::unordered_map<uint16_t, AmmoInfo> g_ammoInfo;   // dict -> clip_size, required_bags
static std::unordered_map<uint16_t, int>      g_equipBags;  // dict брони -> ammo_bags_modifier
static uint32_t g_ammoBagsBase = 3;                         // подсумков без брони

static uint32_t IW_ClipSize(uint16_t dict){
    auto it = g_ammoInfo.find(dict);
    return (it != g_ammoInfo.end()) ? (uint32_t)it->second.clip : 0;
}

static void IW_LoadAmmoInfo(const char* ammoPath, const char* equipPath){
    auto split=[](const std::string& s){
        std::vector<std::string> v; std::string c;
        for(char ch:s){ if(ch==';'){v.push_back(c);c.clear();} else if(ch!='\r') c+=ch; }
        v.push_back(c); return v;
    };
    { std::ifstream f(ammoPath);
      if(f.is_open()){ std::string l; std::getline(f,l);
        while(std::getline(f,l)){
            auto c=split(l); if(c.size()<5) continue;
            AmmoInfo a;
            a.clip=(uint16_t)strtoul(c[3].c_str(),0,10);
            a.bags=(uint16_t)strtoul(c[4].c_str(),0,10); if(!a.bags) a.bags=1;
            uint16_t d=(uint16_t)strtoul(c[0].c_str(),0,10);
            if(d && a.clip) g_ammoInfo[d]=a;
        }
      }
    }
    { std::ifstream f(equipPath);
      if(f.is_open()){ std::string l; std::getline(f,l);
        while(std::getline(f,l)){
            auto c=split(l); if(c.size()<2) continue;
            g_equipBags[(uint16_t)strtoul(c[0].c_str(),0,10)] = atoi(c[1].c_str());
        }
      }
    }
    printf("[AMMO] clips=%zu equip_bags=%zu base=%u\n",
           g_ammoInfo.size(), g_equipBags.size(), g_ammoBagsBase);
}

static uint16_t IW_CarriedAmmo(uint16_t dict, uint32_t storage, uint32_t bags){
    auto it = g_ammoInfo.find(dict);
    uint32_t v = storage;
    if (it != g_ammoInfo.end() && it->second.clip) {
        uint32_t clips = bags / (it->second.bags ? it->second.bags : 1);
        uint32_t cap   = clips * it->second.clip;
        if (v > cap) v = cap;
    }
    return (uint16_t)(v > 0xFFFF ? 0xFFFF : v);
}

// ---------- модификаторы предмета ----------
static inline std::vector<uint32_t> ItemMods(const ProfileItem& it){
    std::vector<uint32_t> m;
    if((it.id_rar & 0xFFFF) == 0x0138 && it.id_rar) m.push_back(it.id_rar);
    if(it.id_mod_1) m.push_back(it.id_mod_1);
    if(it.id_mod_2) m.push_back(it.id_mod_2);
    if(it.id_mod_3) m.push_back(it.id_mod_3);
    return m;
}

// ---------- реестр базовых слотов (из items_default_weapon.csv) ----------
static std::unordered_map<uint16_t, std::vector<std::string>>& BaseSlots(){
    static std::unordered_map<uint16_t, std::vector<std::string>> m;
    return m;
}

// какие слоты добавляет модуль, установленный в данный слот
static std::set<std::string> AddsOf(uint16_t modDict, const std::string& slot){
    std::set<std::string> out;
    auto ai = mslots::g_adds.find(modDict);
    if(ai == mslots::g_adds.end()) return out;
    std::string var = "attach_params";
    auto vi = mslots::g_variant.find(mslots::VK(modDict, slot));
    if(vi != mslots::g_variant.end()) var = vi->second;
    auto bi = ai->second.find(var);
    if(bi == ai->second.end()) bi = ai->second.begin();
    if(bi != ai->second.end()) out = bi->second;
    return out;
}

// ---------- ЕДИНАЯ запись предмета (89 / 87 / 83 45 0F) ----------
static void WriteItemRecord(IW& w, const ProfileItem& it,
                            const std::vector<ProfileItem>& all)
{
    // OWNER = inst оружия, на котором стоит модуль; иначе 0
    uint32_t owner = 0;
    for(const auto& wp : all)
        for(const auto& a : wp.attachments)
            if(a.second == it.id_inst){ owner = wp.id_inst; break; }

    bool stack = (it.id_qty != 0 && it.id_qty != 0xFFFFFFFF);
    uint32_t value = stack ? it.id_qty : (uint32_t)it.id_dict;

    w.u32(it.id_inst);
    w.u32(owner);
    w.u16(it.id_owner);        // BOUND
    w.u16(it.id_dict);
    w.u32(value);

    auto mods = ItemMods(it);
    w.u8((uint8_t)mods.size());
    for(uint32_t m : mods) w.u32(m);
    w.u8(0);                   // n2
    w.u8(0);                   // n3 decals

    // ---------- n4: топологический порядок + отсев сирот ----------
    struct Att { std::string slot; uint32_t inst; uint16_t dict; int rank; };
    std::vector<Att> todo;
    for(const auto& a : it.attachments){
        Att x; x.slot = a.first; x.inst = a.second; x.dict = 0; x.rank = 1000;
        for(const auto& o : all) if(o.id_inst == a.second){ x.dict = o.id_dict; break; }
        todo.push_back(x);
    }

    if(todo.empty()){ w.u8(0); return; }        // не оружие / нет модулей — тихо

    // базовые слоты: mslots (game.options) → fallback BaseSlots()
    std::set<std::string> avail;
    std::unordered_map<std::string,int> order;
    auto gb = mslots::g_base.find(it.id_dict);
    if(gb != mslots::g_base.end()){
        for(size_t i=0;i<gb->second.size();++i){
            avail.insert(gb->second[i]);
            order[gb->second[i]] = (int)i;
        }
    } else {
        auto& bs = BaseSlots();
        auto bi = bs.find(it.id_dict);
        if(bi != bs.end())
            for(size_t i=0;i<bi->second.size();++i){
                avail.insert(bi->second[i]);
                order[bi->second[i]] = (int)i;
            }
    }
    for(auto& x : todo){ auto oi = order.find(x.slot); if(oi != order.end()) x.rank = oi->second; }

    std::vector<Att> emit;
    if(avail.empty()){
        // данных о слотах нет — не фильтруем (fail-open)
        printf("[n4] no slot data for dict=0x%04X, keeping all %zu\n", it.id_dict, todo.size());
        emit = todo;
    } else {
        bool progress = true;
        while(!todo.empty() && progress){
            progress = false;
            std::vector<Att> pass, rest;
            for(auto& x : todo) (avail.count(x.slot) ? pass : rest).push_back(x);
            std::stable_sort(pass.begin(), pass.end(),
                [](const Att& a, const Att& b){
                    if(a.rank != b.rank) return a.rank < b.rank;
                    return a.slot < b.slot;
                });
            for(auto& x : pass){
                emit.push_back(x);
                for(const auto& s : AddsOf(x.dict, x.slot)) avail.insert(s);
            }
            if(!pass.empty()) progress = true;
            todo = rest;
        }
        for(auto& x : todo)
            printf("[n4] drop orphan slot=%s mod=0x%04X weapon=0x%04X\n",
                   x.slot.c_str(), x.dict, it.id_dict);
    }

    printf("[n4] weapon dict=0x%04X inst=0x%08X:\n", it.id_dict, it.id_inst);
    for(const auto& x : emit)
        printf("   slot=%-24s mod=0x%04X inst=0x%08X\n",
               x.slot.c_str(), x.dict, x.inst);

    w.u8((uint8_t)emit.size());
    for(const auto& x : emit){
        const ProfileItem* m = nullptr;
        for(const auto& o : all) if(o.id_inst == x.inst){ m = &o; break; }
        w.u16(m ? m->id_dict : 0);
        w.u32(x.inst);
        w.u32(0);
        w.str(x.slot);
        auto mm = m ? ItemMods(*m) : std::vector<uint32_t>{};
        w.u8((uint8_t)mm.size());
        for(uint32_t v : mm) w.u32(v);
    }
}