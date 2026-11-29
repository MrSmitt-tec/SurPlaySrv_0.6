// ===== Packet83Builder.h =====
#pragma once
#include <vector>
#include <cstdint>
#include <cstring>

class Packet83Builder 
{
public:
    // 0x83/'E'/7 — подтверждение действия с инвентарём
    static std::vector<uint8_t> EquipConfirm(uint32_t instId, uint8_t action) {
        std::vector<uint8_t> d(12);
        d[0]  = 0x45;   // sub-type 'E'
        d[1]  = 0x07;   // case 7
        d[2]  = action;  // 1=equip, 2=unequip
        d[3]  = instId & 0xFF;
        d[4]  = (instId >> 8) & 0xFF;
        d[5]  = (instId >> 16) & 0xFF;
        d[6]  = (instId >> 24) & 0xFF;
        d[7]  = 0;  // mod_count = 0
        d[8]  = 0;
        d[9]  = 0;
        d[10] = 0;
        d[11] = 0;
        return d;
    }

    // Packet83Builder — новый метод
    static std::vector<uint8_t> EquipConfirmV16(uint32_t instId, uint16_t dictId, uint8_t action) {
        std::vector<uint8_t> d(10);
        d[0] = 0x45;   // sub-type 'E'
        d[1] = 0x10;   // case 16 (не ищет в инвентаре)
        d[2] = action;  // 1=equip, 2=unequip
        d[3] = instId & 0xFF;
        d[4] = (instId >> 8) & 0xFF;
        d[5] = (instId >> 16) & 0xFF;
        d[6] = (instId >> 24) & 0xFF;
        d[7] = dictId & 0xFF;
        d[8] = (dictId >> 8) & 0xFF;
        d[9] = 0x00;
        return d;
    }

    static std::vector<uint8_t> ReceiveItem(uint32_t instId, uint32_t qty, 
                                        uint16_t owner, uint16_t dictId) {
        std::vector<uint8_t> p;
        p.push_back(0x0A);  // sub-action=10
        p.push_back(0x01);  // count=1
        p.push_back(0x00);  // flag=0
        
        // Данные предмета
        p.push_back(instId & 0xFF); p.push_back((instId >> 8) & 0xFF);
        p.push_back((instId >> 16) & 0xFF); p.push_back((instId >> 24) & 0xFF);
        
        p.push_back(qty & 0xFF); p.push_back((qty >> 8) & 0xFF);
        p.push_back((qty >> 16) & 0xFF); p.push_back((qty >> 24) & 0xFF);
        
        p.push_back(owner & 0xFF); p.push_back((owner >> 8) & 0xFF);
        p.push_back(dictId & 0xFF); p.push_back((dictId >> 8) & 0xFF);
        
        p.push_back(dictId & 0xFF); p.push_back((dictId >> 8) & 0xFF);
        p.push_back(0x00); p.push_back(0x00);
        
        // modifier_count=0, camouflage_count=0, attachment_count=0
        p.push_back(0x00);
        p.push_back(0x00);
        p.push_back(0x00);
        
        // Дополнительные DWORD+BYTE в конце
        p.push_back(0x00); p.push_back(0x00); p.push_back(0x00); p.push_back(0x00);
        p.push_back(0x00);
        
        return p;
    }


    // 0x83/'H'/5 — форсированное обновление модели
    static std::vector<uint8_t> ForceModelUpdate() {
        return { 0x48, 0x05, 0x00 };  // 'H', action=5, flag=0
    }

    
        // 0x83/'E'/7 — обновление инвентаря
    static std::vector<uint8_t> InventoryRefresh(uint32_t instId) {
        std::vector<uint8_t> p = { 0x45, 0x07, 0x00 };  // 'E', sub-action=7, action=0
        p.push_back(instId & 0xFF);
        p.push_back((instId >> 8) & 0xFF);
        p.push_back((instId >> 16) & 0xFF);
        p.push_back((instId >> 24) & 0xFF);
        uint32_t count = 0;
        p.push_back(count & 0xFF);
        p.push_back((count >> 8) & 0xFF);
        p.push_back((count >> 16) & 0xFF);
        p.push_back((count >> 24) & 0xFF);
        return p;
    }

        // ===== 0x83 'E'/16 — окно выбора модификатора (создание) =====
    static std::vector<uint8_t> CraftOptions(uint32_t instId, const std::vector<uint32_t>& mods) {
        std::vector<uint8_t> p;
        p.push_back(0x45); // 'E'
        p.push_back(16);   // case 16
        p.push_back(1);    // result = успех
        Push32(p, instId);
        p.push_back((uint8_t)mods.size());
        for (uint32_t m : mods) Push32(p, m);
        return p;
    }

    // ===== 0x83 'E'/5 — окно реролла модификатора =====
    static std::vector<uint8_t> RerollOptions(uint32_t instId, const std::vector<uint32_t>& mods) {
        std::vector<uint8_t> p;
        p.push_back(0x45); // 'E'
        p.push_back(5);    // case 5
        Push32(p, instId);
        for (uint32_t m : mods) Push32(p, m);
        return p;
    }

    // ===== 0x83 'E'/7 — применить модификатор (успех) =====
    static std::vector<uint8_t> ApplyModifier(uint32_t instId, uint32_t mod) {
        std::vector<uint8_t> p;
        p.push_back(0x45); // 'E'
        p.push_back(7);    // case 7
        p.push_back(1);    // result = успех
        Push32(p, instId);
        Push32(p, 1);      // count = 1
        Push32(p, mod);
        return p;
    }

    // ===== 0x83 'E'/7 — неудача =====
    static std::vector<uint8_t> CraftFailed(uint32_t instId) {
        std::vector<uint8_t> p;
        p.push_back(0x45); // 'E'
        p.push_back(7);    // case 7
        p.push_back(0);    // result = 0 (возможно "неудача")
        Push32(p, instId);
        Push32(p, 0);      // count DWORD = 0 (пустой список!)
        return p;
    }
    
    // Неудача крафта/реролла: result + пустой список (count DWORD = 0)
    static std::vector<uint8_t> CraftFailedResult(uint32_t instId) {
        std::vector<uint8_t> p;
        p.push_back(0x45); // 'E'
        p.push_back(7);    // case 7
        p.push_back(0x00); // Код результата (3, 4, 5 и т.д.)
        Push32(p, instId);
        Push32(p, 0);      // count DWORD = 0 (пустой список новых модификаторов)
        return p;
    }

    // Показать подсказку/ошибку внутри окна мастерской
    static std::vector<uint8_t> ShowWorkshopHint(const char* key) {
        std::vector<uint8_t> p;
        p.push_back('H');    // subType 'H'
        p.push_back(0x06);   // case 6 (из sub_200191F00, который вызывает root.show_workshop_hint или похожее)
        p.push_back(0x00);   // flag
        
        // Ключ локализации (до 128 байт, 0-terminated)
        size_t len = strlen(key);
        if (len > 127) len = 127;
        for (size_t i = 0; i < len; i++) {
            p.push_back((uint8_t)key[i]);
        }
        for (size_t i = len; i < 128; i++) {
            p.push_back(0);
        }
        
        return p;
    }

    // Установить текст предупреждения в мастерской
    static std::vector<uint8_t> SetWorkshopWarning(const char* key) {
        std::vector<uint8_t> p;
        p.push_back('H');    // subType
        p.push_back(0x06);   // case 6
        p.push_back(0x00);   // flag
        
        // Ключ локализации (до 128 байт)
        size_t len = strlen(key);
        if (len > 127) len = 127;
        for (size_t i = 0; i < len; i++) p.push_back((uint8_t)key[i]);
        for (size_t i = len; i < 128; i++) p.push_back(0);
        
        return p;
    }

        // Case 3 с кастомным param (вместо 0 передаём 1)
    static std::vector<uint8_t> UnlockState5WithParam(uint32_t instId, uint8_t param) {
        std::vector<uint8_t> p;
        p.push_back(0x45); // 'E'
        p.push_back(3);    // case 3
        Push32(p, instId);
        p.push_back(param); // ← добавляем param в конец пакета
        return p;
    }

    // Неудача через case 16 (окно создания): result + пустой список (count BYTE = 0)
    static std::vector<uint8_t> RerollEmpty(uint32_t instId) {
        std::vector<uint8_t> p;
        p.push_back(0x45); // 'E'
        p.push_back(16);   // case 16
        p.push_back(0);    // result = 0
        Push32(p, instId);
        p.push_back(0);    // count BYTE = 0 (не DWORD!)
        return p;
    }


    // Обновление предмета (sub_200192C90, case 'F')
    static std::vector<uint8_t> UpdateItem(uint32_t instId, uint16_t dictId, const std::vector<uint32_t>& mods) {
        std::vector<uint8_t> p;
        p.push_back('F');    // subType 'F'
        
        // Формат: count BYTE, затем массив предметов
        p.push_back(1);      // count = 1 предмет
        
        // dictId (2 байта)
        p.push_back(dictId & 0xFF);
        p.push_back((dictId >> 8) & 0xFF);
        
        // instId (4 байта)
        Push32(p, instId);
        
        // Количество модификаторов (1 байт)
        p.push_back((uint8_t)mods.size());
        
        // Модификаторы (каждый: 2B buff + 2B level)
        for (uint32_t mod : mods) {
            uint16_t buff = mod & 0xFFFF;
            uint16_t level = (mod >> 16) & 0xFFFF;
            p.push_back(buff & 0xFF);
            p.push_back((buff >> 8) & 0xFF);
            p.push_back(level & 0xFF);
            p.push_back((level >> 8) & 0xFF);
        }
        
        return p;
    }

        // Неудача: result=0 + текущие модификаторы (neutral result)
    static std::vector<uint8_t> CraftFailedNeutral(uint32_t instId, const std::vector<uint32_t>& currentMods) {
        std::vector<uint8_t> p;
        p.push_back(0x45); // 'E'
        p.push_back(7);    // case 7
        p.push_back(0);    // result = 0 (NEUTRAL!)
        Push32(p, instId);
        Push32(p, (uint32_t)currentMods.size()); // count DWORD = количество текущих модов
        
        // Массив текущих модификаторов (каждый: buff WORD + level WORD = 4 байта)
        for (uint32_t mod : currentMods) {
            uint16_t buff = mod & 0xFFFF;
            uint16_t level = (mod >> 16) & 0xFFFF;
            Push16(p, buff);
            Push16(p, level);
        }
        
        return p;
    }


    // === 0x83/'`'/1 — закрыть мастерскую ===
    static std::vector<uint8_t> WorkshopClose(uint32_t instId) {
        std::vector<uint8_t> d(6);
        d[0] = 0x60;   // sub-type '`'
        d[1] = 0x01;   // action = 1 (success)
        d[2] = instId & 0xFF;
        d[3] = (instId >> 8) & 0xFF;
        d[4] = (instId >> 16) & 0xFF;
        d[5] = (instId >> 24) & 0xFF;
        return d;
    }

    static const std::vector<const char*>& GetWeaponSlots(uint16_t dictId) {
        static const std::vector<const char*> empty;
        static const std::map<uint16_t, std::vector<const char*>> slots = {
            {0x0003, {
                "fire_point", "aim", "body_aim", "charging_handle",
                "scope_dovetail", "pistolgrip", "forend", "mag",
                "m24x15_muzzle"
            }},
        };
        auto it = slots.find(dictId);
        return (it != slots.end()) ? it->second : empty;
    }

    static std::vector<uint8_t> WorkshopData(uint16_t dictId) {
        const auto& slots = GetWeaponSlots(dictId);

        int slots_size = 0;
        for (auto& s : slots)
            slots_size += 1 + (int)strlen(s) + 1;

        int size = 2 + 4 + 4 + 4 + slots_size + 4;
        std::vector<uint8_t> d(size, 0);

        int o = 0;
        *(uint16_t*)&d[o] = dictId;                 o += 2;
        *(uint32_t*)&d[o] = 0;                      o += 4;
        *(uint32_t*)&d[o] = 0;                      o += 4;
        *(uint32_t*)&d[o] = (uint32_t)slots.size(); o += 4;

        for (auto& s : slots) {
            uint8_t len = (uint8_t)strlen(s);
            d[o++] = len;
            memcpy(&d[o], s, len); o += len;
            d[o++] = 0;
        }

        *(uint32_t*)&d[o] = 0; o += 4;
        d.resize(o);
        return d;
    }

private:
    static void Push16(std::vector<uint8_t>& p, uint32_t v) {
        p.push_back(v & 0xFF);
        p.push_back((v >> 8) & 0xFF);
    }

    static void Push32(std::vector<uint8_t>& p, uint32_t v) {
        p.push_back(v & 0xFF);
        p.push_back((v >> 8) & 0xFF);
        p.push_back((v >> 16) & 0xFF);
        p.push_back((v >> 24) & 0xFF);
    }

    // === 0xB3 — данные мастерской (отдельный пакет, НЕ sub-type 0x83) ===
    /*static std::vector<uint8_t> WorkshopData(uint16_t dictId) {
        static const char* slot_names[] = {
            "fire_point", "forend", "aim", "body_aim", "charging_handle",
            "scope_dovetail", "pistolgrip", "mag", "m24x15_muzzle"
        };
        const int slot_count = 9;

        // Считаем размер слотов
        int slots_size = 0;
        for (int i = 0; i < slot_count; i++)
            slots_size += 1 + (int)strlen(slot_names[i]) + 1; // len + string + flag

        int size = 2 + 4 + 4 + 4 + slots_size + 4;
        std::vector<uint8_t> d(size, 0);

        int o = 0;
        *(uint16_t*)&d[o] = dictId;     o += 2;
        *(uint32_t*)&d[o] = 0;          o += 4;  // value1
        *(uint32_t*)&d[o] = 0;          o += 4;  // value2
        *(uint32_t*)&d[o] = slot_count; o += 4;  // count1

        for (int i = 0; i < slot_count; i++) {
            uint8_t len = (uint8_t)strlen(slot_names[i]);
            d[o++] = len;                       // 1 байт: длина
            memcpy(&d[o], slot_names[i], len);  // N байт: строка
            o += len;
            d[o++] = 0;                         // 1 байт: flag
        }

        *(uint32_t*)&d[o] = 0; o += 4;  // count2 = 0
        d.resize(o);
        return d;
    }
*/
    // === Dump ===
    static void Dump(const char* label, const uint8_t* data, int len) {
        printf("[%s] %d bytes:", label, len);
        for (int i = 0; i < len && i < 48; i++)
            printf(" %02X", data[i]);
        if (len > 48) printf(" ...");
        printf("\n");
    }

};