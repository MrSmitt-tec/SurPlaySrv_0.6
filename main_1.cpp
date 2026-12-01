#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#include <stdio.h>
#include <vector>
#include <unordered_map>
#include <thread>
#include <chrono>
#include <algorithm>
#include <ctime>
#include <mutex>
#include <string>
#include <fstream>
#include <sstream>
//#include "packet_89_generator.h"

typedef int (*LzmaCompress_t)(unsigned char*, size_t*, const unsigned char*, size_t, unsigned char*, size_t*, int, int, int, int, int, int, int);

HMODULE hLzma = LoadLibraryA("lzma.dll");
LzmaCompress_t LzmaCompress = (LzmaCompress_t)GetProcAddress(hLzma, "LzmaCompress");

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "advapi32.lib")

#define TCP_PORT 65000
#define UDP_PORT 65001
#define PACKETS_DIR "packets/"

// ================= PACKET LOADER =================

struct PacketTemplate {
    uint8_t type;
    uint8_t version;
    uint8_t seq_number;
    std::vector<uint8_t> data;
    size_t max_size;
};

class PacketLoader {
private:
    std::unordered_map<uint8_t, PacketTemplate> templates;
    std::string packets_dir;

    std::string trim(const std::string& str) {
        size_t first = str.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return "";
        size_t last = str.find_last_not_of(" \t\r\n");
        return str.substr(first, last - first + 1);
    }

    uint8_t hexToByte(const std::string& hex) {
        if (hex.empty()) return 0;
        if (hex.find("0x") == 0 || hex.find("0X") == 0) {
            return (uint8_t)std::stoul(hex, nullptr, 16);
        }
        return (uint8_t)std::stoul(hex, nullptr, 16);
    }

    bool LoadFile(const std::string& filename) {
        std::ifstream file(filename);
        if (!file.is_open()) return false;

        std::string line;
        PacketTemplate tmpl;
        tmpl.max_size = 0;
        tmpl.version = 10;
        tmpl.seq_number = 0;
        tmpl.type = 0;
        tmpl.data.clear();
        bool has_type = false;

        while (std::getline(file, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#') continue;

            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;

            std::string key = trim(line.substr(0, eq));
            std::string value = trim(line.substr(eq + 1));

            if (key == "type") {
                tmpl.type = hexToByte(value);
                has_type = true;
            } else if (key == "version") {
                tmpl.version = hexToByte(value);
            } else if (key == "seq_number") {
                tmpl.seq_number = hexToByte(value);
            } else if (key.find("data[") == 0) {
                size_t start = key.find('[');
                size_t end = key.find(']');
                if (start != std::string::npos && end != std::string::npos) {
                    int idx = std::stoi(key.substr(start + 1, end - start - 1));
                    uint8_t val = hexToByte(value);
                    if (idx >= (int)tmpl.data.size()) {
                        tmpl.data.resize(idx + 1, 0);
                    }
                    tmpl.data[idx] = val;
                    if (idx + 1 > (int)tmpl.max_size) {
                        tmpl.max_size = idx + 1;
                    }
                }
            }
        }

        if (has_type && tmpl.type != 0) {
            templates[tmpl.type] = tmpl;
            return true;
        }
        return false;
    }

public:
    PacketLoader(const std::string& dir = PACKETS_DIR) : packets_dir(dir) {}

    bool LoadAll() {
        const char* packet_files[] = {
            "0x80.txt", "0x8F.txt", "0x87.txt", "0x89.txt",
            "0x8B.txt", "0x8C.txt", "0x9D.txt", "0x85.txt",
            "0xAE.txt", "0xB0.txt", nullptr
        };

        int loaded = 0;
        for (int i = 0; packet_files[i] != nullptr; i++) {
            std::string full_path = packets_dir + packet_files[i];
            if (LoadFile(full_path)) {
                loaded++;
                printf("[+] Loaded %s\n", packet_files[i]);
            } else {
                printf("[-] Failed to load %s\n", packet_files[i]);
            }
        }

        printf("[+] Loaded %d packet templates from %s\n", loaded, packets_dir.c_str());
        return loaded > 0;
    }

    const PacketTemplate* GetTemplate(uint8_t type) const {
        auto it = templates.find(type);
        if (it == templates.end()) return nullptr;
        return &it->second;
    }

    void BuildPacket(uint8_t type, uint8_t seq_out, uint8_t remote_seq,
                     std::vector<uint8_t>& out_packet) const {
        const PacketTemplate* tmpl = GetTemplate(type);
        if (!tmpl) {
            out_packet.clear();
            return;
        }

        size_t total_size = 4 + tmpl->data.size();
        out_packet.resize(total_size);

        out_packet[0] = seq_out;
        out_packet[1] = remote_seq;
        out_packet[2] = 0x10;
        out_packet[3] = type;

        for (size_t i = 0; i < tmpl->data.size(); i++) {
            out_packet[4 + i] = tmpl->data[i];
        }
    }

    void PrintPacket(const PacketTemplate* tmpl) const {
        if (!tmpl) return;
        printf("    Type: 0x%02X, Version: %d, Data size: %zu\n",
               tmpl->type, tmpl->version, tmpl->data.size());
        printf("    HEX: ");
        for (size_t i = 0; i < tmpl->data.size() && i < 32; i++) {
            printf("%02X ", tmpl->data[i]);
            if ((i + 1) % 16 == 0) printf("\n         ");
        }
        if (tmpl->data.size() > 32) printf("...");
        printf("\n");
    }
};

// ================= ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ =================
HCRYPTPROV hProv = 0;
HCRYPTKEY hKey = 0;
std::vector<BYTE> publicKeyDER;
std::unordered_map<uint64_t, class Session> sessions;
std::unordered_map<uint64_t, uint64_t> udp_to_session;
std::unordered_map<uint32_t, uint64_t> ip_to_session;
SOCKET g_udp_socket = INVALID_SOCKET;
bool g_running = true;
std::mutex session_mutex;
PacketLoader g_packet_loader;

// ================= СТРУКТУРЫ =================
struct Session {
    SOCKET tcp = 0;
    sockaddr_in client_addr{};
    sockaddr_in udp_addr{};
    uint64_t key = 0;
    uint32_t last_seq = 0;
    uint32_t state = 0;
    bool tcp_ready = false;
    bool udp_ready = false;
    uint8_t udp_seq_in = 0;
    uint8_t udp_seq_out = 0;
    uint8_t last_valid_data_seq = 0;
    uint16_t equipment[9];
    int handshake_step = 0;
    int lobby_stage = 0;
    DWORD lastKeepAlive = 0;
    DWORD lastKeepAliveSent = 0;
    DWORD lastPacketTime = 0;
    int packets_sent = 0;
    bool waiting_for_ack = false;
    int next_packet_to_send = 0;
    DWORD last_packet_sent_time = 0;
    uint8_t last_sent_seq = 0;
    bool tcp_closed = false;
    bool lobby_initialized = false;
    bool connection_success_sent = false;
    bool client_addr_saved = false;
    bool account_name_sent = false;
    bool profile_sent = false;
    bool items_sent = false;
    bool prices_sent = false;
    bool settings_sent = false;
    bool state_sent = false;

    int lobby_step = 0;
    int ack_timeout = 3000;

    bool waiting_for_53 = false;
    DWORD time_53_start = 0;
    int time_53_timeout = 5000;

    DWORD last_packet_received = 0;
    DWORD session_timeout = 60000;
    bool timed_out = false;
    bool active = true;
    bool is_idle = false;
};

// ================= ПРОТОТИПЫ =================
void PrintTime();
void DumpHex(const BYTE* data, int size);
void LogPacket(const char* dir, const char* name, const BYTE* data, int size);
bool GenerateRSAKey();
void DecodeSignInSuccess(const std::vector<BYTE>& data);
void DecodeChallenge(const std::vector<BYTE>& data);
bool RecvAll(SOCKET s, BYTE* buf, int size);
bool RecvPacket(SOCKET s, BYTE& type, std::vector<BYTE>& data);
void SendPacket(SOCKET s, BYTE type, const std::vector<BYTE>& data);
uint64_t MakeClientKey(const sockaddr_in& addr);
void SendUDP_ACK(Session* s, SOCKET udp, BYTE ackSeq);
void SendPacketFromConfig(Session* s, SOCKET udp, uint8_t type, const char* name);
void SendConnectionSuccess(Session* s, SOCKET udp);
void SendAccountName(Session* s, SOCKET udp);
void SendProfile(Session* s, SOCKET udp);
void SendItems(Session* s, SOCKET udp);
void SendPrices(Session* s, SOCKET udp);
void SendSettings(Session* s, SOCKET udp);
void SendState(Session* s, SOCKET udp);
void SendQuestUpdate(Session* s, SOCKET udp);
void SendMaintenance(Session* s, SOCKET udp);
void SendProgress(Session* s, SOCKET udp);
void SendClearProfile(Session* s, SOCKET udp);
void SendB0(Session* s, SOCKET udp);
Session* FindOrCreateSession(sockaddr_in& from);
void HandleUDP(SOCKET udp, BYTE* buffer, int len, sockaddr_in& from, int fromLen);
void RunUDPServer();
void HandleClient(SOCKET client);
void KeepAliveThread();
void ParsePacket53(const BYTE* data, int len);
void DumpIncomingPacket(const BYTE* buffer, int len, const char* prefix = "");
void SendNextLobbyPacket(Session* s, SOCKET udp);
void HandleLobbyACK(Session* s, SOCKET udp, BYTE ackSeq);
void CheckLobbyTimeouts(Session* s, SOCKET udp);
void CheckTimeoutsThread();
bool LoadPackets();

// ================= ВСПОМОГАТЕЛЬНЫЕ ФУНКЦИИ =================

void PrintTime() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    printf("[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

void DumpHex(const BYTE* data, int size) {
    for (int i = 0; i < size; i += 16) {
        printf("  %04X: ", i);
        for (int j = 0; j < 16 && i + j < size; j++) {
            printf("%02X ", data[i + j]);
        }
        printf(" ");
        for (int j = 0; j < 16 && i + j < size; j++) {
            BYTE c = data[i + j];
            printf("%c", (c >= 32 && c <= 126) ? c : '.');
        }
        printf("\n");
    }
}

void LogPacket(const char* dir, const char* name, const BYTE* data, int size) {
    PrintTime();
    printf("[%s] %s (%d bytes)\n", dir, name, size);
    DumpHex(data, size);
}

// ================= RSA ГЕНЕРАЦИЯ =================

bool GenerateRSAKey() {
    if (!CryptAcquireContextA(&hProv, NULL, MS_ENHANCED_PROV_A, PROV_RSA_FULL, CRYPT_NEWKEYSET)) {
        if (GetLastError() == NTE_EXISTS) {
            if (!CryptAcquireContextA(&hProv, NULL, MS_ENHANCED_PROV_A, PROV_RSA_FULL, 0))
                return false;
        } else return false;
    }

    if (!CryptGenKey(hProv, AT_KEYEXCHANGE, 1024 << 16, &hKey))
        return false;

    DWORD blobSize = 0;
    CryptExportKey(hKey, 0, PUBLICKEYBLOB, 0, NULL, &blobSize);
    std::vector<BYTE> blob(blobSize);
    CryptExportKey(hKey, 0, PUBLICKEYBLOB, 0, blob.data(), &blobSize);

    BLOBHEADER* hdr = (BLOBHEADER*)blob.data();
    RSAPUBKEY* rsaKey = (RSAPUBKEY*)(blob.data() + sizeof(BLOBHEADER));
    BYTE* modLE = blob.data() + sizeof(BLOBHEADER) + sizeof(RSAPUBKEY);
    DWORD modSize = rsaKey->bitlen / 8;

    std::vector<BYTE> modBE(modSize);
    for (DWORD i = 0; i < modSize; i++)
        modBE[i] = modLE[modSize - 1 - i];

    size_t startIdx = 0;
    size_t actualModSize = modSize;
    if (modBE[0] == 0x00) { startIdx = 1; actualModSize = modSize - 1; }
    if (actualModSize < 128) {
        std::vector<BYTE> newMod(128);
        newMod[0] = 0x00;
        memcpy(newMod.data() + 1, modBE.data() + startIdx, actualModSize);
        modBE = newMod;
        startIdx = 0;
        actualModSize = 128;
    }

    std::vector<BYTE> der;
    der.push_back(0x30); der.push_back(0x81);
    size_t innerSeqSize = 3 + (actualModSize + 1) + 2 + 3;
    der.push_back((BYTE)innerSeqSize);
    der.push_back(0x02); der.push_back(0x81);
    der.push_back((BYTE)(actualModSize + 1));
    der.push_back(0x00);
    der.insert(der.end(), modBE.begin() + startIdx, modBE.end());
    der.push_back(0x02); der.push_back(0x03);
    der.push_back(0x01); der.push_back(0x00); der.push_back(0x01);

    publicKeyDER = der;
    printf("[+] RSA generated (%zu bytes)\n", publicKeyDER.size());
    return true;
}

// ================= TCP ФУНКЦИИ =================

void DecodeSignInSuccess(const std::vector<BYTE>& data) {
    if (data.size() < 11) return;
    BYTE result = data[0];
    DWORD ip = *(DWORD*)&data[5];
    WORD port = *(WORD*)&data[9];
    BYTE* ipb = (BYTE*)&ip;
    printf("    result: %d\n", result);
    printf("    ip: %d.%d.%d.%d\n", ipb[3], ipb[2], ipb[1], ipb[0]);
    printf("    port: %d\n", port);
}

void DecodeChallenge(const std::vector<BYTE>& data) {
    if (data.size() < 6) return;
    DWORD keySize = *(DWORD*)&data[2];
    printf("    RSA size: %u\n", keySize);
}

bool RecvAll(SOCKET s, BYTE* buf, int size) {
    int total = 0;
    while (total < size) {
        int r = recv(s, (char*)buf + total, size - total, 0);
        if (r <= 0) return false;
        total += r;
    }
    return true;
}

bool RecvPacket(SOCKET s, BYTE& type, std::vector<BYTE>& data) {
    BYTE size;
    if (!RecvAll(s, &size, 1)) return false;
    if (size == 0) return false;

    BYTE pktType;
    if (!RecvAll(s, &pktType, 1)) return false;

    int dataSize = size - 1;
    std::vector<BYTE> buf(dataSize);
    if (dataSize > 0) {
        if (!RecvAll(s, buf.data(), dataSize)) return false;
    }

    type = pktType;
    data = buf;
    return true;
}

void SendPacket(SOCKET s, BYTE type, const std::vector<BYTE>& data) {
    BYTE size = (BYTE)(1 + data.size());
    std::vector<BYTE> pkt;
    pkt.push_back(size);
    pkt.push_back(type);
    pkt.insert(pkt.end(), data.begin(), data.end());

    send(s, (char*)pkt.data(), pkt.size(), 0);

    const char* name = "UNKNOWN";
    if (type == 11) name = "SIGN_IN_SUCCESS";
    else if (type == 13) name = "CHALLENGE";
    else if (type == 22) name = "USER_DATA";

    LogPacket("S->C", name, pkt.data(), pkt.size());

    if (type == 11) DecodeSignInSuccess(data);
    else if (type == 13) DecodeChallenge(data);
}

// ================= UDP ФУНКЦИИ =================

uint64_t MakeClientKey(const sockaddr_in& addr) {
    return ((uint64_t)addr.sin_addr.s_addr << 16) | ntohs(addr.sin_port);
}

void SendUDP_ACK(Session* s, SOCKET udp, BYTE ackSeq) {
    BYTE outSeq = s->udp_seq_out++;
    BYTE remoteSeq = ackSeq;

    BYTE ack[4];
    ack[0] = outSeq;
    ack[1] = remoteSeq;
    ack[2] = 0x10;
    ack[3] = 0xFC;

    sendto(udp, (char*)ack, sizeof(ack), 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));

    //PrintTime();
    //printf("[UDP >>>] ACK: seq=%d, remote_seq=%d\n", outSeq, remoteSeq);
    //printf("  HEX DUMP: %02X %02X %02X %02X\n", ack[0], ack[1], ack[2], ack[3]);
}

// ===== ОТПРАВКА ПАКЕТА ИЗ КОНФИГА =====
void SendPacketFromConfig(Session* s, SOCKET udp, uint8_t type, const char* name = "PACKET") {

    std::vector<uint8_t> pkt;
    g_packet_loader.BuildPacket(type, s->udp_seq_out++, (uint8_t)s->last_seq, pkt);
    
    if (pkt.empty()) {
        PrintTime();
        printf("[UDP] ERROR: Packet 0x%02X not found in config!\n", type);
        return;
    }
    
    sendto(udp, (char*)pkt.data(), pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    
    PrintTime();
    printf("[UDP >>>] %s 0x%02X: seq=%d, remote_seq=%d, size=%zu\n",
           name, type, pkt[0], pkt[1], pkt.size());
    
    printf("  HEX DUMP: ");
    for (size_t i = 0; i < pkt.size(); i++) printf("%02X ", pkt[i]);
    printf("\n");
}


// ===== ПАКЕТ 0x89 (ГЕНЕРИРУЕТСЯ ПРОГРАММНО) =====
void SendItems(Session* s, SOCKET udp) {
    BYTE outSeq = s->udp_seq_out++;
    BYTE remoteSeq = (BYTE)s->last_seq;
    
        // Сгенерированный LZMA2-поток для одной записи (24 байт raw)
    static const uint8_t compressed_data[] = {
    
        //0xE0, 0x00, 0x13, 0x00, 0x10, 0x5D, 0x00, 0x08,
        //0x0A, 0x8F, 0xB4, 0xBB, 0x08, 0x36, 0x2A, 0x38,
        //0x8C, 0xC0, 0xAE, 0x8A, 0x7D, 0x90, 0x00, 0x00

        //0xE0, 0x00, 0x27, 0x00, 0x18, 0x5D, 0x00, 0x08,
        //0x0A, 0x8F, 0xB4, 0xBB, 0x08, 0x36, 0x2A, 0x38,
        //0x8C, 0xC0, 0xAE, 0x8A, 0x8B, 0x64, 0x74, 0x0E,
        //0x2C, 0x37, 0x8B, 0x9E, 0xF1, 0x60, 0x00, 0x00

        //0xE0, 0x00, 0x27, 0x00, 0x17, 0x5D, 0x00, 0x08, 
        //0x0A, 0x8F, 0xB4, 0xBB, 0x08, 0x36, 0x2A, 0x38, 
        //0x8C, 0xC0, 0xAE, 0x8A, 0x8B, 0x64, 0x74, 0x55,
        //0x25, 0x37, 0x74, 0xC1, 0x58, 0x00, 0x00

        //0xE0, 0x00, 0x27, 0x00, 0x19, 0x5D, 0x00, 0x08,
        //0x0A, 0x8F, 0xB4, 0xBC, 0x0F, 0xF6, 0x2A, 0x38,
        //0x8C, 0xC0, 0xAE, 0x8A, 0x8B, 0x51, 0x20, 0x51,
        //0x81, 0x21, 0x14, 0x46, 0xBA, 0x4C, 0x94, 0xA0,
        //0x00

        0xE0, 0x00, 0x27, 0x00, 0x19, 0x5D, 0x00, 0x08, 0x0A, 0x8F, 0xB4, 0xBB, 0x08, 0x0C, 0x84, 0x90, 0x86, 0xCB, 0xC4, 0x00, 0x44, 0x71, 0xB4, 0x9D, 0x18, 0xCC, 0x92, 0xBA, 0xE3, 0x87, 0x9B, 0x00, 0x00

    };
    int comp_size = sizeof(compressed_data);  // 24
    int raw_size = 20;                       // размер распакованной записи

    uint8_t pkt[50];
    int offset = 0;
    pkt[offset++] = s->udp_seq_out++;
    pkt[offset++] = (uint8_t)s->last_seq;
    pkt[offset++] = 0x10;
    pkt[offset++] = 0x89;
    pkt[offset++] = 0x02;

    pkt[offset++] = 0x0A;
    pkt[offset++] = 0x00;
    pkt[offset++] = 0x00;
    pkt[offset++] = 0x00;

    pkt[offset++] = 0x02;
    pkt[offset++] = 0x00;
    pkt[offset++] = 0x00;
    pkt[offset++] = 0x00;

    pkt[offset++] = 0x09;
    pkt[offset++] = 0x01;
    pkt[offset++] = 0x11;
    pkt[offset++] = 0x04;
    

    // Копируем сжатые данные
    memcpy(pkt + offset, compressed_data, comp_size);
    offset += comp_size;

    sendto(udp, (char*)pkt, sizeof(pkt), 0, 
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    
    PrintTime();
    printf("[UDP >>>] Items 0x89: seq=%d, remote_seq=%d\n", outSeq, remoteSeq);

    printf("  HEX DUMP: ");
    for (int i = 0; i < offset; i++) printf("%02X ", pkt[i]);
    printf("\n");
    
    s->items_sent = true;
}

void SendProfileEquip(Session* s, SOCKET udp) {
    BYTE outSeq = s->udp_seq_out++;
    BYTE remoteSeq = (BYTE)s->last_seq;

    // Базовая структура 0x87 (из твоего файла 0x87.txt)
    // Первые 125 байт - статические данные
    // Затем идут слоты экипировки (23 слота по 2 байта = 46 байт)
    // Итого: 125 + 46 = 171 байт

    uint8_t pkt[256] = {0};
    int offset = 0;

    // Заголовок UDP пакета
    pkt[offset++] = outSeq;
    pkt[offset++] = remoteSeq;
    pkt[offset++] = 0x10;
    pkt[offset++] = 0x87;

    // ===== СТАТИЧЕСКИЕ ДАННЫЕ ИЗ КОНФИГА (125 байт) =====
    // Копируем данные из файла 0x87.txt (первые 125 байт данных после заголовка)
    static const uint8_t profileBase[] = {
        0x01, 0x00, 0x0A, 0x54, 0x65, 0x73, 0x74, 0x50,
        0x6C, 0x61, 0x79, 0x65, 0x72, 0x0A, 0x54, 0x65,
        0x73, 0x74, 0x50, 0x6C, 0x61, 0x79, 0x65, 0x72,
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x01, 0x00, 0x02, 0x01, 0x01, 0x00, 0x00,
        0x00, 0x0A, 0x54, 0x65, 0x73, 0x74, 0x50, 0x6C,
        0x61, 0x79, 0x65, 0x72, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00
    };
    // 125 байт

    memcpy(pkt + offset, profileBase, 125);
    offset += 125;

    // ===== СЛОТЫ ЭКИПИРОВКИ (23 слота по 2 байта) =====
    // Все слоты пустые (0xFFFF), кроме тех, что установлены
    for (int i = 0; i < 23; i++) {
        if (i < 9 && s->equipment[i] != 0) {
            pkt[offset++] = s->equipment[i] & 0xFF;       // младший байт
            pkt[offset++] = (s->equipment[i] >> 8) & 0xFF; // старший байт
        } else {
            pkt[offset++] = 0xFF;
            pkt[offset++] = 0xFF;
        }
    }

    sendto(udp, (char*)pkt, offset, 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));

    PrintTime();
    printf("[UDP >>>] Profile (0x87) with equipment: seq=%d, remote_seq=%d, size=%d\n",
           outSeq, remoteSeq, offset);

    printf("  Equipment slots: ");
    for (int i = 0; i < 9; i++) {
        if (s->equipment[i] != 0) {
            printf("[%d]=0x%04X ", i, s->equipment[i]);
        }
    }
    printf("\n");

    s->profile_sent = true;
}




// ===== ПАКЕТЫ ИЗ КОНФИГА =====
void SendConnectionSuccess(Session* s, SOCKET udp) {
    SendPacketFromConfig(s, udp, 0x80, "Connection Success");
    s->connection_success_sent = true;
}

void SendAccountName(Session* s, SOCKET udp) {
    SendPacketFromConfig(s, udp, 0x8F, "Account Name");
    s->account_name_sent = true;
}

void SendProfile(Session* s, SOCKET udp) {
    SendPacketFromConfig(s, udp, 0x87, "Profile");
    s->profile_sent = true;
}

void SendPrices(Session* s, SOCKET udp) {
    SendPacketFromConfig(s, udp, 0x8B, "Prices");
    s->prices_sent = true;
}

void SendSettings(Session* s, SOCKET udp) {
    SendPacketFromConfig(s, udp, 0x9D, "Settings");
    s->settings_sent = true;
}

void SendProgress(Session* s, SOCKET udp) {
    SendPacketFromConfig(s, udp, 0x8C, "Progress");
}

void SendState(Session* s, SOCKET udp) {
    SendPacketFromConfig(s, udp, 0x85, "State");
    s->state_sent = true;
}

void SendQuestUpdate(Session* s, SOCKET udp) {
    SendPacketFromConfig(s, udp, 0xAE, "Quest Update");
}

void SendB0(Session* s, SOCKET udp) {
    SendPacketFromConfig(s, udp, 0xB0, "Finalize");
}

void SendMaintenance(Session* s, SOCKET udp) {
    SendPacketFromConfig(s, udp, 0xAC, "Maintenance");
}

void SendClearProfile(Session* s, SOCKET udp) {
    BYTE outSeq = s->udp_seq_out++;
    BYTE remoteSeq = (BYTE)s->last_seq;
    
    uint8_t pkt[8];
    int offset = 0;
    pkt[offset++] = s->udp_seq_out++;
    pkt[offset++] = (uint8_t)s->last_seq;
    pkt[offset++] = 0x10;
    pkt[offset++] = 0x83;
    pkt[offset++] = 0x07;
    pkt[offset++] = 0x5B;
    pkt[offset++] = 0x01;
    pkt[offset++] = 0x00;

    


    sendto(udp, (char*)pkt, sizeof(pkt), 0, 
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    
    PrintTime();
    printf("[UDP >>>] Items 0x83: seq=%d, remote_seq=%d\n", outSeq, remoteSeq);

    printf("  HEX DUMP: ");
    for (int i = 0; i < offset; i++) printf("%02X ", pkt[i]);
    printf("\n");
    
    s->items_sent = true;
}

void Send93(Session* s, SOCKET udp) {
    BYTE outSeq = s->udp_seq_out++;
    BYTE remoteSeq = (BYTE)s->last_seq;
    
    uint8_t pkt[256];
    int offset = 0;
    pkt[offset++] = s->udp_seq_out++;
    pkt[offset++] = (uint8_t)s->last_seq;
    pkt[offset++] = 0x10;
    pkt[offset++] = 0x93;
    //pkt[offset++] = 0x00;

    


    sendto(udp, (char*)pkt, sizeof(pkt), 0, 
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    
    PrintTime();
    printf("[UDP >>>] Items 0x83: seq=%d, remote_seq=%d\n", outSeq, remoteSeq);

    printf("  HEX DUMP: ");
    for (int i = 0; i < offset; i++) printf("%02X ", pkt[i]);
    printf("\n");
    
    s->items_sent = true;
}

// ===== ФУНКЦИЯ ДЛЯ ПАРСИНГА 0x53 =====
void ParsePacket53(const BYTE* data, int len) {
    if (len < 8) return;

    printf("  [0x53] Parsing System Info:\n");

    int offset = 4;

    if (offset < len) {
        BYTE version = data[offset++];
        printf("    Version: %d\n", version);
    }

    if (offset + 4 <= len) {
        uint32_t field1 = *(uint32_t*)(data + offset);
        offset += 4;
        printf("    Field1: %u (0x%08X)\n", field1, field1);
    }

    if (offset + 4 <= len) {
        uint32_t field2 = *(uint32_t*)(data + offset);
        offset += 4;
        printf("    Field2: %u (0x%08X)\n", field2, field2);
    }

    if (offset + 4 <= len) {
        uint32_t timestamp = *(uint32_t*)(data + offset);
        offset += 4;
        printf("    Timestamp: %u (0x%08X)\n", timestamp, timestamp);
    }

    if (offset + 4 <= len) {
        uint32_t field4 = *(uint32_t*)(data + offset);
        offset += 4;
        printf("    Field4: %u (0x%08X)\n", field4, field4);
    }

    if (offset + 4 <= len) {
        uint32_t field5 = *(uint32_t*)(data + offset);
        offset += 4;
        printf("    Field5: %u (0x%08X)\n", field5, field5);
    }

    if (offset + 4 <= len) {
        uint32_t field6 = *(uint32_t*)(data + offset);
        offset += 4;
        printf("    Field6: %u (0x%08X)\n", field6, field6);
    }

    if (offset + 4 <= len) {
        uint32_t field7 = *(uint32_t*)(data + offset);
        offset += 4;
        printf("    Field7: %u (0x%08X)\n", field7, field7);
    }

    if (offset < len) {
        printf("    Remaining data (%d bytes): ", len - offset);
        for (int i = offset; i < len; i++) {
            printf("%02X ", data[i]);
        }
        printf("\n");
    }
}

// ===== ФУНКЦИЯ ДЛЯ ДАМПА ВХОДЯЩИХ ПАКЕТОВ =====
void DumpIncomingPacket(const BYTE* buffer, int len, const char* prefix) {
    if (len <= 0) return;

    printf("  %sHEX DUMP (%d bytes): ", prefix, len);
    for (int i = 0; i < len; i++) {
        printf("%02X ", buffer[i]);
        if ((i + 1) % 16 == 0 && i + 1 < len) {
            printf("\n  %s                   ", prefix);
        }
    }
    printf("\n");

    bool hasPrintable = false;
    for (int i = 4; i < len && i < 64; i++) {
        if (buffer[i] >= 32 && buffer[i] <= 126) {
            hasPrintable = true;
            break;
        }
    }
    if (hasPrintable) {
        printf("  %sASCII: ", prefix);
        for (int i = 4; i < len && i < 64; i++) {
            if (buffer[i] >= 32 && buffer[i] <= 126) {
                printf("%c", buffer[i]);
            } else {
                printf(".");
            }
        }
        printf("\n");
    }
}

// ===== ФУНКЦИЯ ДЛЯ ОТПРАВКИ СЛЕДУЮЩЕГО ПАКЕТА =====
void SendNextLobbyPacket(Session* s, SOCKET udp) {
    if (s->lobby_initialized) return;

    PrintTime();
    printf("[UDP] Sending lobby packet step %d...\n", s->lobby_step);

    switch (s->lobby_step) {
        case 1:  SendAccountName(s, udp); break;
        case 2:  SendProfile(s, udp); break;
        case 3:  SendItems(s, udp); break;
        case 4:  SendPrices(s, udp); break;
        case 5:  SendSettings(s, udp); break;
        case 6:  SendProgress(s, udp); break;
        case 7:  SendState(s, udp); break;
        case 8:  SendB0(s, udp); break;
        case 9:  SendClearProfile(s, udp); break;
        case 10:  Send93(s, udp); break;
        case 11:
            s->lobby_initialized = true;
            PrintTime();
            printf("[UDP] All lobby packets sent!\n");
            break;
        default:
            PrintTime();
            printf("[UDP] Unknown lobby step: %d\n", s->lobby_step);
            break;
    }

    if (s->lobby_step < 10) {
        s->last_sent_seq = s->udp_seq_out - 1;
        s->waiting_for_ack = true;
        s->last_packet_sent_time = GetTickCount();
        PrintTime();
        printf("[UDP] Waiting for ACK on seq=%d\n", s->last_sent_seq);
    }
}

// ===== ФУНКЦИЯ ДЛЯ ОБРАБОТКИ ACK =====
void HandleLobbyACK(Session* s, SOCKET udp, BYTE ackSeq) {
    PrintTime();
    printf("[UDP] ACK received for seq=%d (waiting for %d, step=%d)\n",
           ackSeq, s->last_sent_seq, s->lobby_step);

    if (ackSeq == s->last_sent_seq) {
        if (s->waiting_for_ack) {
            s->waiting_for_ack = false;
            s->lobby_step++;

            PrintTime();
            printf("[UDP] Moving to step %d\n", s->lobby_step);

            if (s->lobby_step > 10) {
                s->lobby_initialized = true;
                PrintTime();
                printf("[UDP] All lobby packets sent and confirmed!\n");
            } else {
                SendNextLobbyPacket(s, udp);
            }
        } else {
            PrintTime();
            printf("[UDP] Duplicate ACK for seq=%d, ignoring\n", ackSeq);
        }
    } else {
        PrintTime();
        printf("[UDP] Unexpected ACK: got %d, expected %d\n", ackSeq, s->last_sent_seq);
    }
}

// ===== ФУНКЦИЯ ДЛЯ ПРОВЕРКИ ТАЙМАУТОВ =====
void CheckLobbyTimeouts(Session* s, SOCKET udp) {
    if (s->waiting_for_53) {
        DWORD now = GetTickCount();
        if (now - s->time_53_start > s->time_53_timeout) {
            PrintTime();
            printf("[UDP] Timeout waiting for 0x53, sending 0x8F directly...\n");
            s->waiting_for_53 = false;
            s->lobby_step = 1;
            SendNextLobbyPacket(s, udp);
        }
        return;
    }

    if (!s->waiting_for_ack) return;

    DWORD now = GetTickCount();
    if (now - s->last_packet_sent_time > s->ack_timeout) {
        PrintTime();
        printf("[UDP] Timeout waiting for ACK on seq=%d, resending...\n", s->last_sent_seq);

        switch (s->lobby_step) {
            case 1:  SendAccountName(s, udp); break;
            case 2:  SendProfile(s, udp); break;
            case 3:  SendItems(s, udp); break;
            case 4:  SendPrices(s, udp); break;
            case 5:  SendSettings(s, udp); break;
            case 6:  SendProgress(s, udp); break;
            case 7:  SendState(s, udp); break;
            case 8:  SendB0(s, udp); break;
            case 9:  SendClearProfile(s, udp); break;
            case 10:  Send93(s, udp); break;
        }

        s->last_packet_sent_time = now;
    }
}

// ================= ОБРАБОТЧИК UDP =================

Session* FindOrCreateSession(sockaddr_in& from) {
    std::lock_guard<std::mutex> lock(session_mutex);

    uint64_t addrKey = MakeClientKey(from);
    uint32_t ip = from.sin_addr.s_addr;
    uint16_t port = ntohs(from.sin_port);

    PrintTime();
    printf("[UDP] Looking for session: %s:%d\n", inet_ntoa(from.sin_addr), port);

    auto ipIt = ip_to_session.find(ip);
    if (ipIt != ip_to_session.end()) {
        auto sit = sessions.find(ipIt->second);
        if (sit != sessions.end() && sit->second.active) {
            Session* s = &sit->second;

            uint64_t oldKey = MakeClientKey(s->client_addr);
            udp_to_session.erase(oldKey);

            s->client_addr = from;
            udp_to_session[addrKey] = ipIt->second;

            PrintTime();
            printf("[UDP] Found session by IP, port updated: %d\n", port);
            return s;
        }
    }

    auto it = udp_to_session.find(addrKey);
    if (it != udp_to_session.end()) {
        auto sit = sessions.find(it->second);
        if (sit != sessions.end() && sit->second.active) {
            PrintTime();
            printf("[UDP] Found session by exact key\n");
            return &sit->second;
        }
    }

    for (auto& pair : sessions) {
        if (pair.second.client_addr.sin_addr.s_addr == ip && pair.second.active) {
            PrintTime();
            printf("[UDP] Closing old session for IP %s\n", inet_ntoa(from.sin_addr));
            pair.second.active = false;
            udp_to_session.erase(MakeClientKey(pair.second.client_addr));
            ip_to_session.erase(ip);
        }
    }

    uint64_t sessionKey = ((uint64_t)GetTickCount64() << 32) ^ (uint64_t)from.sin_addr.s_addr ^ port;

    Session& s = sessions[sessionKey];
    s.key = sessionKey;
    s.client_addr = from;
    s.udp_addr = from;
    s.udp_ready = true;
    s.client_addr_saved = true;
    s.udp_seq_out = 0;
    s.last_seq = 0;
    s.lobby_initialized = false;
    s.lobby_step = 0;
    s.waiting_for_ack = false;
    s.waiting_for_53 = false;
    s.connection_success_sent = false;
    s.active = true;
    s.timed_out = false;
    s.is_idle = false;
    s.last_packet_received = GetTickCount();

    udp_to_session[addrKey] = sessionKey;
    ip_to_session[ip] = sessionKey;

    PrintTime();
    printf("[UDP] New session created: %llu, %s:%d\n",
           sessionKey, inet_ntoa(from.sin_addr), port);

    return &s;
}

void HandleUDP(SOCKET udp, BYTE* buffer, int len, sockaddr_in& from, int fromLen) {
    if (len < 4) {
        PrintTime();
        printf("[UDP] Packet too short: %d bytes\n", len);
        return;
    }

    BYTE seq = buffer[0];
    BYTE remoteSeq = buffer[1];
    BYTE ackBits = buffer[2];
    BYTE type = buffer[3];

    // Логируем ВСЕ пакеты кроме 0xFC (ACK)
    if (type != 0xFC) {
        PrintTime();
        printf("[UDP <<<] type=0x%02X, seq=%d, remoteSeq=%d, ackBits=0x%02X, len=%d\n",
               type, seq, remoteSeq, ackBits, len);
        DumpIncomingPacket(buffer, len, "  ");
    }

    Session* s = FindOrCreateSession(from);
    if (!s) {
        PrintTime();
        printf("[UDP WARN] No session\n");
        return;
    }

    s->last_packet_received = GetTickCount();
    s->timed_out = false;
    s->is_idle = false;
    s->udp_addr = from;
    s->last_seq = seq;
    s->lastPacketTime = GetTickCount();

    if (s->waiting_for_53 && type == 0x53) {
        s->waiting_for_53 = false;
        s->lobby_step = 1;
        PrintTime();
        printf("[UDP] Session restored from idle state\n");
    }

    // ===== 0x2E - Session Reset =====
    if (type == 0x2E) {
        PrintTime();
        printf("[UDP] Session Reset from %s:%d\n",
               inet_ntoa(from.sin_addr), ntohs(from.sin_port));

        uint8_t result = buffer[4];
        uint32_t reason = *(uint32_t*)(buffer + 5);
        PrintTime();
        printf("[UDP] Session Reset: result=%d, reason=%d\n", result, reason);

        s->lobby_initialized = false;
        s->lobby_step = 0;
        s->waiting_for_ack = false;
        s->waiting_for_53 = false;
        s->connection_success_sent = false;
        s->account_name_sent = false;
        s->profile_sent = false;
        s->items_sent = false;
        s->prices_sent = false;
        s->settings_sent = false;
        s->state_sent = false;
        s->last_valid_data_seq = 0;

        SendUDP_ACK(s, udp, seq);
        SendConnectionSuccess(s, udp);

        s->lastKeepAlive = GetTickCount();
        s->lastKeepAliveSent = GetTickCount();
        return;
    }

    // ===== 0xFC - ACK =====
    if (type == 0xFC) {
        s->last_valid_data_seq = seq;
        s->lastKeepAlive = GetTickCount();

        SendUDP_ACK(s, udp, seq);

        if (s->waiting_for_ack) {
            if (remoteSeq == s->last_sent_seq) {
                HandleLobbyACK(s, udp, remoteSeq);
            } else {
                PrintTime();
                printf("[UDP] ACK mismatch: got %d, waiting for %d\n", remoteSeq, s->last_sent_seq);
            }
        }
        return;
    }

    // Отправляем ACK для всех остальных пакетов
    SendUDP_ACK(s, udp, seq);

    // ===== 0x50 - Hardware Info =====
    if (type == 0x50) {
        PrintTime();
        printf("[UDP] Hardware Info (0x50) received\n");
        s->last_seq = seq;

        s->waiting_for_53 = true;
        s->time_53_start = GetTickCount();
        s->time_53_timeout = 5000;

        PrintTime();
        printf("[UDP] Waiting for 0x53 (timeout: %d ms)\n", s->time_53_timeout);
        return;
    }

    // ===== 0x53 - System Info =====
    if (type == 0x53) {
        PrintTime();
        printf("[UDP] System Info (0x53) received!\n");
        ParsePacket53(buffer, len);

        s->waiting_for_53 = false;

        if (!s->lobby_initialized) {
            PrintTime();
            printf("[UDP] Starting lobby packet chain...\n");
            s->lobby_step = 1;
            SendNextLobbyPacket(s, udp);
        }
        return;
    }

    // ===== 0x45 - ЭКИПИРОВКА =====
    if (type == 0x45) {
        PrintTime();
        printf("[UDP] EQUIP REQUEST (0x4B), len=%d\n", len);
        DumpIncomingPacket(buffer, len, "  ");
        
        SendProfileEquip(s, udp);
        
        return;
    }

    // ===== 0x90 - ИСПОЛЬЗОВАНИЕ ПРЕДМЕТА =====
    if (type == 0x90) {
        PrintTime();
        printf("[UDP] ITEM USE (0x90), len=%d\n", len);
        DumpIncomingPacket(buffer, len, "  ");
        
        if (len >= 8) {
            uint32_t itemId = *(uint32_t*)(buffer + 4);
            uint32_t count = *(uint32_t*)(buffer + 8);
            PrintTime();
            printf("[UDP] Use item: id=%d (0x%04X), count=%d\n", itemId, itemId, count);
        }
        return;
    }

    // ===== 0x91 - ПРИМЕНЕНИЕ ПРЕДМЕТА =====
    if (type == 0x91) {
        PrintTime();
        printf("[UDP] ITEM APPLY (0x91), len=%d\n", len);
        DumpIncomingPacket(buffer, len, "  ");
        
        if (len >= 8) {
            uint32_t itemId = *(uint32_t*)(buffer + 4);
            PrintTime();
            printf("[UDP] Apply item: id=%d (0x%04X)\n", itemId, itemId);
        }
        return;
    }

    if (type == 0x45) {
        PrintTime();
        printf("[UDP] Equip request (0x45), len=%d\n", len);
        DumpIncomingPacket(buffer, len, "  ");
        
        // Структура: relocate_item_descr (20 байт)
        // [slot (4)] [item_id (4)] [unknown1 (4)] [unknown2 (4)] [unknown3 (4)]
        if (len >= 24) {
            uint32_t slot = *(uint32_t*)(buffer + 4);
            uint32_t itemId = *(uint32_t*)(buffer + 8);
            PrintTime();
            printf("[UDP] Equip: slot=%d, itemId=%d (0x%04X)\n", slot, itemId, itemId);
            
            if (slot < 9) {
                s->equipment[slot] = (uint16_t)itemId;
            }
        }
        
        SendUDP_ACK(s, udp, seq);
        SendItems(s, udp);  // Отправляем обновлённый инвентарь
        return;
    }


    // ===== ВСЕ НЕИЗВЕСТНЫЕ ТИПЫ =====
    PrintTime();
    printf("[UDP] UNKNOWN type=0x%02X, seq=%d, remoteSeq=%d, len=%d\n",
           type, seq, remoteSeq, len);
    DumpIncomingPacket(buffer, len, "  ");
}

// ================= UDP СЕРВЕР =================

void KeepAliveThread() {
    while (g_running) {
        Sleep(2000);
        DWORD now = GetTickCount();
        for (auto& pair : sessions) {
            Session* s = &pair.second;
            if (!s->active) continue;
            if (!s->udp_ready) continue;
            if (!s->client_addr_saved) continue;

            if (now - s->last_packet_received > 30000) {
                continue;
            }

            if (!s->lobby_initialized) {
                continue;
            }

            if (now - s->lastKeepAliveSent >= 3000) {
                BYTE keepAlive[4];
                keepAlive[0] = s->udp_seq_out++;
                keepAlive[1] = (BYTE)s->last_seq;
                keepAlive[2] = 0x10;
                keepAlive[3] = 0xFC;

                sendto(g_udp_socket, (char*)keepAlive, sizeof(keepAlive), 0,
                       (sockaddr*)&s->client_addr, sizeof(s->client_addr));

                s->lastKeepAliveSent = now;
                PrintTime();
                printf("[UDP >>>] Keep-Alive: seq=%d, remote_seq=%d\n",
                       keepAlive[0], keepAlive[1]);
            }
        }
    }
}

void CheckTimeoutsThread() {
    while (g_running) {
        Sleep(500);

        DWORD now = GetTickCount();

        for (auto& pair : sessions) {
            Session* s = &pair.second;
            if (!s->active) continue;
            if (!s->udp_ready) continue;

            // Проверка таймаута 0x53 (5 секунд)
            if (s->waiting_for_53) {
                if (now - s->time_53_start > s->time_53_timeout) {
                    PrintTime();
                    printf("[UDP] Timeout waiting for 0x53 (after %d ms), starting lobby chain anyway...\n",
                           (int)(now - s->time_53_start));
                    s->waiting_for_53 = false;
                    s->lobby_step = 1;
                    SendNextLobbyPacket(s, g_udp_socket);
                }
                continue;
            }

            // Idle timeout
            if (!s->lobby_initialized && s->lobby_step == 0 && !s->waiting_for_53) {
                if (now - s->last_packet_received > s->session_timeout) {
                    PrintTime();
                    printf("[UDP] Session %llu idle for %d ms (waiting for client reconnect)\n",
                           s->key, (int)(now - s->last_packet_received));

                    s->lobby_initialized = false;
                    s->lobby_step = 0;
                    s->waiting_for_ack = false;
                    s->waiting_for_53 = true;
                    s->time_53_start = now;
                    s->time_53_timeout = 5000;
                    s->is_idle = true;
                    s->connection_success_sent = false;
                    s->account_name_sent = false;
                    s->profile_sent = false;
                    s->items_sent = false;
                    s->prices_sent = false;
                    s->settings_sent = false;
                    s->state_sent = false;
                }
                continue;
            }

            // ACK timeout
            if (s->waiting_for_ack) {
                if (now - s->last_packet_sent_time > s->ack_timeout) {
                    if (now - s->last_packet_received < 30000) {
                        PrintTime();
                        printf("[UDP] ACK timeout for seq=%d, resending...\n", s->last_sent_seq);

                        switch (s->lobby_step) {
                            case 1:  SendAccountName(s, g_udp_socket); break;
                            case 2:  SendProfile(s, g_udp_socket); break;
                            case 3:  SendItems(s, g_udp_socket); break;
                            case 4:  SendPrices(s, g_udp_socket); break;
                            case 5:  SendProgress(s, g_udp_socket); break;
                            case 6:  SendSettings(s, g_udp_socket); break;
                            case 7:  SendState(s, g_udp_socket); break;
                            case 8:  SendB0(s, g_udp_socket); break;
                            case 9:  SendClearProfile(s, g_udp_socket); break;
                            //case 10:  Send93(s, g_udp_socket); break;
                        }

                        s->last_packet_sent_time = now;
                    } else {
                        PrintTime();
                        printf("[UDP] Client %llu silent for %d ms, stopping retransmissions\n",
                               s->key, (int)(now - s->last_packet_received));
                        s->waiting_for_ack = false;
                        s->lobby_step = 0;
                    }
                }
            }
        }
    }
}

void RunUDPServer() {
    g_udp_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_udp_socket == INVALID_SOCKET) {
        printf("[-] UDP socket failed\n");
        return;
    }

    int recvBufSize = 65536;
    setsockopt(g_udp_socket, SOL_SOCKET, SO_RCVBUF, (char*)&recvBufSize, sizeof(recvBufSize));

    sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_port = htons(UDP_PORT);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(g_udp_socket, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        printf("[-] UDP bind failed: %d\n", WSAGetLastError());
        closesocket(g_udp_socket);
        return;
    }

    printf("[+] UDP server listening on port %d\n", UDP_PORT);

    std::thread keepAlive(KeepAliveThread);
    keepAlive.detach();

    std::thread timeoutThread(CheckTimeoutsThread);
    timeoutThread.detach();

    BYTE buffer[65536];

    while (g_running) {
        sockaddr_in from;
        int fromLen = sizeof(from);
        int len = recvfrom(g_udp_socket, (char*)buffer, sizeof(buffer), 0, (sockaddr*)&from, &fromLen);
        if (len <= 0) continue;
        HandleUDP(g_udp_socket, buffer, len, from, fromLen);
    }
}

// ================= TCP ОБРАБОТЧИК =================

void HandleClient(SOCKET client) {
    PrintTime();
    printf("[+] Client connected\n");
    uint64_t sessionKey = ((uint64_t)GetTickCount64() << 32) ^ (uint64_t)client;

    Session& s = sessions[sessionKey];
    s.tcp = client;
    s.key = sessionKey;
    s.tcp_ready = true;
    s.tcp_closed = false;
    s.udp_ready = false;
    s.state = 0;
    s.udp_seq_out = 1;
    s.lobby_initialized = false;
    s.connection_success_sent = false;
    s.client_addr_saved = false;
    s.account_name_sent = false;
    s.profile_sent = false;
    s.items_sent = false;
    s.prices_sent = false;
    s.settings_sent = false;
    s.state_sent = false;
    s.active = true;
    s.timed_out = false;
    s.is_idle = false;
    s.last_packet_received = GetTickCount();

    BYTE loginBuf[1024];
    int loginSize = recv(client, (char*)loginBuf, sizeof(loginBuf), 0);
    if (loginSize <= 0) {
        PrintTime();
        printf("[-] LOGIN fail\n");
        closesocket(client);
        s.tcp_ready = false;
        s.tcp_closed = true;
        return;
    }
    LogPacket("C->S", "LOGIN", loginBuf, loginSize);

    std::vector<BYTE> challenge;
    challenge.push_back(0x00);
    challenge.push_back(0x00);
    DWORD keySize = (DWORD)publicKeyDER.size();
    challenge.push_back((BYTE)(keySize));
    challenge.push_back((BYTE)(keySize >> 8));
    challenge.push_back((BYTE)(keySize >> 16));
    challenge.push_back((BYTE)(keySize >> 24));
    challenge.insert(challenge.end(), publicKeyDER.begin(), publicKeyDER.end());
    challenge.insert(challenge.end(), {0,0,0,0});

    SendPacket(client, 13, challenge);
    PrintTime();
    printf("[>>>] Challenge sent\n");

    BYTE secureBuf[256];
    int secureSize = recv(client, (char*)secureBuf, sizeof(secureBuf), 0);
    if (secureSize <= 0) {
        PrintTime();
        printf("[-] SECURE fail\n");
        closesocket(client);
        s.tcp_ready = false;
        s.tcp_closed = true;
        return;
    }
    LogPacket("C->S", "SECURE", secureBuf, secureSize);

    std::vector<BYTE> succ;
    succ.push_back(0x00);
    succ.push_back(0x01); succ.push_back(0x00);
    succ.push_back(0x00); succ.push_back(0x00);
    succ.push_back(0x01); succ.push_back(0x00);
    succ.push_back(0x00); succ.push_back(0x7F);
    succ.push_back(0xE9); succ.push_back(0xFD);

    SendPacket(client, 11, succ);
    PrintTime();
    printf("[>>>] SignInSuccess sent\n");

    PrintTime();
    printf("[*] TCP handshake complete\n");
    s.tcp_ready = false;
    s.tcp_closed = true;
}

// ===== ЗАГРУЗКА ПАКЕТОВ =====
bool LoadPackets() {
    if (!g_packet_loader.LoadAll()) {
        printf("[-] Failed to load packets\n");
        return false;
    }

    printf("\n[+] Loaded packet templates:\n");
    for (uint8_t type : {0x80, 0x8F, 0x87, 0x89, 0x8B, 0x8C, 0x9D, 0x85, 0xAE, 0xB0}) {
        const PacketTemplate* tmpl = g_packet_loader.GetTemplate(type);
        if (tmpl) {
            printf("  [0x%02X] ", type);
            g_packet_loader.PrintPacket(tmpl);
        } else {
            printf("  [0x%02X] NOT FOUND\n", type);
        }
    }
    printf("\n");
    return true;
}

// ================= MAIN =================

int main() {

    printf("\n");
    printf("===================================================\n");
    printf("|     Survarium Emulator v22.0 (LZMA2 SUPPORT)    |\n");
    printf("===================================================\n\n");

    // ★★★ ИНИЦИАЛИЗАЦИЯ LZMA2 ★★★
    //printf("[*] Initializing LZMA2...\n");
    //if (!LZMAWrapper::Init()) {
    //    printf("[!] LZMA2 not available, inventory will be empty\n");
    //}

    printf("[*] Loading packet templates...\n");
    LoadPackets();

    printf("[*] Generating RSA key...\n");
    if (!GenerateRSAKey()) {
        printf("[-] RSA generation failed!\n");
        return 1;
    }

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        printf("[-] WSAStartup failed\n");
        return 1;
    }

    std::thread udpThread(RunUDPServer);
    udpThread.detach();

    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == INVALID_SOCKET) {
        printf("[-] TCP socket failed\n");
        WSACleanup();
        return 1;
    }

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(TCP_PORT);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(listenSock, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        printf("[-] TCP bind failed: %d\n", WSAGetLastError());
        closesocket(listenSock);
        WSACleanup();
        return 1;
    }

    if (listen(listenSock, SOMAXCONN) == SOCKET_ERROR) {
        printf("[-] TCP listen failed: %d\n", WSAGetLastError());
        closesocket(listenSock);
        WSACleanup();
        return 1;
    }

    printf("[+] TCP server listening on port %d\n", TCP_PORT);
    printf("[+] UDP server listening on port %d\n\n", UDP_PORT);
    printf("[*] Waiting for clients...\n\n");

    while (g_running) {
        sockaddr_in clientAddr;
        int len = sizeof(clientAddr);
        SOCKET client = accept(listenSock, (sockaddr*)&clientAddr, &len);
        if (client != INVALID_SOCKET) {
            PrintTime();
            printf("[+] Incoming TCP connection\n");
            std::thread clientThread(HandleClient, client);
            clientThread.detach();
        }
    }

    closesocket(listenSock);
    WSACleanup();

    //LZMAWrapper::Cleanup();

    return 0;
}