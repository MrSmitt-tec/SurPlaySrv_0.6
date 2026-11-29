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
#include "ProfileInventory.h"


class Packet89Builder {
public:
    using SlotMod = ::SlotMod;

    std::unordered_map<uint16_t, uint32_t> dict_to_inst;

    std::vector<uint8_t> compressed;     // готовое LZMA2-тело
    uint32_t item_count = 0;
    uint32_t uncompressed_size = 0;
    bool ready = false;

    static const uint8_t TYPE_WEAPON = 8;
    static const uint16_t NO_OWNER   = 0xFFFF;

    // ===== Структура SlotMod =====
    //struct SlotMod { 
    //    std::string slot;
    //    uint16_t dict;
    //};

    struct Op {
        uint32_t action;
        uint32_t inst;
        uint16_t dict;
        std::string slot;
    };

    // ===== Структура кэша одной записи =====
    struct CachedItem {
        uint16_t dict;        // dict_id
        uint16_t camodict = dict;    // camodict
        uint32_t inst;        // instance_id
        uint32_t qty;         // 0=свободный, 0xFFFFFFFF=надетый, 1=обычный
        uint16_t owner;       // dict оружия-хозяина или NO_OWNER
        uint16_t skin;        // skin dict
        uint8_t  flags;       // 0x01=weapon, 0x02=equipped_module, 0x04=spare
        uint8_t  grade = 0;    // ← НОВОЕ: 1=зелёный, 2=синий, 3=оранжевый
        uint8_t  rarity;
        std::vector<uint32_t> modifiers;

        char     slot[32];    // имя слота (для надетых модулей)

        CachedItem() : dict(0), inst(0), qty(0), owner(0), skin(0), flags(0) {
            memset(slot, 0, sizeof(slot));
        }
    };

    std::vector<CachedItem> items;

    // Хранилище default модулей: dict_оружия -> список {имя_слота, dict_модуля}
    std::unordered_map<uint16_t, std::vector<SlotMod>> default_weapon_mods;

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

    // ===== Добавление предметов с default модулями =====
    bool LoadDefaultWeapon(const char* filename) {
        std::ifstream f(filename);
        if (!f.is_open()) { 
            printf("[89] Cannot open %s\n", filename); 
            return false; 
        }
        std::string header;
        if (!std::getline(f, header)) return false;
        header = StripBOM(header);
        char sep = DetectSep(header);
        auto cols = SplitLine(header, sep);  // cols[0] = "id", cols[1] = "pistolgrip", cols[2] = "forend", ...

        printf("[89] Default weapon columns: ");
        for (size_t i = 1; i < cols.size(); i++) {
            printf("'%s' ", Trim(cols[i]).c_str());
        }
        printf("\n");

        std::string line; size_t n = 0;
        while (std::getline(f, line)) {
            line = StripBOM(line);
            if (Trim(line).empty()) continue;
            auto v = SplitLine(line, sep);
            if (v.empty()) continue;
            
            uint16_t wid;
            if (!ParseId(v[0], wid)) continue;
            
            std::vector<SlotMod> list;
            // Начинаем с i=1 (пропускаем столбец "id")
            for (size_t i = 1; i < v.size() && i < cols.size(); i++) {
                uint16_t m;
                // Парсим ID модуля из ячейки
                if (!ParseId(v[i], m)) continue;  // Пустая или нечисловая ячейка — пропускаем
                if (m == 0) continue;              // Ячейка = 0 — пропускаем
                
                // Берём название слота из заголовка столбца
                std::string slot_name = Trim(cols[i]);
                list.push_back({ slot_name, m });
                
                printf("[89]   Weapon 0x%04X: slot='%s', module=0x%04X\n", 
                       wid, slot_name.c_str(), m);
            }
            
            if (!list.empty()) {
                default_weapon_mods[wid] = list;
                n++;
            }
        }
        printf("[89] Loaded default modules for %zu weapons from %s\n", n, filename);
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

    // ===== Сборка пакета из items =====
    bool BuildPacketBody() {
        std::vector<uint8_t> raw;
        // Резервируем с запасом: 16 (база) + 1 (count) + 4 (цвет) + (4 мода * 4 байта) + 3 (паддинг) = 36 байт макс
        raw.reserve(items.size() * 36);
        

        for (auto& it : items) {
            // 1. Базовые 16 байт
            uint8_t header[16];
            memset(header, 0, 16);
            *(uint32_t*)&header[0]  = it.inst;
            *(uint32_t*)&header[4]  = it.qty;
            *(uint16_t*)&header[8]  = it.owner;
            *(uint16_t*)&header[10] = it.dict;
            *(uint16_t*)&header[12] = it.camodict;
            *(uint16_t*)&header[14] = 0x00;
            *(uint16_t*)&header[15] = 0x00;
            
            raw.insert(raw.end(), header, header + 16);

            // 2. Количество модификаторов: 1 (цвет) + количество статов
            uint8_t total_mod_count = 1 + static_cast<uint8_t>(it.modifiers.size());
            raw.push_back(total_mod_count);

            // 3. Модификатор цвета (всегда первый)
            raw.push_back(0x38); // type low
            raw.push_back(0x01); // type high
            raw.push_back(it.rarity); // value (1..5)
            raw.push_back(0x00); // value high

            // 4. Сгенерированные модификаторы (buff, debuff, attach)
            for (uint32_t mod_hex : it.modifiers) {
                raw.push_back((mod_hex >> 0) & 0xFF);
                raw.push_back((mod_hex >> 8) & 0xFF);
                raw.push_back((mod_hex >> 16) & 0xFF);
                raw.push_back((mod_hex >> 24) & 0xFF);
            }

            // 5. Неизвестные 3 байта (паддинг до выравнивания или служебные)
            raw.push_back(0x00);
            raw.push_back(0x00);
            raw.push_back(0x00);

            // 6. Attachments для оружия (если есть)
            // (Здесь можно оставить твой старый код для binds, если он нужен для оружия)
        }

        uncompressed_size = (uint32_t)raw.size();
        item_count = (uint32_t)items.size();
        
        printf("[89] BuildPacketBody: items=%u, raw_size=%u bytes\n", item_count, uncompressed_size);
        
        if (!CompressLZMA2(raw, compressed)) return false;
        ready = true;
        return true;
    }

    // ===== Сборка пакета из ProfileItem (интеграция с ProfileInventory) =====
    bool BuildPacketBodyFromProfile(const std::vector<ProfileItem>& profile_items) {
        std::vector<uint8_t> raw;
        raw.reserve(profile_items.size() * 128);

        for (const auto& p_it : profile_items) {
            // ===== HEADER: 12 БАЙТ =====
            uint8_t header[12];
            memset(header, 0, 12);
            *(uint32_t*)&header[0]  = p_it.id_inst;
            *(uint32_t*)&header[4]  = p_it.id_qty;
            *(uint16_t*)&header[8]  = p_it.id_owner;
            *(uint16_t*)&header[10] = p_it.id_dict;
            raw.insert(raw.end(), header, header + 12);

            if (p_it.id_dict == 0) continue;

            // camo_dict (4 байта)
            uint32_t camo_dict = p_it.id_camodict;
            raw.push_back(camo_dict & 0xFF);
            raw.push_back((camo_dict >> 8) & 0xFF);
            raw.push_back((camo_dict >> 16) & 0xFF);
            raw.push_back((camo_dict >> 24) & 0xFF);

            // Модификаторы предмета
            std::vector<uint32_t> mods;
            if ((p_it.id_rar & 0xFFFF) == 0x0138 && p_it.id_rar != 0) mods.push_back(p_it.id_rar);
            if (p_it.id_mod_1 != 0) mods.push_back(p_it.id_mod_1);
            if (p_it.id_mod_2 != 0) mods.push_back(p_it.id_mod_2);
            if (p_it.id_mod_3 != 0) mods.push_back(p_it.id_mod_3);

            raw.push_back((uint8_t)mods.size());
            for (uint32_t m : mods) {
                raw.push_back(m & 0xFF);
                raw.push_back((m >> 8) & 0xFF);
                raw.push_back((m >> 16) & 0xFF);
                raw.push_back((m >> 24) & 0xFF);
            }

            // unk_count = 0
            raw.push_back(0x00);
            // camo_count = 0
            raw.push_back(0x00);

            // ===== ПРИВЯЗКИ =====
            std::vector<const ProfileItem*> attachments;
            for (const auto& other : profile_items) {
                if (other.id_owner == p_it.id_dict && other.id_qty == 0xFFFFFFFF) {
                    attachments.push_back(&other);
                }
            }

                        // ===== ПРИВЯЗКИ ИЗ БАЗЫ =====
            raw.push_back((uint8_t)p_it.attachments.size());

            for (const auto& att_pair : p_it.attachments) {
                const std::string& slot_name = att_pair.first;
                uint32_t att_inst = att_pair.second;

                // Находим модуль по inst_id чтобы получить его dict
                uint16_t att_dict = 0;
                for (const auto& other : profile_items) {
                    if (other.id_inst == att_inst) {
                        att_dict = other.id_dict;
                        break;
                    }
                }

                // dict_id модуля (2 байта)
                raw.push_back(att_dict & 0xFF);
                raw.push_back((att_dict >> 8) & 0xFF);

                // inst_id модуля (4 байта)
                raw.push_back(att_inst & 0xFF);
                raw.push_back((att_inst >> 8) & 0xFF);
                raw.push_back((att_inst >> 16) & 0xFF);
                raw.push_back((att_inst >> 24) & 0xFF);

                // неизвестно (4 байта)
                raw.push_back(0x00); raw.push_back(0x00);
                raw.push_back(0x00); raw.push_back(0x00);

                // имя слота (длина + символы)
                uint8_t slen = (uint8_t)slot_name.size();
                raw.push_back(slen);
                for (uint8_t k = 0; k < slen; k++) {
                    raw.push_back(slot_name[k]);
                }

                // модификаторы модуля = 0
                raw.push_back(0x00);

                printf("[89]   Attachment: dict=0x%04X, inst=0x%08X, slot='%s'\n",
                       att_dict, att_inst, slot_name.c_str());
            }

            printf("[89] Item dict=0x%04X, inst=0x%08X, owner=0x%04X, attachments=%zu\n",
                   p_it.id_dict, p_it.id_inst, p_it.id_owner, p_it.attachments.size());
        }

        uncompressed_size = (uint32_t)raw.size();
        item_count = (uint32_t)profile_items.size();
        
        printf("[89] BuildPacketBodyFromProfile: items=%u, raw_size=%u bytes\n", 
               item_count, uncompressed_size);
        
        std::ofstream f_raw("cache/89_TestPlayer_raw.bin", std::ios::binary);
        if (f_raw.is_open()) {
            f_raw.write((char*)&item_count, 4);
            f_raw.write((char*)&uncompressed_size, 4);
            f_raw.write((char*)raw.data(), uncompressed_size);
            f_raw.close();
        }
        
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
            
            // ===== ИСПРАВЛЕНО: LoadDefaultWeapon теперь принимает 1 аргумент =====
            LoadDefaultWeapon(default_weapon_file);
            weaponMods = default_weapon_mods;  // Копируем в локальную переменную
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