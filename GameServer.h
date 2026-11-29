#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include "lzma.h"

class GameServer {
public:
    uint8_t m_hdr0 = 0;
    uint8_t m_hdr1 = 0;
    uint8_t m_hdr2 = 0;
    uint8_t m_oid  = 0;
    
    uint8_t m_current_seq = 0;
    uint8_t m_last_client_seq = 0;  // ← Последний полученный seq от клиента
    uint8_t m_current_oid = 0;

    std::atomic<bool> m_de_thread_active{false};
    std::atomic<bool> m_match_initialized{false};
    std::atomic<bool> m_match_ready{false};  // ← Флаг: клиент завершил загрузку
    std::thread m_de_thread;
    std::mutex m_send_mutex;

    ~GameServer() {
        m_de_thread_active = false;
        m_running = false;
        printf("[GAME] Destructor called, stopping threads\n");
    }

    bool Start(const char* ip, uint16_t port) {
        m_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (m_socket == INVALID_SOCKET) {
            printf("[GAME] ERROR socket: %d\n", WSAGetLastError());
            return false;
        }

        sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons(port);

        if (bind(m_socket, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
            printf("[GAME] ERROR bind %s:%d err=%d\n", ip, port, WSAGetLastError());
            return false;
        }

        m_current_seq = 0;
        m_last_client_seq = 0xFF;  // Начинаем с 0xFF, чтобы первый ack был 0
        m_current_oid = 0;

        printf("[GAME] Shooting Range server listening on %s:%d\n", ip, port);
        printf("[GAME] From 0x82: seq=%02X remote=%02X ack=%02X oid=%02X\n",
               m_hdr0, m_hdr1, m_hdr2, m_oid);
        return true;
    }

    void Run() {
        char buf[65536];
        sockaddr_in from;
        int fromlen = sizeof(from);

        while (m_running) {
            int len = recvfrom(m_socket, buf, sizeof(buf), 0, (sockaddr*)&from, &fromlen);
            if (len <= 0) continue;

            if (!m_client_set) {
                m_client = from;
                m_client_set = true;
                printf("[GAME] Client connected from %s:%d\n",
                       inet_ntoa(from.sin_addr), ntohs(from.sin_port));
            }

            HandlePacket((uint8_t*)buf, len);
        }
    }

    void Send(const std::vector<uint8_t>& data) {
        if (!m_client_set) return;
        std::lock_guard<std::mutex> lock(m_send_mutex);
        sendto(m_socket, (const char*)data.data(), (int)data.size(), 0,
               (sockaddr*)&m_client, sizeof(m_client));
    }

    bool CompressLZMA2ForDD(const std::vector<uint8_t>& input, std::vector<uint8_t>& output) {
        lzma_options_lzma opt;
        memset(&opt, 0, sizeof(opt));
        opt.dict_size = 393216;
        opt.lc = 4;
        opt.lp = 0;
        opt.pb = 0;
        opt.mode = LZMA_MODE_NORMAL;
        opt.nice_len = 32;
        opt.mf = LZMA_MF_BT4;
        
        lzma_filter filters[2] = {
            { LZMA_FILTER_LZMA2, &opt },
            { LZMA_VLI_UNKNOWN, NULL }
        };
        
        lzma_stream strm = LZMA_STREAM_INIT;
        lzma_ret ret = lzma_raw_encoder(&strm, filters);
        if (ret != LZMA_OK) {
            printf("[LZMA] raw_encoder err %d\n", (int)ret);
            return false;
        }
        
        output.resize(input.size() * 2 + 1024);
        strm.next_in = input.data();
        strm.avail_in = input.size();
        strm.next_out = output.data();
        strm.avail_out = output.size();
        ret = lzma_code(&strm, LZMA_FINISH);
        output.resize(output.size() - strm.avail_out);
        lzma_end(&strm);
        
        printf("[LZMA] DD: %zu -> %zu bytes (raw LZMA2, lc=4,pb=0)\n",
            input.size(), output.size());
        return ret == LZMA_STREAM_END;
    }

private:
    void BuildGameHeader(std::vector<uint8_t>& p, uint8_t type) {
        uint16_t seq = m_current_seq & 0x1FF;
        uint16_t remote = m_last_client_seq;  // ← Используем последний полученный seq!
        
        p.push_back(seq & 0xFF);
        p.push_back(remote & 0xFF);
        
        // Формируем ack_byte
        uint8_t ack_byte = 0x10;
        ack_byte |= ((seq >> 8) & 1) << 1;
        ack_byte |= ((remote >> 8) & 1) << 2;
        p.push_back(ack_byte);
        
        p.push_back(type);
        
        m_current_seq = (m_current_seq + 1) & 0xFF;
    }

    void Push16(std::vector<uint8_t>& p, uint16_t v) {
        p.push_back(v & 0xFF); p.push_back((v >> 8) & 0xFF);
    }
    void Push32(std::vector<uint8_t>& p, uint32_t v) {
        for (int i = 0; i < 4; i++) p.push_back((v >> (i*8)) & 0xFF);
    }
    void Push64(std::vector<uint8_t>& p, uint64_t v)
    {
        for (int i = 0; i < 8; ++i)
            p.push_back((uint8_t)((v >> (8 * i)) & 0xFF));
    }

    void StartDEThread() {
        m_de_thread_active = true;
        m_de_thread = std::thread([this]() {
            printf("[GAME] DE thread started (sending compressed sync)\n");
            
            Sleep(10);  // Отправляем СРАЗУ после 0xDD

            while (m_de_thread_active && m_running) {
                std::vector<uint8_t> de;
                BuildGameHeader(de, 0xDE);

                // Заголовок 0xDE (sub_2001AF7B0)
                Push32(de, 1);           // time (v29)
                de.push_back(0x01);      // v7 = 1 -> v8 = 1 (СЖАТЫЕ ДАННЫЕ!)

                // Сжатые данные (LZMA2)
                std::vector<uint8_t> sync_data;
                Push32(sync_data, 1);    // tick (v9)
                Push32(sync_data, 0);    // +4
                Push32(sync_data, 0);    // +8 (v15)
                Push32(sync_data, 0);    // +12 (v16)
                Push32(sync_data, 0);    // +16 (v17)
                sync_data.push_back(0x00); // +20 (global flag v90[0])
                
                // Паддинг
                for (int i = 0; i < 100; i++) sync_data.push_back(0x00);

                std::vector<uint8_t> packed;
                if (CompressLZMA2ForDD(sync_data, packed)) {
                    de.insert(de.end(), packed.begin(), packed.end());
                }

                Send(de);

                Sleep(50);
            }
        });
        m_de_thread.detach();
    }

    void HandlePacket(uint8_t* buf, int len) {
        if (len < 4) return;
        
        uint8_t client_seq    = buf[0];
        uint8_t client_remote = buf[1];
        uint8_t client_ack    = buf[2];
        uint8_t type          = buf[3];
        
        // Обновляем последний полученный seq от клиента
        m_last_client_seq = client_seq;
        
        // Логируем ВСЕ пакеты (кроме FC spam)
        if (type != 0xFC) {
            printf("[RECV] len=%d Type=0x%02X seq=%02X remote=%02X ack=%02X\n", 
                len, type, client_seq, client_remote, client_ack);
            
            printf("[RECV] %d bytes: ", len);
            for (int i = 0; i < len && i < 64; i++) {
                printf("%02X ", buf[i]);
                if (i % 16 == 15) printf("\n[RECV]           ");
            }
            printf("\n");
        }

        // === ОБРАБОТКА 0xFC (keep-alive) ===
        if (type == 0xFC) {
            std::vector<uint8_t> ack;
            BuildGameHeader(ack, 0xFC);
            Send(ack);
            return;
        }

        // === ОБРАБОТКА 0xC9 ===
        if (type == 0xC9) {
            if (m_match_initialized) return;

            // 0-DC
            std::vector<uint8_t> r;
            BuildGameHeader(r, 0xDC);
            Push16(r, 65002);          //65002
            Push16(r, 0x0000);
            Send(r);
            printf("[GAME >>>] 0xDC sent\n");

            Sleep(50);

            // 0-DD
            std::vector<uint8_t> raw;
            Push16(raw, 0x0000);
            Push16(raw, 0x0000);
            raw.push_back(0x00);

            uint8_t players_count = 1;      // количество игроков
            raw.push_back(players_count);

            Push32(raw, 0x00000001);        // match_id 

            raw.push_back(0x00);
            raw.push_back(0x00);
            raw.push_back(0x00);
            raw.push_back(0x00);
            raw.push_back(0x01); //
            raw.push_back(0x00);

            {
                const char* desc = "shooting_range";
                raw.push_back((uint8_t)strlen(desc));
                for (size_t i = 0; i < strlen(desc); i++)
                    raw.push_back((uint8_t)desc[i]);
            }

            {
                const char* map = "shooting_range/test";
                raw.push_back((uint8_t)strlen(map));
                for (size_t i = 0; i < strlen(map); i++)
                    raw.push_back((uint8_t)map[i]);
            }

            // Пустые данные игрока (players_count = 0)

            raw.push_back(0x01);           // field_748 = 1s

            {
                const char* name = "TestPlayer";
                raw.push_back((uint8_t)strlen(name));
                for (size_t i = 0; i < strlen(name); i++)
                    raw.push_back((uint8_t)name[i]);
            }

            {
                const char* clan = "";
                raw.push_back((uint8_t)strlen(clan));
                for (size_t i = 0; i < strlen(clan); i++)
                    raw.push_back((uint8_t)clan[i]);
            }

            Push64(raw, 1);                // account_id
            Push32(raw, 0);                // field_728
            Push32(raw, 0);                // field_732
            Push32(raw, 0);                // field_736 = 0 (ВАЖНО: индекс инвентаря 0, вызывает sub_200125A60!)
            raw.push_back(0x00);           // field_757
            raw.push_back(0x00);           // field_758
            raw.push_back(0x00);           // field_751
            Push32(raw, 0);                // field_720
            Push32(raw, 0);                // field_724
            Push16(raw, 0x0000);           // field_760

            // === sub_2001255A0 ===
            raw.push_back(0x01);           // field_752 = 1
            raw.push_back(0x00);           // field_753 = 0

            // player object #1 — минимум 35 байт по дизасму sub_2001255A0
            Push32(raw, 0x00000001);       // [v17+10748] — тип/роль (попробуйте 0, 1, 2)
            raw.push_back(0x01);           // [v17+10752] — активен (bool)
            Push32(raw, 0x00000000);       // [v17+10744]
            raw.push_back(0x00);           // имя игрока (len-prefix = 0, пустая)
            Push32(raw, 0x00000000);       // bitmask 23 слотов оружия — все -1
            for (int i = 0; i < 18; i++)   // v56[0..17] — бит-маска float
                raw.push_back(0x00);
            raw.push_back(0x00);           // ник (len-prefix = 0, пустой)

            // === sub_200125A60 (ИНВЕНТАРЬ) ===
            // 12 слотов предметов (a1[0..11])
            Push32(raw, 0x00002717);       // СЛОТ 0: Primary weapon (ID из вашего пакета 0x5B!)
            for (int i = 1; i < 12; i++) Push32(raw, 0); // Остальные слоты пустые

            // Строка до 32 байт (пустая)
            raw.push_back(0x00);

            // 18 полей по 4 байта (a1[20..37])
            for (int i = 0; i < 18; i++) Push32(raw, 0);

            // a1[127] = счетчик цикла
            Push32(raw, 0);

            // a1[38..46] (9 полей по 4 байта)
            for (int i = 0; i < 12; i++) Push32(raw, 0);

            // === Дополнительные поля из sub_200125380 ===
            raw.push_back(0x00);           // field_754
            raw.push_back(0x00);           // field_755
            Push32(raw, 0);                // field_740
            Push32(raw, 0);                // field_744
            raw.push_back(0x00);           // field_756
            raw.push_back(0x00);           // field_750

            //for (int i = 0; i < 100; i++) raw.push_back(0x00);

            printf("[GAME >>>] 0xDD hex no LZMA (%zu bytes): ", raw.size());
            for (size_t i = 0; i < raw.size(); i++) printf("%02X ", raw[i]);
            printf("\n");

            std::vector<uint8_t> packed;
            if (!CompressLZMA2ForDD(raw, packed)) return;
            
            std::vector<uint8_t> m;
            BuildGameHeader(m, 0xDD);
            m.push_back(0x00);
            m.push_back(0x00);
            Push32(m, 0x8F5A956B);
            m.insert(m.end(), packed.begin(), packed.end());
            
            Send(m);
            printf("[GAME >>>] 0xDD sent (%zu bytes)\n", m.size());

            //PrintTime(); 
            printf("[GAME >>>] 0xDD hex LZMA (%zu bytes): ", m.size());
            for (size_t i = 0; i < m.size(); i++) printf("%02X ", m[i]);
            printf("\n");

            
            m_match_initialized = true;
            //StartDEThread();
            printf("[GAME >>>] Match initialized, waiting for client to finish loading...\n");
        }

        // === ОБРАБОТКА 0x5B (weapon loadout от клиента) ===
        if (type == 0x5B) {
            // Клиент отправил свой loadout, значит он готов к игре
            m_match_ready = true;
            printf("[GAME] Client sent 0x5B (weapon loadout), marking match as ready\n");
        }

        // === ОТВЕТ НА ЛЮБОЙ ПАКЕТ (keepalive) ===
        // Отправляем пустой пакет для поддержания соединения
        if (type != 0xFC && type != 0xC9 && type != 0x5B) {
            std::vector<uint8_t> keepalive;
            BuildGameHeader(keepalive, 0xFC);
            Send(keepalive);
        }
    }

    SOCKET m_socket = INVALID_SOCKET;
    sockaddr_in m_client = {};
    bool m_client_set = false;
    bool m_running = true;
};

inline int GameServerMain(int argc, char** argv) {
    uint16_t port = 65002;
    uint8_t hdr0 = 0, hdr1 = 0, hdr2 = 0, oid = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--gameserver") == 0 && i + 5 < argc) {
            port  = (uint16_t)atoi(argv[i + 1]);
            hdr0  = (uint8_t)strtoul(argv[i + 2], NULL, 16);
            hdr1  = (uint8_t)strtoul(argv[i + 3], NULL, 16);
            hdr2  = (uint8_t)strtoul(argv[i + 4], NULL, 16);
            oid   = (uint8_t)strtoul(argv[i + 5], NULL, 16);
            break;
        }
    }

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    printf("=============================================\n");
    printf("|  Survarium Shooting Range Server :%5d   |\n", port);
    printf("=============================================\n");

    GameServer srv;
    srv.m_hdr0 = hdr0;
    srv.m_hdr1 = hdr1;
    srv.m_hdr2 = hdr2;
    srv.m_oid  = oid;

    if (!srv.Start("127.0.0.1", port)) return 1;
    srv.Run();
    return 0;
}

inline bool SpawnGameServer(uint16_t port, uint8_t hdr0, uint8_t hdr1, uint8_t hdr2, uint8_t oid) {
    char exePath[MAX_PATH];
    GetModuleFileNameA(NULL, exePath, MAX_PATH);

    char cmd[512];
    sprintf_s(cmd, "\"%s\" --gameserver %d %02X %02X %02X %02X",
              exePath, port, hdr0, hdr1, hdr2, oid);

    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};

    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE,
                        CREATE_NEW_CONSOLE, NULL, NULL, &si, &pi)) {
        printf("[GAME] ERROR CreateProcess err=%d\n", GetLastError());
        return false;
    }

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    printf("[GAME] Spawned shooting range server on port %d (hdr=%02X %02X %02X, oid=%02X)\n",
           port, hdr0, hdr1, hdr2, oid);
    return true;
}