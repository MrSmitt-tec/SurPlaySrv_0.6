#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <algorithm>
#include "ProfileInventory.h"

struct WSAction {
    uint8_t kind; uint32_t f24; uint32_t uid; uint16_t dict;
    std::string slot; uint16_t cost; uint8_t f2d; uint8_t bound;
};

static bool ParseWorkshop60(const uint8_t* buf, int len,
                            uint32_t& weapon, uint16_t& wdict, std::vector<WSAction>& acts) {
    if (len < 16 || buf[5] != 0x01) return false;
    weapon = *(uint32_t*)(buf + 6);
    wdict  = *(uint16_t*)(buf + 10);
    uint32_t n = *(uint32_t*)(buf + 12);
    if (n > 64) return false;
    int c = 16;
    auto rd8 =[&]()->uint8_t { return buf[c++]; };
    auto rd16=[&]()->uint16_t{ uint16_t v=*(uint16_t*)(buf+c); c+=2; return v; };
    auto rd32=[&]()->uint32_t{ uint32_t v=*(uint32_t*)(buf+c); c+=4; return v; };
    for (uint32_t i = 0; i < n; i++) {
        if (c + 11 > len) return false;
        WSAction a;
        a.kind = rd8(); a.f24 = rd32(); a.uid = rd32(); a.dict = rd16();
        if (a.kind == 0 || a.kind == 2) {
            if (c >= len) return false;
            uint32_t sl = rd8();
            if (sl == 0xFF) { if (c + 2 > len) return false; sl = rd16(); }
            if (c + (int)sl > len) return false;
            a.slot.assign((const char*)buf + c, sl); c += sl;
        }
        if (c + 4 > len) return false;
        a.cost = rd16(); a.f2d = rd8(); a.bound = rd8();
        acts.push_back(a);
    }
    return true;
}

static void ApplyWorkshop60(std::vector<ProfileItem>& items, uint32_t weapon, uint16_t wdict,
                            const std::vector<WSAction>& acts) {
    ProfileItem* w = nullptr;
    for (auto& it : items) if (it.id_inst == weapon) { w = &it; break; }
    if (!w) return;
    auto find = [&](uint32_t uid) -> ProfileItem* {
        for (auto& it : items) if (it.id_inst == uid) return &it; return nullptr; };
    uint32_t maxInst = 0; for (auto& it : items) maxInst = max(maxInst, it.id_inst);
    std::unordered_map<uint32_t, uint32_t> bought; // client counter -> real uid

    auto resolve = [&](uint32_t uid) -> uint32_t {
        auto b = bought.find(uid); if (b != bought.end()) return b->second; return uid; };

    for (const auto& a : acts) {
        if (a.kind == 3 || a.kind == 4) {           // BUY: создаём модуль
            ProfileItem nm;
            nm.id_inst = ++maxInst;
            nm.id_dict = a.dict; nm.id_camodict = a.dict;
            nm.id_qty = 0; nm.id_owner = wdict;      // привязан к оружию
            items.push_back(nm);
            bought[a.uid] = nm.id_inst;
        }
        else if (a.kind == 0) {                     // ATTACH
            // освобождаем слот
            auto old = w->attachments.find(a.slot);
            if (old != w->attachments.end()) {
                ProfileItem* om = find(old->second); if (om) om->id_qty = 0;
                w->attachments.erase(old);
            }
            if (a.uid != 0xFFFFFFFF) {
                uint32_t real = resolve(a.uid);
                ProfileItem* m = find(real);
                if (m) { w->attachments[a.slot] = real; m->id_qty = 0xFFFFFFFF; }
            }
        }
        else if (a.kind == 1) {                     // DETACH
            uint32_t real = resolve(a.uid);
            for (auto it = w->attachments.begin(); it != w->attachments.end(); ) {
                if (it->second == real) {
                    ProfileItem* m = find(real); if (m) m->id_qty = 0;
                    it = w->attachments.erase(it);
                } else ++it;
            }
            if (a.f24 == 1) {                       // уничтожить
                items.erase(std::remove_if(items.begin(), items.end(),
                    [&](const ProfileItem& it){ return it.id_inst == real; }), items.end());
            }
        }
        else if (a.kind == 6 || a.kind == 7) {      // BIND / REBIND
            ProfileItem* m = find(resolve(a.uid));
            if (m) m->id_owner = wdict;             // bound = dict оружия
        }
    }
}