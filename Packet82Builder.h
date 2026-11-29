#pragma once
#include <vector>
#include <string>
#include <cstring>
#include <cstdint>

class Packet82Builder {
public:
    // Тело пакета 0x82: connect_to_game_server
    // Формат: [ip_len (1B)] [ip (N bytes)] [port (2B)] [match_id (4B)] [server_type (1B)] [flags (4B)]
    static std::vector<uint8_t> ConnectToGameServer(
        const char* ip,
        uint16_t port,
        uint32_t match_id,
        uint8_t server_type,
        uint32_t flags
    ) {
        std::vector<uint8_t> p;

        // 1. IP (строка с длиной)
        uint8_t ip_len = (uint8_t)std::strlen(ip);
        p.push_back(ip_len);
        for (uint8_t i = 0; i < ip_len; i++) {
            p.push_back((uint8_t)ip[i]);
        }

        // 2. Порт (little-endian)
        p.push_back(port & 0xFF);
        p.push_back((port >> 8) & 0xFF);

        // 3. match_id (little-endian DWORD)
        for (int i = 0; i < 4; i++) {
            p.push_back((match_id >> (i * 8)) & 0xFF);
        }

        // 4. server_type (BYTE)
        p.push_back(server_type);

        // 5. flags (DWORD, little-endian)
        for (int i = 0; i < 4; i++) {
            p.push_back((flags >> (i * 8)) & 0xFF);
        }

        return p;
    }

    // Предустановки для экспериментов
    static std::vector<uint8_t> DedicatedServer(const char* ip, uint16_t port, uint32_t match_id) {
        return ConnectToGameServer(ip, port, match_id, 1, 1);
    }

    static std::vector<uint8_t> ListenServer(const char* ip, uint16_t port, uint32_t match_id) {
        return ConnectToGameServer(ip, port, match_id, 0, 0);
    }

    static std::vector<uint8_t> ShootingRange(const char* ip, uint16_t port, uint32_t match_id) {
        return ConnectToGameServer(ip, port, match_id, 1, 2);  // тип 1 + флаги 2 (shooting range?)
    }
};