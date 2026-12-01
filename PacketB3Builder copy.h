#pragma once
#include <vector>
#include <map>
#include <string>
#include <fstream>
#include <cstdint>
#include <cstring>
#include <unordered_map>

class PacketB3Builder {
public:
    struct WeaponConfig {
        std::vector<std::string> slots;           // все слоты оружия
        std::vector<uint16_t>    equippedModules; // надетые модули (для 0xB3)
        std::vector<std::pair<std::string,uint16_t>> bindings; // слот→модуль (для 0x89)
    };

    // ===== УТИЛИТЫ ПАРСИНГА =====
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
            if (v == 0 || v > 0xFFFF) return false;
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

    // ===== Загрузка items_default_weapon =====
    // Ключ: weapon_dict_id
    // Значение: WeaponConfig (список слотов + список надетых модулей)
    static bool LoadWeaponConfigs(const char* filename,
                                  std::unordered_map<uint16_t, WeaponConfig>& cfgs) {
        std::ifstream f(filename);
        if (!f.is_open()) {
            printf("[B3] Cannot open %s\n", filename);
            return false;
        }

        std::string header;
        if (!std::getline(f, header)) return false;
        header = StripBOM(header);
        char sep = DetectSep(header);
        auto cols = SplitLine(header, sep);
        if (cols.empty()) return false;

        // cols[0] = id_weapon (пропускаем), cols[1..] = имена слотов
        std::vector<std::string> slotNames;
        for (size_t i = 1; i < cols.size(); i++)
            slotNames.push_back(Trim(cols[i]));

        std::string line;
        size_t n = 0;
        while (std::getline(f, line)) {
            line = StripBOM(line);
            if (Trim(line).empty()) continue;
            auto v = SplitLine(line, sep);
            if (v.empty()) continue;

            uint16_t wid;
            if (!ParseId(v[0], wid)) continue;

            WeaponConfig cfg;
            for (size_t i = 1; i < v.size() && (i - 1) < slotNames.size(); i++) {
                std::string val = Trim(v[i]);
                const std::string& slotName = slotNames[i - 1];

                // Слот есть ВСЕГДА (если колонка существует в заголовке)
                cfg.slots.push_back(slotName);

                uint16_t moduleId;
                if (ParseId(val, moduleId)) {
                    cfg.equippedModules.push_back(moduleId);
                    cfg.bindings.push_back({ slotName, moduleId });   // ← НОВОЕ
                }
            }

            cfgs[wid] = cfg;
            n++;
        }

        printf("[B3] Loaded %zu weapon configs from %s\n", n, filename);
        return true;
    }

    // ===== Сборка пакета 0xB3 =====
    static std::vector<uint8_t> WorkshopData(uint16_t dictId,
                                             const WeaponConfig& cfg) {
        // Подсчёт размера секции слотов
        int slots_size = 0;
        for (auto& s : cfg.slots)
            slots_size += 1 + (int)s.size() + 1;   // len + str + flag(1 байт)

        int size = 2 + 4 + 4 + 4 + slots_size + 4 + 2 * (int)cfg.equippedModules.size();
        std::vector<uint8_t> d(size, 0);

        int o = 0;
        *(uint16_t*)&d[o] = dictId;                          o += 2;   // weapon_dict_id
        *(uint32_t*)&d[o] = 0;                               o += 4;   // value1 (instance_id оружия — передадим отдельно)
        *(uint32_t*)&d[o] = 0;                               o += 4;   // value2
        *(uint32_t*)&d[o] = (uint32_t)cfg.slots.size();      o += 4;   // slot_count

        // Список слотов
        for (auto& s : cfg.slots) {
            uint8_t len = (uint8_t)s.size();
            d[o++] = len;
            memcpy(&d[o], s.c_str(), len);
            o += len;
            d[o++] = 0;   // flag
        }

        // Список надетых модулей
        *(uint32_t*)&d[o] = (uint32_t)cfg.equippedModules.size();  o += 4;
        for (auto m : cfg.equippedModules) {
            *(uint16_t*)&d[o] = m; o += 2;
        }

        d.resize(o);
        return d;
    }

    // ===== Удобная обёртка =====
    static std::vector<uint8_t> Build(uint16_t dictId,
                                      const std::unordered_map<uint16_t, WeaponConfig>& cfgs) {
        auto it = cfgs.find(dictId);
        if (it == cfgs.end()) {
            // Оружие без конфигурации — пустой пакет с нулём слотов
            WeaponConfig empty;
            return WorkshopData(dictId, empty);
        }
        return WorkshopData(dictId, it->second);
    }
};