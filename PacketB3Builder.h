#pragma once
#include <vector>
#include <map>
#include <string>
#include <fstream>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include "ProfileInventory.h"


class PacketB3Builder {
public:
    struct WeaponConfig {
        std::vector<std::string> slots;                           // все слоты оружия
        std::vector<std::pair<std::string, uint32_t>> bindings;   // слот → inst_id модуля
    };

    std::unordered_map<uint16_t, WeaponConfig> defaultConfigs;
    std::vector<uint8_t> compressed;
    uint32_t uncompressed_size = 0;
    bool ready = false;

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
    bool LoadWeaponConfigs(const char* filename) {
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
                const std::string& slotName = slotNames[i - 1];
                cfg.slots.push_back(slotName);
            }

            defaultConfigs[wid] = cfg;
            n++;
        }

        printf("[B3] Loaded %zu weapon configs from %s\n", n, filename);
        return true;
    }

    // ===== Применение операций из пакета 0x60 к профилю =====
    bool ApplyOperations(const uint8_t* buf, int len, std::vector<ProfileItem>& profileItems) {
        if (len < 20) return false;

        uint32_t weaponInstId = *(uint32_t*)(buf + 6);
        uint16_t weaponDictId = *(uint16_t*)(buf + 10);
        uint8_t opCount = buf[12];

        printf("[B3] ApplyOperations: weaponInstId=0x%08X, weaponDictId=0x%04X, ops=%d, len=%d\n",
               weaponInstId, weaponDictId, opCount, len);

        // Находим оружие
        ProfileItem* weapon = nullptr;
        for (auto& item : profileItems) {
            if (item.id_inst == weaponInstId) {
                weapon = &item;
                break;
            }
        }
        
        if (!weapon) {
            printf("[B3] ERROR: Weapon not found!\n");
            return false;
        }

        uint32_t oldModuleInstId = 0;
        uint32_t newModuleInstId = 0;
        uint16_t newModuleDictId = 0;
        std::string targetSlot = "";

        // ===== ОПЕРАЦИЯ 0: всегда начинается с offset 20 =====
        if (opCount >= 1 && len >= 28) {
            oldModuleInstId = *(uint32_t*)(buf + 21);
            uint16_t oldModuleDictId = *(uint16_t*)(buf + 25);
            uint8_t slotLen0 = buf[27];
            
            printf("[B3]   Op[0] at offset 20: oldModuleInst=0x%08X, oldModuleDict=0x%04X, slotLen=%d\n",
                   oldModuleInstId, oldModuleDictId, slotLen0);
        }

        // ===== ОПЕРАЦИИ 1+: выровнены на 16 байт от начала пакета =====
        for (int i = 1; i < opCount; i++) {
            // Выравнивание на 16 байт
            int opOffset = ((20 + i * 12 + 15) / 16) * 16;
            
            // Альтернативный расчёт: каждая операция занимает 16 байт
            opOffset = 20 + i * 16;
            // Но первая операция 12 байт, поэтому:
            opOffset = 32 + (i - 1) * 16;
            
            if (opOffset + 10 > len) break;
            
            // padding(3) + moduleInstId(4) + moduleDictId(2) + slotLen(1)
            uint32_t moduleInstId = *(uint32_t*)(buf + opOffset + 3);
            uint16_t moduleDictId = *(uint16_t*)(buf + opOffset + 7);
            uint8_t slotLen = buf[opOffset + 9];
            
            std::string slotName = "";
            if (slotLen > 0 && opOffset + 10 + slotLen <= len) {
                slotName = std::string((char*)(buf + opOffset + 10), slotLen);
            }
            
            printf("[B3]   Op[%d] at offset %d: moduleInst=0x%08X, moduleDict=0x%04X, slotLen=%d, slot='%s'\n",
                   i, opOffset, moduleInstId, moduleDictId, slotLen, slotName.c_str());
            
            // Если есть имя слота — это операция привязки
            if (slotLen > 0) {
                newModuleInstId = moduleInstId;
                newModuleDictId = moduleDictId;
                targetSlot = slotName;
            } else if (newModuleInstId == 0) {
                newModuleInstId = moduleInstId;
                newModuleDictId = moduleDictId;
            }
        }

        printf("[B3]   Summary: old=0x%08X, new=0x%08X, slot='%s'\n",
               oldModuleInstId, newModuleInstId, targetSlot.c_str());

        // ===== ПРИМЕНЯЕМ ИЗМЕНЕНИЯ =====
        
        // Если имя слота не найдено в операциях — ищем по oldModuleInstId
        std::string slotToUpdate = targetSlot;
        if (slotToUpdate.empty() && oldModuleInstId != 0) {
            for (const auto& att : weapon->attachments) {
                if (att.second == oldModuleInstId) {
                    slotToUpdate = att.first;
                    printf("[B3]   Found slot '%s' by oldModuleInstId\n", slotToUpdate.c_str());
                    break;
                }
            }
        }

        // Удаляем старый модуль
        if (oldModuleInstId != 0) {
            for (auto it = weapon->attachments.begin(); it != weapon->attachments.end(); ) {
                if (it->second == oldModuleInstId) {
                    printf("[B3]   DETACH: removing inst=0x%08X from slot '%s'\n",
                           oldModuleInstId, it->first.c_str());
                    it = weapon->attachments.erase(it);
                } else {
                    ++it;
                }
            }
            for (auto& item : profileItems) {
                if (item.id_inst == oldModuleInstId) {
                    item.id_owner = 0;
                    item.id_qty = 0;
                    break;
                }
            }
        }

        // Добавляем новый модуль
        if (newModuleInstId != 0 && !slotToUpdate.empty()) {
            weapon->attachments[slotToUpdate] = newModuleInstId;
            printf("[B3]   ATTACH: adding inst=0x%08X to slot '%s'\n",
                   newModuleInstId, slotToUpdate.c_str());
            
            for (auto& item : profileItems) {
                if (item.id_inst == newModuleInstId) {
                    item.id_owner = weaponDictId;
                    item.id_qty = 0xFFFFFFFF;
                    break;
                }
            }
        }

        printf("[B3] ApplyOperations complete. Attachments: %zu\n", weapon->attachments.size());
        for (const auto& att : weapon->attachments) {
            printf("[B3]   slot='%s' -> inst=0x%08X\n", att.first.c_str(), att.second);
        }
        
        return true;
    }

    // ===== Сборка и сохранение пакета 0xB3 =====
    bool BuildAndSave(uint16_t weaponDictId, uint32_t weaponInstId,
                      const std::vector<ProfileItem>& profileItems,
                      const std::string& rawPath) {
        
        printf("[B3] BuildAndSave: dictId=0x%04X, instId=0x%08X\n", weaponDictId, weaponInstId);
        printf("[B3] defaultConfigs size=%zu\n", defaultConfigs.size());
        
        const ProfileItem* weapon = nullptr;
        for (const auto& item : profileItems) {
            if (item.id_dict == weaponDictId && item.id_inst == weaponInstId) {
                weapon = &item;
                break;
            }
        }
        
        if (!weapon) {
            printf("[B3] ERROR: Weapon not found in profile!\n");
            return false;
        }

        WeaponConfig cfg;
        auto cfgIt = defaultConfigs.find(weaponDictId);
        if (cfgIt != defaultConfigs.end()) {
            cfg.slots = cfgIt->second.slots;
            printf("[B3] Found config: slots=%zu\n", cfg.slots.size());
        } else {
            printf("[B3] WARNING: No config for dictId=0x%04X\n", weaponDictId);
        }

        for (const auto& att : weapon->attachments) {
            cfg.bindings.push_back({att.first, att.second});
        }
        printf("[B3] Bindings: %zu\n", cfg.bindings.size());

        // Генерируем RAW данные
        std::vector<uint8_t> rawData = WorkshopData(weaponDictId, weaponInstId, cfg, profileItems);
        uncompressed_size = (uint32_t)rawData.size();
        
        printf("[B3] rawData size=%zu\n", rawData.size());

        // Сохраняем RAW кэш
        std::ofstream fRaw(rawPath, std::ios::binary);
        if (fRaw.is_open()) {
            fRaw.write((char*)&uncompressed_size, 4);
            fRaw.write((char*)rawData.data(), uncompressed_size);
            fRaw.close();
            printf("[B3] Saved RAW to %s\n", rawPath.c_str());
        }

        // Пакет B3 НЕ шифруется, просто копируем данные
        compressed = rawData;
        
        ready = true;
        return true;
    }

private:
    // ===== Генерация данных пакета =====
    static std::vector<uint8_t> WorkshopData(uint16_t dictId, uint32_t instId,
                                             const WeaponConfig& cfg,
                                             const std::vector<ProfileItem>& profileItems) {
        printf("[B3] WorkshopData: dictId=0x%04X, slots=%zu, bindings=%zu\n", 
               dictId, cfg.slots.size(), cfg.bindings.size());
        
        int slots_size = 0;
        for (auto& s : cfg.slots)
            slots_size += 1 + (int)s.size() + 1;

        // Считаем реальный размер с учётом валидных привязок
        std::vector<std::pair<uint16_t, uint32_t>> validBindings;
        for (const auto& bind : cfg.bindings) {
            uint16_t modDict = 0;
            for (const auto& item : profileItems) {
                if (item.id_inst == bind.second) {
                    modDict = item.id_dict;
                    break;
                }
            }
            
            if (modDict != 0) {
                validBindings.push_back({modDict, bind.second});
                printf("[B3]   Binding: slot='%s', inst=0x%08X, dict=0x%04X ✓\n",
                       bind.first.c_str(), bind.second, modDict);
            } else {
                printf("[B3]   WARNING: Module inst=0x%08X not found in profile, skipping!\n",
                       bind.second);
            }
        }

        int size = 2 + 4 + 4 + 4 + slots_size + 4 + 6 * (int)validBindings.size();
        printf("[B3] Calculated size=%d, valid bindings=%zu\n", size, validBindings.size());
        
        std::vector<uint8_t> d(size, 0);

        int o = 0;
        *(uint16_t*)&d[o] = dictId;
        *(uint32_t*)&d[o + 2] = instId;
        *(uint32_t*)&d[o + 6] = 0;
        *(uint32_t*)&d[o + 10] = (uint32_t)cfg.slots.size();
        o += 14;

        for (auto& s : cfg.slots) {
            uint8_t len = (uint8_t)s.size();
            d[o++] = len;
            memcpy(&d[o], s.c_str(), len);
            o += len;
            d[o++] = 0;
        }

        *(uint32_t*)&d[o] = (uint32_t)validBindings.size();
        o += 4;

        for (const auto& vb : validBindings) {
            *(uint16_t*)&d[o] = vb.first;   // dict_id
            o += 2;
            *(uint32_t*)&d[o] = vb.second;  // inst_id
            o += 4;
        }

        printf("[B3] Final size=%d\n", o);
        d.resize(o);
        return d;
    }
};