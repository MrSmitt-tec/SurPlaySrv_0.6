#pragma once
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <unordered_set>
#include <filesystem>
#include <unordered_map>
#include <filesystem>
#include "lzma.h"
#include "PacketB3Builder.h"

class Packet89Builder {
public:
    std::unordered_map<uint16_t, uint32_t> dict_to_inst;
    std::vector<uint8_t> compressed;     // готовое LZMA2-тело
    uint32_t item_count = 0;
    uint32_t uncompressed_size = 0;
    bool ready = false;

    static const uint8_t TYPE_WEAPON = 8;
    static const uint16_t NO_OWNER   = 0xFFFF;

    // ===== Структура SlotMod =====
    struct SlotMod { 
        std::string slot; uint16_t dict;
    };

    struct Op {
        uint32_t action;
        uint32_t inst;
        uint16_t dict;
        std::string slot;
    };

    // ===== Структура кэша одной записи =====
    struct CachedItem {
        uint16_t dict;        // dict_id
        uint16_t camodict;    // camodict
        uint32_t inst;        // instance_id
        uint32_t qty;         // 0=свободный, 0xFFFFFFFF=надетый, 1=обычный
        uint16_t owner;       // dict оружия-хозяина или NO_OWNER
        uint16_t skin;        // skin dict
        uint8_t  flags;       // 0x01=weapon, 0x02=equipped_module, 0x04=spare
        uint8_t  grade = 0;    // ← НОВОЕ: 1=зелёный, 2=синий, 3=оранжевый
        char     slot[32];    // имя слота (для надетых модулей)

        CachedItem() : dict(0), inst(0), qty(0), owner(0), skin(0), flags(0) {
            memset(slot, 0, sizeof(slot));
        }
    };

    std::vector<CachedItem> items;

    // ===== УТИЛИТЫ ПАРСИНГА (как и раньше) =====
    static std::string Trim(const std::string& s) {
        size_t b = s.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) return "";
        size_t e = s.find_last_not_of(" \t\r\n");
        return s.substr(b, e - b + 1);
    }

    static bool ParseId(const std::string& raw, uint16_t& out) {
        std::string t = Trim(raw);
        if (t.empty()) return false;
        try {
            unsigned long v;
            if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X'))
                v = std::stoul(t.substr(2), nullptr, 16);
            else
                v = std::stoul(t, nullptr, 10);
            if (v > 0xFFFF) return false;
            out = (uint16_t)v;
            return true;
        } catch (...) { return false; }
    }

    static std::vector<std::string> SplitLine(const std::string& line, char sep) {
        std::vector<std::string> res;
        std::string cur;
        for (char c : line) {
            if (c == sep) { res.push_back(cur); cur.clear(); }
            else cur.push_back(c);
        }
        res.push_back(cur);
        return res;
    }

    static char DetectSep(const std::string& header) {
        if (header.find(',') != std::string::npos) return ',';
        if (header.find(';') != std::string::npos) return ';';
        if (header.find('\t') != std::string::npos) return '\t';
        return ',';
    }

    static std::string StripBOM(const std::string& s) {
        if (s.size() >= 3 && (unsigned char)s[0] == 0xEF &&
            (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
            return s.substr(3);
        return s;
    }

    std::vector<uint16_t> ReadItemIds(const char* filename) {
        std::vector<uint16_t> ids;
        std::ifstream f(filename);
        if (!f.is_open()) { printf("[89] Cannot open %s\n", filename); return ids; }
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#' || line[0] == '[') continue;
            size_t pos = line.find("0x");
            if (pos == std::string::npos) pos = line.find("0X");
            if (pos == std::string::npos) continue;
            size_t end = pos + 2;
            while (end < line.size() && isxdigit((unsigned char)line[end])) end++;
            uint16_t id;
            if (ParseId(line.substr(pos, end - pos), id)) ids.push_back(id);
        }
        printf("[89] Loaded %zu item IDs from %s\n", ids.size(), filename);
        return ids;
    }

    bool LoadItemsAll(const char* filename, std::unordered_map<uint16_t, uint8_t>& types) {
        std::ifstream f(filename);
        if (!f.is_open()) { printf("[89] Cannot open %s\n", filename); return false; }
        std::string header;
        if (!std::getline(f, header)) return false;
        header = StripBOM(header);
        char sep = DetectSep(header);
        auto cols = SplitLine(header, sep);
        int iId = -1, iType = -1;
        for (size_t i = 0; i < cols.size(); i++) {
            std::string c = Trim(cols[i]);
            for (auto& x : c) x = (char)tolower((unsigned char)x);
            if (c == "id") iId = (int)i;
            else if (c == "type") iType = (int)i;
        }
        if (iId < 0 || iType < 0) { printf("[89] items_all: no id/type columns\n"); return false; }

        std::string line; size_t n = 0;
        while (std::getline(f, line)) {
            line = StripBOM(line);
            if (Trim(line).empty()) continue;
            auto v = SplitLine(line, sep);
            if ((int)v.size() <= iType) continue;
            uint16_t id;
            if (!ParseId(v[iId], id)) continue;
            uint8_t type;
            try { type = (uint8_t)std::stoul(Trim(v[iType])); } catch (...) { continue; }
            types[id] = type;
            n++;
        }
        printf("[89] items_all: %zu entries\n", n);
        return true;
    }

    // ===== LZMA2 =====
    bool CompressLZMA2(const std::vector<uint8_t>& input, std::vector<uint8_t>& output) {
        lzma_options_lzma opt;
        if (lzma_lzma_preset(&opt, 6)) return false;
        opt.dict_size = 1 << 19;
        lzma_filter filters[2] = { { LZMA_FILTER_LZMA2, &opt }, { LZMA_VLI_UNKNOWN, NULL } };
        lzma_stream strm = LZMA_STREAM_INIT;
        if (lzma_raw_encoder(&strm, filters) != LZMA_OK) return false;
        output.resize(input.size() * 2 + 1024);
        strm.next_in = input.data(); strm.avail_in = input.size();
        strm.next_out = output.data(); strm.avail_out = output.size();
        lzma_ret ret = lzma_code(&strm, LZMA_FINISH);
        output.resize(output.size() - strm.avail_out);
        lzma_end(&strm);
        return ret == LZMA_STREAM_END;
    }

    // ===== Сохранение/загрузка .bin (сырой дамп items) =====
    bool SaveBin(const char* filename) {
        std::ofstream f(filename, std::ios::binary);
        if (!f.is_open()) { printf("[89] Cannot save %s\n", filename); return false; }
        uint32_t magic = 0x58394D43;  // 'CM9X'
        uint32_t count = (uint32_t)items.size();
        f.write((char*)&magic, 4);
        f.write((char*)&count, 4);
        for (auto& it : items) f.write((char*)&it, sizeof(CachedItem));
        printf("[89] Saved %u items to %s\n", count, filename);
        return true;
    }

    bool LoadBin(const char* filename) {
        std::ifstream f(filename, std::ios::binary);
        if (!f.is_open()) return false;
        uint32_t magic, count;
        f.read((char*)&magic, 4);
        if (magic != 0x58394D43) return false;
        f.read((char*)&count, 4);
        items.resize(count);
        for (auto& it : items) f.read((char*)&it, sizeof(CachedItem));
        printf("[89] Loaded %u items from %s\n", count, filename);
        return true;
    }

    bool SaveEncrypted(const char* filename) {
        std::ofstream f(filename, std::ios::binary);
        if (!f.is_open()) { printf("[89] Cannot save %s\n", filename); return false; }
        uint32_t sz = (uint32_t)compressed.size();
        f.write((char*)&sz, 4);
        f.write((char*)&item_count, 4);
        f.write((char*)&uncompressed_size, 4);
        f.write((char*)compressed.data(), sz);
        printf("[89] Saved encrypted %u bytes to %s\n", sz, filename);
        return true;
    }

    bool LoadEncrypted(const char* filename) {
        std::ifstream f(filename, std::ios::binary);
        if (!f.is_open()) return false;
        uint32_t sz, ic, us;
        f.read((char*)&sz, 4);
        f.read((char*)&ic, 4);
        f.read((char*)&us, 4);
        if (sz > 10 * 1024 * 1024) return false;
        compressed.resize(sz);
        f.read((char*)compressed.data(), sz);
        item_count = ic;
        uncompressed_size = us;
        ready = true;
        printf("[89] Loaded encrypted %u bytes from %s (items=%u)\n", sz, filename, ic);
        return true;
    }

    // ===== Сравнение items_list.txt с кэшем (по количеству) =====
    bool CacheMatchesItemsList(const char* items_file) {
        std::ifstream f(items_file);
        if (!f.is_open()) return false;
        size_t listCount = 0;
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#' || line[0] == '[') continue;
            if (line.find("0x") != std::string::npos || line.find("0X") != std::string::npos)
                listCount++;
        }
        // items в кэше = базовые + надетые модули (их больше чем в items_list)
        // но базовые предметы (qty != 0xFFFFFFFF) должны совпадать по количеству
        size_t baseCount = 0;
        for (auto& it : items) if (it.qty != 0xFFFFFFFF) baseCount++;
        bool ok = (baseCount == listCount);
        printf("[89] Cache compare: base=%zu, list=%zu -> %s\n",
            baseCount, listCount, ok ? "MATCH" : "MISMATCH");
        return ok;
    }

    // ===== Построение items из items_list.txt =====
    void BuildFromItemsList(const std::vector<uint16_t>& ids,
                            const std::unordered_map<uint16_t, uint8_t>& types,
                            const std::unordered_map<uint16_t, std::vector<SlotMod>>& weaponMods) {
        items.clear();
        dict_to_inst.clear();
        uint32_t inst = 0x2710;
        std::unordered_set<uint16_t> available(ids.begin(), ids.end());

        for (uint16_t id : ids) {
            if (id == 0 || id == 0xFFFF) continue;
            uint8_t type = types.count(id) ? types.at(id) : 0;

            if (type == TYPE_WEAPON) {
                // ---------- ОРУЖИЕ ----------
                CachedItem w;
                w.dict = id;
                w.inst = inst++;
                w.qty = 1;
                w.owner = NO_OWNER;
                w.skin = id;
                w.flags = 0x01;
                items.push_back(w);
                dict_to_inst[id] = w.inst;

                uint32_t weapInst = w.inst;   // ← instId этого оружия (0x2714)

                // Надетые default-модули
                auto wit = weaponMods.find(id);
                if (wit != weaponMods.end()) {
                    for (auto& b : wit->second) {
                        if (available.count(b.dict)) {
                            CachedItem m;
                            m.dict = b.dict;
                            m.inst = inst++;
                            m.qty = 0xFFFFFFFF;
                            m.owner = id;   // ← ОБЯЗАТЕЛЬНО instId оружия
                            m.skin = b.dict;
                            m.flags = 0x02;
                            strncpy(m.slot, b.slot.c_str(), sizeof(m.slot) - 1);
                            items.push_back(m);
                            dict_to_inst[b.dict] = m.inst;
                            printf("[89] MODULE EQUIPPED dict=0x%04X inst=0x%08X owner=0x%04X slot=%s\n",
                                b.dict, m.inst, m.owner, b.slot.c_str());
                        }
                    }
                }
            }
            else {
                CachedItem it;
                it.dict = id; 
                it.inst = inst++; 
                it.qty = 0;
                it.owner = 0; 
                it.skin = id; 
                it.flags = 0x04;
                items.push_back(it);
                dict_to_inst[id] = it.inst;
            }
        }
    }
    
    void ApplyOperations(const std::vector<Op>& ops, uint16_t weaponDict, uint32_t weaponInst) {
        for (auto& op : ops) {
            CachedItem* item = nullptr;
            for (auto& it : items) if (it.inst == op.inst) { item = &it; break; }
            if (!item) continue;

            if (op.action == 1) {           // DETACH
                item->qty = 0;
                item->owner = 0;
                item->flags = 0x04;
                memset(item->slot, 0, sizeof(item->slot));
            }
            else if (op.action == 0) {      // ATTACH
                item->qty = 0xFFFFFFFF;
                item->owner = weaponDict;   // ← ОБЯЗАТЕЛЬНО instId (0x2714)!
                item->flags = 0x02;
                strncpy(item->slot, op.slot.c_str(), sizeof(item->slot) - 1);
                printf("[89] ATTACH: 0x%04X inst=0x%08X owner=0x%04X slot=%s\n",
                    item->dict, item->inst, item->owner, op.slot.c_str());
            }
            else if (op.action == 6) {      // BIND
                item->qty = 0;              // не надет
                item->owner = weaponDict;   // привязан к этому оружию
                item->flags = 0x04;         // свободный
                memset(item->slot, 0, sizeof(item->slot));
            }
        }
    }

    // ===== Добавление предметов с default модулями =====
    bool LoadDefaultWeapon(const char* filename,
                        std::unordered_map<uint16_t, std::vector<SlotMod>>& mods) {
        std::ifstream f(filename);
        if (!f.is_open()) { printf("[89] Cannot open %s\n", filename); return false; }
        std::string header;
        if (!std::getline(f, header)) return false;
        header = StripBOM(header);
        char sep = DetectSep(header);
        auto cols = SplitLine(header, sep);   // [0]=id_weapon, [1..]=имена слотов

        std::string line; size_t n = 0;
        while (std::getline(f, line)) {
            line = StripBOM(line);
            if (Trim(line).empty()) continue;
            auto v = SplitLine(line, sep);
            if (v.empty()) continue;
            uint16_t wid;
            if (!ParseId(v[0], wid)) continue;
            std::vector<SlotMod> list;
            for (size_t i = 1; i < v.size() && (i - 1) < cols.size() - 1; i++) {
                uint16_t m;
                if (ParseId(v[i], m))
                    list.push_back({ Trim(cols[i]), m });
            }
            mods[wid] = list;
            n++;
        }
        printf("[89] default_weapon: %zu weapons\n", n);
        return true;
    }


    // ===== Сборка пакета из items =====
    
    bool BuildPacketBody() {
        std::vector<uint8_t> raw;
        raw.reserve(items.size() * 40);

        for (auto& it : items) {
            // ===== 16 байт + original_dict_id + rarity =====

            it.camodict = it.dict;

            uint8_t rec[36];
            memset(rec, 0, 36);
            *(uint32_t*)&rec[0]  = it.inst;     // id в инвентаре
            *(uint32_t*)&rec[4]  = it.qty;      // (для модулей) установка, привязка
            *(uint16_t*)&rec[8]  = it.owner;    // (для модулей) id предмета на который установлено
            *(uint16_t*)&rec[10] = it.dict;     // id предмета 
            *(uint16_t*)&rec[12] = it.camodict; // id скина (возможно)
        
            *(uint16_t*)&rec[14] = 0x00;    // unknow
            *(uint16_t*)&rec[15] = 0x00;    // unknow

            rec[16] = 0x02;   // modifier_count = 2 количество модификаторов
            
            rec[17] = 0x38;   // (для модулей) модификатор цвета, модификатор 1
            rec[18] = 0x01;
            rec[19] = 0x01;   // 0,1,2,3,4,5 (серый, зелёный, синий, красный, оранжевый, фиолетовый)
            rec[20] = 0x00;

            rec[21] = 0xC9;   // модификатор 2
            rec[22] = 0x00;
            rec[23] = 0x00;
            rec[24] = 0x00;

            rec[25] = 0xCA;   // модификатор 3
            rec[26] = 0x00;
            rec[27] = 0x00;
            rec[28] = 0x00;

            rec[29] = 0xC8;   // модификатор 4
            rec[30] = 0x00;
            rec[31] = 0x00;
            rec[32] = 0x00;

            rec[33] = 0x00;
            rec[34] = 0x00;
            rec[35] = 0x00;


            // ===== Собираем bindings для оружия =====
            std::vector<const CachedItem*> binds;
            if ((it.flags & 0x01) && it.qty == 1) {
                for (auto& m : items) {
                    if ((m.flags & 0x02) && m.qty == 0xFFFFFFFF && m.owner == it.dict)
                        binds.push_back(&m);
                }
                rec[36] = (uint8_t)binds.size();
            }

            raw.insert(raw.end(), rec, rec + 36);

            // ===== Attachments (только для оружия) =====
            for (auto* m : binds) {
                // dict модуля (WORD)
                raw.push_back(m->dict & 0xFF); raw.push_back((m->dict >> 8) & 0xFF);
                // inst модуля (DWORD)
                raw.push_back(m->inst & 0xFF); raw.push_back((m->inst >> 8) & 0xFF);
                raw.push_back((m->inst >> 16) & 0xFF); raw.push_back((m->inst >> 24) & 0xFF);
                // pad (DWORD)
                raw.push_back(0); raw.push_back(0); raw.push_back(0); raw.push_back(0);
                // slot: len(BYTE) + string
                uint8_t slen = (uint8_t)strlen(m->slot);
                raw.push_back(slen);
                raw.insert(raw.end(), m->slot, m->slot + slen);
                // modifier_count для binding (BYTE)
                raw.push_back(0);
            }
        }

        uncompressed_size = (uint32_t)raw.size();
        item_count = (uint32_t)items.size();
        if (!CompressLZMA2(raw, compressed)) return false;
        ready = true;
        return true;
    }


    // ===== ГЛАВНАЯ ТОЧКА ВХОДА: Init =====
    bool Init(const char* items_file,
              const char* items_all_file,
              const char* default_weapon_file,
              const char* bin_file,
              const char* enc_file,
              const char* cache_dir = "cache") {

        // 1. Гарантируем существование папки cache
        std::filesystem::create_directories(cache_dir);

        // 2. Проверяем наличие items_list.txt
        bool hasList = std::filesystem::exists(items_file);
        bool hasBin = std::filesystem::exists(bin_file);
        bool hasEnc = std::filesystem::exists(enc_file);

        std::unordered_map<uint16_t, uint8_t> types;
        std::vector<uint16_t> ids;
        std::unordered_map<uint16_t, std::vector<SlotMod>> weaponMods;

        if (hasList) {
            ids = ReadItemIds(items_file);
            LoadItemsAll(items_all_file, types);
            LoadDefaultWeapon(default_weapon_file, weaponMods);
        }

        // 3. Логика кэша
        if (!hasList) {
            // 1.5: Нет items_list.txt → пустой инвентарь
            printf("[89] No items_list.txt -> empty inventory\n");
            items.clear();
            SaveBin(bin_file);
            BuildPacketBody();
            SaveEncrypted(enc_file);
            return ready;
        }

        if (hasBin && hasEnc) {
            // Есть оба кэш-файла → сравнить
            if (LoadBin(bin_file) && CacheMatchesItemsList(items_file)) {
                // 1.6: Списки совпадают → читать готовый encrypt.bin
                if (LoadEncrypted(enc_file)) {
                    printf("[89] Using cached encrypt.bin (no rebuild needed)\n");
                    // Перестроить dict_to_inst из items (для инстансов)
                    for (auto& it : items) dict_to_inst[it.dict] = it.inst;
                    return ready;
                }
            }
            printf("[89] Cache mismatch or corrupt -> rebuilding\n");
        }

        // 1.1-1.4: Строим из items_list.txt
        BuildFromItemsList(ids, types, weaponMods);
        SaveBin(bin_file);
        BuildPacketBody();
        SaveEncrypted(enc_file);
        return ready;
    }

    // ===== Обновление состояния после 0x60 =====
    void ApplyWorkshopChanges(const std::unordered_map<uint16_t, PacketB3Builder::WeaponConfig>& cfgs) {
        // Удаляем все надетые модули
        items.erase(std::remove_if(items.begin(), items.end(),
            [](const CachedItem& it){ return (it.flags & 0x02) != 0; }),
            items.end());

        // Добавляем заново из cfgs
        std::vector<CachedItem> newMods;
        for (auto& w : items) {
            if (!(w.flags & 0x01)) continue;
            auto cit = cfgs.find(w.dict);
            if (cit == cfgs.end()) continue;
            for (auto& b : cit->second.bindings) {
                CachedItem m;
                m.dict = b.second;
                m.inst = 0x3000 + (uint32_t)newMods.size();  // новые instId
                m.qty = 0xFFFF1427;
                m.owner = w.dict;
                m.skin = b.second;
                m.flags = 0x02;
                strncpy(m.slot, b.first.c_str(), sizeof(m.slot) - 1);
                newMods.push_back(m);
            }
        }
        for (auto& m : newMods) items.push_back(m);
    }

    // ===== Пересборка после изменений =====
    bool Rebuild(const char* bin_file, const char* enc_file) {
        SaveBin(bin_file);
        BuildPacketBody();
        SaveEncrypted(enc_file);
        return ready;
    }

    std::vector<uint8_t> BuildBody(uint8_t order_id) {
        std::vector<uint8_t> pkt;
        pkt.reserve(13 + compressed.size());
        pkt.push_back(order_id);
        uint32_t capacity = item_count * 2;
        if (capacity < 256) capacity = 256;
        pkt.push_back(capacity & 0xFF); pkt.push_back((capacity >> 8) & 0xFF);
        pkt.push_back((capacity >> 16) & 0xFF); pkt.push_back((capacity >> 24) & 0xFF);
        pkt.push_back(item_count & 0xFF); pkt.push_back((item_count >> 8) & 0xFF);
        pkt.push_back((item_count >> 16) & 0xFF); pkt.push_back((item_count >> 24) & 0xFF);
        pkt.push_back(0x09); pkt.push_back(0x01); pkt.push_back(0x11); pkt.push_back(0x04);
        pkt.insert(pkt.end(), compressed.begin(), compressed.end());
        return pkt;
    }
};