#pragma once
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <cstdint>
#include <iomanip>
#include <cstdio>
#include <unordered_map>
#include "ModuleGenerator.h" // Подключаем наш генератор модулей
#include "ProfileJson.h"

// Структура, точно соответствующая твоей CSV базе
struct ProfileItem {
    uint32_t id_inst;
    uint32_t id_qty;
    uint16_t id_owner;
    uint16_t id_dict;
    uint16_t id_camodict;
    uint8_t  unk_14;
    uint8_t  unk_15;
    uint8_t  modifier_count;
    uint32_t id_rar;
    uint32_t id_mod_1;
    uint32_t id_mod_2;
    uint32_t id_mod_3;
    uint8_t  unk_3;
    uint8_t  unk_4;
    uint8_t  unk_5;

    // НОВОЕ: привязки (имя слота → inst_id модуля)
    std::unordered_map<std::string, uint32_t> attachments;

    ProfileItem() : id_inst(0), id_qty(0), id_owner(0), id_dict(0), id_camodict(0),
                    unk_14(0), unk_15(0), modifier_count(0), id_rar(0),
                    id_mod_1(0), id_mod_2(0), id_mod_3(0),
                    unk_3(0), unk_4(0), unk_5(0) {}
};

struct SlotMod {
    std::string slot;
    uint16_t dict;
};

class ProfileInventory {
private:
    std::string player_name;
    std::string csv_path;
    std::vector<ProfileItem> items;
    uint32_t item_index;
    char separator = ',';  // ← НОВОЕ: разделитель CSV

    // Помощник для парсинга HEX строки (обрабатывает "0x..." и "-" как 0)
    static uint32_t ParseHex(const std::string& s) {
        if (s.empty() || s == "-") return 0;
        try {
            size_t pos = 0;
            return static_cast<uint32_t>(std::stoul(s, &pos, 16));
        } catch (...) {
            return 0;
        }
    }

    static std::string ToHex(uint32_t val, int width = 8) {
        std::stringstream ss;
        ss << "0x" << std::setfill('0') << std::setw(width) << std::hex << val;
        return ss.str();
    }
    
    static std::string ToHex16(uint16_t val) {
        std::stringstream ss;
        ss << "0x" << std::setfill('0') << std::setw(4) << std::hex << val;
        return ss.str();
    }
    

public:
    ProfileInventory(const std::string& p_name, uint32_t start_inst = 0x2710) 
        : player_name(p_name), item_index(start_inst) {
        
        std::string dir = "base/accounts/" + player_name;
        std::filesystem::create_directories(dir);
        csv_path = dir + "/" + player_name + "_profile_inventory.csv";
        
        //Load();
    }
    
    // Поиск dict_id по inst_id (критично для пакета 0x45)
    uint16_t GetDictByInst(uint32_t inst_id) const {
        for (const auto& item : items) {
            if (item.id_inst == inst_id) return item.id_dict;
        }
        return 0;
    }

    void Init() {
        Load();
    }

    // Очистка файла items_list.txt после обработки
    static void ClearItemsListFile(const std::string& filename) {
        std::ofstream f(filename, std::ios::trunc);
        if (f.is_open()) {
            f.close();
            printf("[PROFILE] Cleared items list file: %s\n", filename.c_str());
        }
    }

    // ===== ГЕНЕРАЦИЯ inst_id ПО ПАТТЕРНУ =====
    uint32_t GenerateInstId() {
        uint32_t block = 0x27 + (item_index / 240);
        uint32_t offset = 0x10 + (item_index % 240);
        item_index++;
        return (block << 8) | offset;
    }

    std::string GetJSONPath() const {
        std::string p = GetCSVPath();
        size_t dot = p.find_last_of('.');
        if (dot != std::string::npos) p = p.substr(0, dot);
        return p + ".json";
    }

    // Загрузка из CSV
    bool Load() {
        uint32_t idx = 0;
        if (pjson::Load(GetJSONPath(), items, idx)) {
            item_index = idx;
            return true;                 // было return;
        }
        
        items.clear();
        printf("[PROFILE] Loading from: %s\n", csv_path.c_str());

        std::ifstream f(csv_path);
        if (!f.is_open()) {
            printf("[PROFILE] File not found, starting with empty inventory\n");
            return false;
        }

        std::string line;
        if (!std::getline(f, line)) return false;

        separator = ',';
        if (line.find(';') != std::string::npos) separator = ';';
        else if (line.find('\t') != std::string::npos) separator = '\t';

        std::vector<std::string> headers;
        {
            std::stringstream ss(line);
            std::string token;
            while (std::getline(ss, token, separator)) {
                token.erase(0, token.find_first_not_of(" \t\r\n"));
                token.erase(token.find_last_not_of(" \t\r\n") + 1);
                headers.push_back(token);
            }
        }

        int att_count_col = -1;
        std::unordered_map<int, std::string> slot_cols;
        for (int i = 0; i < (int)headers.size(); i++) {
            if (headers[i] == "attachment_count") {
                att_count_col = i;
            } else if (headers[i] == "fire_point" || headers[i] == "aim" ||
                    headers[i] == "body_aim" || headers[i] == "charging_handle" ||
                    headers[i] == "scope_dovetail" || headers[i] == "pistolgrip" ||
                    headers[i] == "forend" || headers[i] == "mag" ||
                    headers[i] == "m24x15_muzzle") {
                slot_cols[i] = headers[i];
            }
        }

        printf("[PROFILE] Header: %s\n", line.c_str());
        printf("[PROFILE] Detected separator: '%c', attachment columns: %zu\n",
            separator, slot_cols.size());

        uint32_t max_index = 0;
        int loaded = 0;

        while (std::getline(f, line)) {
            line.erase(0, line.find_first_not_of(" \t\r\n"));
            line.erase(line.find_last_not_of(" \t\r\n") + 1);
            if (line.empty()) continue;

            std::stringstream ss(line);
            std::string token;
            std::vector<std::string> tokens;
            while (std::getline(ss, token, separator)) {
                token.erase(0, token.find_first_not_of(" \t\r\n"));
                token.erase(token.find_last_not_of(" \t\r\n") + 1);
                tokens.push_back(token);
            }

            if (tokens.size() < 15) continue;

            ProfileItem it;
            it.id_inst       = ParseHex(tokens[0]);
            it.id_qty        = ParseHex(tokens[1]);
            it.id_owner      = (uint16_t)ParseHex(tokens[2]);
            it.id_dict       = (uint16_t)ParseHex(tokens[3]);
            it.id_camodict   = (uint16_t)ParseHex(tokens[4]);
            it.unk_14        = (uint8_t)ParseHex(tokens[5]);
            it.unk_15        = (uint8_t)ParseHex(tokens[6]);
            it.modifier_count= (uint8_t)ParseHex(tokens[7]);
            it.id_rar        = ParseHex(tokens[8]);
            it.id_mod_1      = ParseHex(tokens[9]);
            it.id_mod_2      = ParseHex(tokens[10]);
            it.id_mod_3      = ParseHex(tokens[11]);
            it.unk_3         = (uint8_t)ParseHex(tokens[12]);
            it.unk_4         = (uint8_t)ParseHex(tokens[13]);
            it.unk_5         = (uint8_t)ParseHex(tokens[14]);

            if (att_count_col >= 0 && att_count_col < (int)tokens.size()) {
                for (auto& sc : slot_cols) {
                    if (sc.first < (int)tokens.size()) {
                        const std::string& val = tokens[sc.first];
                        if (val != "-" && !val.empty()) {
                            uint32_t att_inst = ParseHex(val);
                            if (att_inst != 0) {
                                it.attachments[sc.second] = att_inst;
                            }
                        }
                    }
                }
            }

            items.push_back(it);
            loaded++;

            uint32_t block = (it.id_inst >> 8) & 0xFFFF;
            uint32_t offset = it.id_inst & 0xFF;
            if (block >= 0x27 && offset >= 0x10) {
                uint32_t idx = (block - 0x27) * 240 + (offset - 0x10);
                if (idx >= max_index) max_index = idx + 1;
            }
        }

        // ===== СИНХРОНИЗАЦИЯ ВЫНЕСЕНА НАРУЖИ (выполняется ОДИН раз) =====
        for (auto& weapon : items) {
            if (weapon.attachments.empty()) continue;
            for (const auto& att : weapon.attachments) {
                uint32_t modInstId = att.second;
                for (auto& mod : items) {
                    if (mod.id_inst == modInstId) {
                        mod.id_qty = 0xFFFFFFFF;
                        mod.id_owner = (uint16_t)(weapon.id_inst & 0x0000);  // ← instId, не dictId
                        printf("[PROFILE]   Synced module inst=0x%08X: owner=0x%04X (weapon inst) slot='%s'\n",
                            modInstId, mod.id_owner, att.first.c_str());
                        break;
                    }
                }
            }
        }

        item_index = max_index;
        printf("[PROFILE] Loaded %d items, item_index=%u\n", loaded, item_index);
        return loaded > 0;
    }
    

    // Сохранение в CSV
    bool Save() const {
        pjson::Save(GetJSONPath(), items, item_index);
        std::ofstream f(csv_path, std::ios::trunc);
        if (!f.is_open()) {
            printf("[PROFILE] ERROR: Cannot open %s for writing\n", csv_path.c_str());
            return false;
        }

        // Заголовок с новыми столбцами привязок
        f << "id_inst;id_qty;id_owner;id_dict;id_camodict;unk_14;unk_15;"
             "modifier_count;id_rar;id_mod_1;id_mod_2;id_mod_3;unk_3;unk_4;unk_5;"
             "attachment_count;fire_point;aim;body_aim;charging_handle;"
             "scope_dovetail;pistolgrip;forend;mag;m24x15_muzzle\n";

        // Список известных слотов (для записи в фиксированном порядке)
        static const char* slot_names[] = {
            "fire_point", "aim", "body_aim", "charging_handle",
            "scope_dovetail", "pistolgrip", "forend", "mag", "m24x15_muzzle"
        };
        const int slot_count = 9;

        for (const auto& it : items) {
            f << ToHex(it.id_inst) << ";"
              << ToHex(it.id_qty) << ";"
              << ToHex(it.id_owner) << ";"
              << ToHex(it.id_dict) << ";"
              << ToHex(it.id_camodict) << ";"
              << ToHex(it.unk_14, 2) << ";"
              << ToHex(it.unk_15, 2) << ";"
              << ToHex(it.modifier_count, 2) << ";"
              << ToHex(it.id_rar) << ";"
              << ToHex(it.id_mod_1) << ";"
              << ToHex(it.id_mod_2) << ";"
              << (it.id_mod_3 == 0 ? "-" : ToHex(it.id_mod_3)) << ";"
              << ToHex(it.unk_3, 2) << ";"
              << ToHex(it.unk_4, 2) << ";"
              << ToHex(it.unk_5, 2) << ";";

            // attachment_count
            f << ToHex((uint32_t)it.attachments.size(), 2) << ";";

            // Значения привязок для каждого известного слота
            for (int i = 0; i < slot_count; i++) {
                auto att_it = it.attachments.find(slot_names[i]);
                if (att_it != it.attachments.end() && att_it->second != 0) {
                    f << ToHex(att_it->second);
                } else {
                    f << "-";
                }
                if (i < slot_count - 1) f << ";";
            }
            f << "\n";
        }

        printf("[PROFILE] Saved %zu items to %s\n", items.size(), csv_path.c_str());
        return true;
    }
    
    // Добавление предмета из items_list.txt с авто-генерацией
        void AddItemFromList(uint16_t dict_id, uint8_t item_type, ModuleGenerator& mod_gen,
                         const std::unordered_map<uint16_t, std::vector<SlotMod>>& default_mods) {
        ProfileItem it;
        it.id_inst = GenerateInstId();
        it.id_dict = dict_id;
        it.id_camodict = dict_id;
        it.unk_14 = 0x00; it.unk_15 = 0x00;
        it.unk_3 = 0x00; it.unk_4 = 0x00; it.unk_5 = 0x00;

        if (item_type == 43) { // Модуль
            it.id_qty = 0x00000000;
            it.id_owner = 0x0000;
            
            GeneratedModule gen_mod = mod_gen.Generate(dict_id);
            
            printf("[GEN DEBUG] dict=0x%04X, type=43, generated mods: %zu\n", 
                   dict_id, gen_mod.modifiers.size());
            
            it.modifier_count = static_cast<uint8_t>(1 + gen_mod.modifiers.size());
            it.id_rar = (static_cast<uint32_t>(gen_mod.rarity) << 16) | 0x0138;
            
            it.id_mod_1 = gen_mod.modifiers.size() > 0 ? gen_mod.modifiers[0] : 0;
            it.id_mod_2 = gen_mod.modifiers.size() > 1 ? gen_mod.modifiers[1] : 0;
            it.id_mod_3 = gen_mod.modifiers.size() > 2 ? gen_mod.modifiers[2] : 0;
            
            printf("[PROFILE] Generated Module 0x%04X (Inst: 0x%08X, Rarity: %d)\n", 
                   dict_id, it.id_inst, gen_mod.rarity);
        } else {
            // Оружие или другой предмет
            it.id_qty = 0x00000000;
            it.id_owner = 0x0000;
            it.modifier_count = 0;
            it.id_rar = 0;
            it.id_mod_1 = 0; it.id_mod_2 = 0; it.id_mod_3 = 0;
            
            printf("[PROFILE] Added Item 0x%04X (Inst: 0x%08X, type=%d)\n", 
                   dict_id, it.id_inst, item_type);
        }

        items.push_back(it);

        // ===== ЕСЛИ ЭТО ОРУЖИЕ, ДОБАВЛЯЕМ DEFAULT МОДУЛИ =====
        // Проверяем, есть ли для этого dict default модули
        if (default_mods.find(dict_id) != default_mods.end()) {
            AddDefaultModulesForWeapon(dict_id, it.id_inst, default_mods);
        }

        Save();
    }
    
        // Добавление default модулей для оружия
    void AddDefaultModulesForWeapon(uint16_t weapon_dict, uint32_t weapon_inst,
                                    const std::unordered_map<uint16_t, std::vector<SlotMod>>& default_mods) {
        auto it = default_mods.find(weapon_dict);
        if (it == default_mods.end() || it->second.empty()) return;

        printf("[PROFILE] Adding %zu default modules for weapon 0x%04X\n",
            it->second.size(), weapon_dict);

        // ===== РЕЗЕРВИРУЕМ МЕСТО, чтобы вектор не реаллоцировался =====
        items.reserve(items.size() + it->second.size() + 1);

        for (const auto& bind : it->second) {
            ProfileItem mod;
            mod.id_inst = GenerateInstId();
            mod.id_qty = 0xFFFFFFFF;
            mod.id_owner = 0;  // ← ИСПРАВЛЕНО: instId оружия
            mod.id_dict = bind.dict;
            mod.id_camodict = bind.dict;
            mod.unk_14 = 0x00; mod.unk_15 = 0x00;
            mod.modifier_count = 0;
            mod.id_rar = 0;
            mod.id_mod_1 = 0; mod.id_mod_2 = 0; mod.id_mod_3 = 0;
            mod.unk_3 = 0x00; mod.unk_4 = 0x00; mod.unk_5 = 0x00;

            items.push_back(mod);

            // ===== ИЩЕМ ОРУЖИЕ ПОСЛЕ КАЖДОГО push_back (безопасно) =====
            for (auto& item : items) {
                if (item.id_inst == weapon_inst) {
                    item.attachments[bind.slot] = mod.id_inst;
                    break;
                }
            }

            printf("[PROFILE]   -> Module dict=0x%04X, inst=0x%08X, slot='%s'\n",
                mod.id_dict, mod.id_inst, bind.slot.c_str());
        }
    }

    std::vector<ProfileItem>& GetItems() { return items; }
    const std::vector<ProfileItem>& GetItems() const { return items; }
    std::string GetCSVPath() const { return csv_path; }
    
    // Получение времени последнего изменения файла для проверки кэша
    std::filesystem::file_time_type GetLastWriteTime() const {
        return std::filesystem::last_write_time(csv_path);
    }
};