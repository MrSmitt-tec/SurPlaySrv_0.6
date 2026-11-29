#pragma once
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <cstdint>
#include <random>
#include <cmath>
#include <algorithm>

// Структура одной строки из CSV
struct ModConfig {
    uint16_t type;
    uint16_t id_mod;
    uint16_t buff;
    uint8_t  buff_lvl_max;
    uint16_t debuff;
    uint8_t  debuff_lvl_max;
    uint16_t attach;
    uint8_t  attach_lvl;
};

// Результат генерации одного модуля
struct GeneratedModule {
    uint16_t dict_id;
    uint32_t inst_id;
    uint8_t  rarity; // 1..5 (цвет)
    std::vector<uint32_t> modifiers; // Готовые hex-значения модификаторов (без цвета)
};

class ModuleGenerator {
private:
    std::vector<ModConfig> configs;
    std::mt19937 rng;
    uint32_t next_inst_id;

    int RandomInt(int min, int max) {
        if (min > max) std::swap(min, max);
        std::uniform_int_distribution<int> dist(min, max);
        return dist(rng);
    }

    // Упаковка: (уровень << 16) | id
    uint32_t PackMod(uint16_t id, uint8_t lvl) {
        if (id == 0) return 0;
        return (static_cast<uint32_t>(lvl) << 16) | id;
    }

public:
    ModuleGenerator(uint32_t start_inst_id = 0x10000) : next_inst_id(start_inst_id) {
        rng.seed(std::random_device()());
    }

    // Загрузка базы из CSV
    bool LoadDatabase(const std::string& filename) {
        std::ifstream f(filename);
        if (!f.is_open()) return false;

        std::string line;
        std::getline(f, line); // Пропускаем заголовок

        while (std::getline(f, line)) {
            if (line.empty()) continue;
            
            // Простой парсинг CSV (разделитель запятая или точка с запятой)
            char sep = (line.find(';') != std::string::npos) ? ';' : ',';
            std::stringstream ss(line);
            std::string token;
            std::vector<std::string> tokens;
            
            while (std::getline(ss, token, sep)) {
                // Убираем пробелы и \r
                token.erase(0, token.find_first_not_of(" \t\r\n"));
                token.erase(token.find_last_not_of(" \t\r\n") + 1);
                tokens.push_back(token);
            }

            if (tokens.size() >= 8) {
                ModConfig cfg;
                cfg.type = static_cast<uint16_t>(std::stoul(tokens[0]));
                cfg.id_mod = static_cast<uint16_t>(std::stoul(tokens[1], nullptr, 16)); // hex
                cfg.buff = static_cast<uint16_t>(std::stoul(tokens[2]));
                cfg.buff_lvl_max = static_cast<uint8_t>(std::stoul(tokens[3]));
                cfg.debuff = static_cast<uint16_t>(std::stoul(tokens[4]));
                cfg.debuff_lvl_max = static_cast<uint8_t>(std::stoul(tokens[5]));
                cfg.attach = static_cast<uint16_t>(std::stoul(tokens[6]));
                cfg.attach_lvl = static_cast<uint8_t>(std::stoul(tokens[7]));
                
                configs.push_back(cfg);
            }
        }
        return !configs.empty();
    }

    // Генерация одного модуля по dict_id
    GeneratedModule Generate(uint16_t target_dict_id) {
        GeneratedModule result;
        result.dict_id = target_dict_id;
        result.inst_id = next_inst_id++;
        result.rarity = 1;

        // Фильтруем конфигурации для нужного dict_id
        std::vector<ModConfig> valid_configs;
        for (const auto& cfg : configs) {
            if (cfg.id_mod == target_dict_id) {
                valid_configs.push_back(cfg);
            }
        }

        if (valid_configs.empty()) {
            // Fallback: если не нашли, создаём пустой зелёный модуль
            return result;
        }

        // 1. Случайный выбор строки конфигурации
        const ModConfig& cfg = valid_configs[RandomInt(0, valid_configs.size() - 1)];

        // 2. Генерация уровней
        uint8_t buff_lvl = (cfg.buff > 0) ? RandomInt(0, cfg.buff_lvl_max) : 0;
        uint8_t debuff_lvl = (cfg.debuff > 0) ? RandomInt(0, cfg.debuff_lvl_max) : 0;

        // 3. Упаковка в hex и фильтрация нулевых
        uint32_t mod_buff = PackMod(cfg.buff, buff_lvl);
        uint32_t mod_debuff = PackMod(cfg.debuff, debuff_lvl);
        uint32_t mod_attach = PackMod(cfg.attach, cfg.attach_lvl);

        if (mod_buff > 0) result.modifiers.push_back(mod_buff);
        if (mod_debuff > 0) result.modifiers.push_back(mod_debuff);
        if (mod_attach > 0) result.modifiers.push_back(mod_attach);

        // 4. Расчёт редкости (цветности) по твоей формуле
        float buff_score = 0.0f;
        float debuff_score = 0.0f;
        int valid_scores = 0;

        if (cfg.buff > 0 && cfg.buff_lvl_max > 0) {
            buff_score = (static_cast<float>(buff_lvl) / cfg.buff_lvl_max) * 100.0f;
            valid_scores++;
        }

        if (cfg.debuff > 0 && cfg.debuff_lvl_max > 0) {
            debuff_score = (static_cast<float>(debuff_lvl) / cfg.debuff_lvl_max) * 100.0f;
            valid_scores++;
        }

        float avg_score = 0.0f;
        if (valid_scores > 0) {
            avg_score = (buff_score + debuff_score) / valid_scores;
        }

        // Делим на 20 и сокращаем в меньшую сторону (floor)
        int rarity_calc = static_cast<int>(std::floor(avg_score / 20.0f));
        
        // Ограничиваем диапазон 1..5 (серых не бывает)
        if (rarity_calc < 1) rarity_calc = 1;
        if (rarity_calc > 5) rarity_calc = 5;

        result.rarity = static_cast<uint8_t>(rarity_calc);

        return result;
    }

    // Массовая генерация
    std::vector<GeneratedModule> GenerateBatch(uint16_t dict_id, size_t count) {
        std::vector<GeneratedModule> batch;
        batch.reserve(count);
        for (size_t i = 0; i < count; i++) {
            batch.push_back(Generate(dict_id));
        }
        return batch;
    }
};