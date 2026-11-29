#pragma once
#include <vector>
#include <unordered_map>
#include <fstream>
#include <sstream>
#include <string>
#include <algorithm>
#include <random>

struct ModifierInfo {
    uint8_t type;
    uint16_t buff;
    uint8_t buff_lvl_max_1;  // единицы
    uint8_t buff_lvl_max_2;  // десятки
    uint8_t buff_lvl_max_3;  // сотни
};

class ModifierGenerator {
private:
    std::unordered_map<uint8_t, std::vector<ModifierInfo>> db;  // type -> list of modifiers
    std::mt19937 rng{std::random_device{}()};

public:
    bool LoadDatabase(const std::string& path) {
        db.clear();
        std::ifstream f(path);
        if (!f.is_open()) return false;

        std::string line;
        if (!std::getline(f, line)) return false;  // header

        char sep = ',';
        if (line.find(';') != std::string::npos) sep = ';';
        else if (line.find('\t') != std::string::npos) sep = '\t';

        int loaded = 0;
        while (std::getline(f, line)) {
            line.erase(0, line.find_first_not_of(" \t\r\n"));
            line.erase(line.find_last_not_of(" \t\r\n") + 1);
            if (line.empty() || line[0] == '#') continue;

            std::vector<std::string> parts;
            std::stringstream ss(line);
            std::string token;
            while (std::getline(ss, token, sep)) {
                token.erase(0, token.find_first_not_of(" \t"));
                token.erase(token.find_last_not_of(" \t") + 1);
                parts.push_back(token);
            }

            if (parts.size() < 5) continue;

            try {
                ModifierInfo mod;
                mod.type = (uint8_t)std::stoul(parts[0], nullptr, 0);
                mod.buff = (uint16_t)std::stoul(parts[1], nullptr, 10);
                mod.buff_lvl_max_1 = (uint8_t)std::stoul(parts[2], nullptr, 10);
                mod.buff_lvl_max_2 = (uint8_t)std::stoul(parts[3], nullptr, 10);
                mod.buff_lvl_max_3 = (uint8_t)std::stoul(parts[4], nullptr, 10);
                
                db[mod.type].push_back(mod);
                loaded++;
            } catch (...) {}
        }

        printf("[MOD] Loaded %d modifiers for %zu types\n", loaded, db.size());
        return loaded > 0;
    }

        // Генерирует N случайных модификаторов для типа предмета
    // existingBuffs - список buff, которые уже установлены на предмете (не должны повторяться)
    std::vector<uint32_t> Generate(uint8_t itemType, int count, const std::vector<uint16_t>& existingBuffs = {}) {
        std::vector<uint32_t> result;
        
        auto it = db.find(itemType);
        if (it == db.end() || it->second.empty()) {
            printf("[MOD] ERROR: No modifiers for type %d\n", itemType);
            return result;
        }

        const auto& allMods = it->second;
        
        // Фильтруем: исключаем уже установленные buff
        std::vector<const ModifierInfo*> available;
        for (const auto& mod : allMods) {
            if (std::find(existingBuffs.begin(), existingBuffs.end(), mod.buff) == existingBuffs.end()) {
                available.push_back(&mod);
            }
        }

        if (available.size() < count) {
            printf("[MOD] WARNING: Only %zu buffs available (need %d)\n", available.size(), count);
        }

        // Перемешиваем
        std::shuffle(available.begin(), available.end(), rng);

        // Берём первые count (или сколько есть)
        int toGenerate = (std::min)((int)available.size(), count);
        std::vector<uint16_t> usedBuffs;

        for (int i = 0; i < toGenerate; i++) {
            const auto& mod = *available[i];
            
            // Защита от повторов в самом списке
            if (std::find(usedBuffs.begin(), usedBuffs.end(), mod.buff) != usedBuffs.end()) {
                continue;
            }
            
            std::uniform_int_distribution<int> d1(0, mod.buff_lvl_max_1);
            std::uniform_int_distribution<int> d2(0, mod.buff_lvl_max_2);
            std::uniform_int_distribution<int> d3(0, mod.buff_lvl_max_3);
            
            int level = d3(rng) * 100 + d2(rng) * 10 + d1(rng);
            uint32_t fullId = ((uint32_t)level << 16) | mod.buff;
            result.push_back(fullId);
            usedBuffs.push_back(mod.buff);
            
            printf("[MOD] Generated: type=%d, buff=%d, level=%d, fullId=0x%08X\n",
                   mod.type, mod.buff, level, fullId);
        }
        
        return result;
    }

    // Генерирует опции для конкретного buff (реролл)
    std::vector<uint32_t> GenerateForBuff(uint8_t itemType, uint16_t buff, int count = 3) {
        std::vector<uint32_t> result;
        auto it = db.find(itemType);
        if (it == db.end()) return result;

        for (const auto& mod : it->second) {
            if (mod.buff == buff) {
                for (int i = 0; i < count; i++) {
                    std::uniform_int_distribution<int> d1(0, mod.buff_lvl_max_1);
                    std::uniform_int_distribution<int> d2(0, mod.buff_lvl_max_2);
                    std::uniform_int_distribution<int> d3(0, mod.buff_lvl_max_3);
                    int level = d3(rng) * 100 + d2(rng) * 10 + d1(rng);
                    uint32_t fullId = ((uint32_t)level << 16) | mod.buff;
                    result.push_back(fullId);
                    printf("[MOD] Reroll option: buff=%d, level=%d, fullId=0x%08X\n",
                           mod.buff, level, fullId);
                }
                break;
            }
        }
        return result;
    }

        // Генерирует опции для реролла: 3 buff с разными уровнями
    // currentBuff - buff, который рероллим (МОЖЕТ появиться в списке)
    // otherBuffs - buff из других слотов (НЕ должны появляться)
    std::vector<uint32_t> GenerateRerollOptions(uint8_t itemType, uint16_t currentBuff, int count, const std::vector<uint16_t>& otherBuffs = {}) {
        std::vector<uint32_t> result;
        auto it = db.find(itemType);
        if (it == db.end() || it->second.empty()) {
            printf("[MOD] ERROR: No modifiers for type %d\n", itemType);
            return result;
        }

        const auto& allMods = it->second;
        
        // Фильтруем: исключаем buff из других слотов (currentBuff НЕ исключаем!)
        std::vector<const ModifierInfo*> available;
        for (const auto& mod : allMods) {
            if (std::find(otherBuffs.begin(), otherBuffs.end(), mod.buff) == otherBuffs.end()) {
                available.push_back(&mod);
            }
        }

        if (available.size() < count) {
            printf("[MOD] WARNING: Only %zu buffs available (need %d)\n", available.size(), count);
        }

        // Перемешиваем
        std::shuffle(available.begin(), available.end(), rng);

        // Берём первые count (или сколько есть)
        int toGenerate = (std::min)((int)available.size(), count);
        std::vector<uint16_t> usedBuffs;

        for (int i = 0; i < toGenerate; i++) {
            const auto& mod = *available[i];
            
            // Защита от повторов в самом списке
            if (std::find(usedBuffs.begin(), usedBuffs.end(), mod.buff) != usedBuffs.end()) {
                continue;
            }
            
            std::uniform_int_distribution<int> d1(0, mod.buff_lvl_max_1);
            std::uniform_int_distribution<int> d2(0, mod.buff_lvl_max_2);
            std::uniform_int_distribution<int> d3(0, mod.buff_lvl_max_3);
            
            int level = d3(rng) * 100 + d2(rng) * 10 + d1(rng);
            uint32_t fullId = ((uint32_t)level << 16) | mod.buff;
            result.push_back(fullId);
            usedBuffs.push_back(mod.buff);
            
            printf("[MOD] Reroll option: buff=%d (current=%d), level=%d, fullId=0x%08X\n",
                   mod.buff, currentBuff, level, fullId);
        }
        
        return result;
    }

    bool HasModifiers(uint8_t itemType) const {
        auto it = db.find(itemType);
        return it != db.end() && !it->second.empty();
    }
};