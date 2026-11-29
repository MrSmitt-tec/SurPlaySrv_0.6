#pragma once
#include <vector>
#include <string>
#include <cstring>
#include <cstdint>

class Packet84Builder {
public:
    // Формат пакета 0x84 для отказа в операции:
    // [opType (1B)] [format (1B)] [localization_key (512B, 0-terminated)]
    static std::vector<uint8_t> OperationDenied(char opType, const char* key) {
        std::vector<uint8_t> p;
        
        // 1. Тип операции (для мастерской это 'E')
        p.push_back((uint8_t)opType);
        
        // 2. Формат данных: 0x01 означает "с ключом локализации"
        p.push_back(0x01);
        
        // 3. Ключ локализации (ровно 512 байт, заполняем нулями)
        size_t len = std::strlen(key);
        if (len > 511) len = 511; // Оставляем место для нулевого терминатора
        
        for (size_t i = 0; i < len; i++) {
            p.push_back((uint8_t)key[i]);
        }
        // Добиваем остаток до 512 байт нулями
        for (size_t i = len; i < 512; i++) {
            p.push_back(0);
        }
        
        return p;
    }

    // Заглушка для будущих subType пакета 0x84 (если понадобятся)
    // Например, для ошибки Steam ('T') или PVE ('_')
    static std::vector<uint8_t> DefaultDenied(char opType) {
        std::vector<uint8_t> p;
        p.push_back((uint8_t)opType);
        p.push_back(0x02); // Формат 2: без ключа, с флагами (если вдруг понадобится)
        p.push_back(0x00); // flag
        p.push_back(0x00); p.push_back(0x00); p.push_back(0x00); p.push_back(0x00); // DWORD param
        return p;
    }
};