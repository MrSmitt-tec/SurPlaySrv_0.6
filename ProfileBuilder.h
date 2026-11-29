// ===== ProfileBuilder.h =====
#pragma once
#include <vector>
#include <map>
#include <fstream>
#include <string>
#include <cstring>
#include <cstdio>
#include <cstdint>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(d) _mkdir(d)
#else
#include <sys/stat.h>
#define MKDIR(d) mkdir(d, 0755)
#endif

class ProfileBuilder {
public:
    struct EquipEntry {
        uint16_t dict_id;
        uint32_t inst_id;
    };

    std::map<uint8_t, EquipEntry> equipment;
    std::vector<uint8_t> hdr;
    std::vector<uint8_t> tail;
    std::string cache_path;
    bool ready = false;

    void Init(const char* player_name) {
        MKDIR("cache");
        cache_path = std::string("cache/87_") + player_name + ".bin";
    }

    void CreateEmpty(const uint8_t* tmpl, int tmpl_len) {
        hdr.clear();
        equipment.clear();

        for (int i = 0; i < 57 && i < tmpl_len; i++)
            hdr.push_back(tmpl[i]);
        while ((int)hdr.size() < 57) hdr.push_back(0);

        hdr.push_back(0x01);  // [57] profiles_mask
        hdr.push_back(0x00);  // [58] sub_item_count

        for (int i = 59; i <= 69; i++)
            hdr.push_back((i < tmpl_len) ? tmpl[i] : 0);

        for (int i = 0; i < 23; i++) {
            hdr.push_back(0xFF); hdr.push_back(0xFF);
            hdr.push_back(0x00); hdr.push_back(0x00);
        }

        for (int i = 0; i < 18; i++) hdr.push_back(0);
        hdr.push_back(0x00);

        tail.clear();
        for (int i = 0; i < 12; i++) tail.push_back(0);
        tail.push_back(0x00); tail.push_back(0x00);
        tail.push_back(0x00); tail.push_back(0x00);
        tail.push_back(0x01);
        for (int i = 0; i < 18; i++) tail.push_back(0);

        Save();
        printf("[Profile] Empty created\n");
    }

    void Save() {
        std::ofstream f(cache_path, std::ios::binary | std::ios::trunc);
        if (!f.is_open()) return;

        uint16_t hs = (uint16_t)hdr.size();
        uint16_t ts = (uint16_t)tail.size();
        uint8_t ec = (uint8_t)equipment.size();

        f.write((char*)&hs, 2);
        f.write((char*)hdr.data(), hs);
        f.write((char*)&ts, 2);
        f.write((char*)tail.data(), ts);
        f.write((char*)&ec, 1);
        for (auto& p : equipment) {
            f.write((char*)&p.first, 1);
            f.write((char*)&p.second.dict_id, 2);
            f.write((char*)&p.second.inst_id, 4);
        }
    }

    bool Load() {
        std::ifstream f(cache_path, std::ios::binary);
        if (!f.is_open()) return false;

        uint16_t hs, ts;
        uint8_t ec;

        f.read((char*)&hs, 2);
        hdr.resize(hs);
        f.read((char*)hdr.data(), hs);
        f.read((char*)&ts, 2);
        tail.resize(ts);
        f.read((char*)tail.data(), ts);
        f.read((char*)&ec, 1);

        equipment.clear();
        for (int i = 0; i < ec; i++) {
            uint8_t slot;
            EquipEntry e;
            f.read((char*)&slot, 1);
            f.read((char*)&e.dict_id, 2);
            f.read((char*)&e.inst_id, 4);
            equipment[slot] = e;
        }

        return hdr.size() >= 181;
    }

    bool LoadOrCreate(const uint8_t* tmpl, int tmpl_len) {
        if (Load()) {
            printf("[Profile] Loaded: %zu items\n", equipment.size());
            ready = true;
            return true;
        }
        CreateEmpty(tmpl, tmpl_len);
        ready = true;
        return true;
    }

    void EquipItem(uint16_t dict_id, uint8_t slot, uint32_t inst_id) {
        equipment[slot] = { dict_id, inst_id };
        printf("[Profile] Equip slot %d: 0x%04X (inst=0x%08X), total=%zu\n",
               slot, dict_id, inst_id, equipment.size());
        Save();
    }

    void UnequipSlot(uint8_t slot) {
        auto it = equipment.find(slot);
        if (it != equipment.end()) {
            printf("[Profile] Unequip slot %d: was 0x%04X, total=%zu\n",
                   slot, it->second.dict_id, equipment.size() - 1);
            equipment.erase(it);
        }
        Save();
    }

    std::vector<uint8_t> Build() {
        std::vector<uint8_t> d = hdr;

        uint8_t count = (uint8_t)equipment.size();
        d[58] = count;

        for (int i = 0; i < 23; i++) {
            int off = 70 + i * 4;
            d[off] = 0xFF; d[off+1] = 0xFF;
            d[off+2] = 0x00; d[off+3] = 0x00;
        }

        uint8_t idx = 0;
        uint16_t last_dict = 0;
        for (auto& p : equipment) {
            uint8_t  slot    = p.first;
            uint16_t dict_id = p.second.dict_id;
            uint32_t inst_id = p.second.inst_id;

            if (dict_id == 0) continue;

            uint8_t sub[20];
            memset(sub, 0, 20);
            
            // ===== КРИТИЧЕСКОЕ ИСПРАВЛЕНИЕ: sub[0] = inst_id =====
            *(uint32_t*)&sub[0]  = inst_id;   // ← ОБЯЗАТЕЛЬНО inst_id из инвентаря!
            *(uint32_t*)&sub[4]  = dict_id;
            *(uint16_t*)&sub[8]  = dict_id;
            *(uint16_t*)&sub[10] = dict_id;
            *(uint32_t*)&sub[12] = dict_id;
            // sub[16..19] = 0

            d.insert(d.end(), sub, sub + 20);

            if (slot < 23) {
                int off = 70 + slot * 4;
                d[off] = idx; d[off+1] = 0;
                d[off+2] = 0; d[off+3] = 0;
            }

            last_dict = dict_id;
            idx++;
            
            printf("[Profile] Sub-item: slot=%d, dict=0x%04X, inst=0x%08X\n", 
                   slot, dict_id, inst_id);
        }

        d.insert(d.end(), tail.begin(), tail.end());

        size_t tail_off = 181 + count * 20;
        if (tail_off + 14 < d.size()) {
            d[tail_off + 12] = last_dict & 0xFF;
            d[tail_off + 13] = (last_dict >> 8) & 0xFF;
        }

        printf("[Profile] Build: %d items, packet=%zu bytes\n", count, d.size());
        return d;
    }
};