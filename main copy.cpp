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

#include "ProfileBuilder.h"     // 0x87
#include "Packet83Builder.h"    // 0x83
#include "Packet89Builder.h"    // 0x89
#include "ModuleGenerator.h"    // module generator
#include "PacketB3Builder.h"    // 0xB3


#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "advapi32.lib")

#define TCP_PORT 65000
#define UDP_PORT 65001
#define PACKETS_DIR "packets/"
#define MAX_SLOTS 23

Packet89Builder g_items89;
std::unordered_map<uint16_t, PacketB3Builder::WeaponConfig> g_weaponConfigs;
//std::vector<Packet89Builder::ModEntry> allMods;
std::unordered_map<uint16_t, std::vector<Packet89Builder::SlotMod>> g_weaponMods;
std::unordered_map<uint16_t, std::vector<PacketB3Builder::WeaponConfig>> tmpCfgs;

// ================= PACKET LOADER =================
struct PacketTemplate {
    uint8_t type;
    uint8_t version;
    std::vector<uint8_t> data;
};

class PacketLoader {
private:
    std::unordered_map<uint8_t, PacketTemplate> templates;
    std::string packets_dir;

    std::string trim(const std::string& s) {
        size_t f = s.find_first_not_of(" \t\r\n");
        if (f == std::string::npos) return "";
        size_t l = s.find_last_not_of(" \t\r\n");
        return s.substr(f, l - f + 1);
    }

    uint8_t hexByte(const std::string& h) {
        return (uint8_t)std::stoul(h, nullptr, 16);
    }

    bool LoadFile(const std::string& filename) {
        std::ifstream file(filename);
        if (!file.is_open()) return false;
        std::string line;
        PacketTemplate t;
        t.type = 0; t.version = 10;
        bool has_type = false;

        while (std::getline(file, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#') continue;
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string key = trim(line.substr(0, eq));
            std::string val = trim(line.substr(eq + 1));

            if (key == "type") { t.type = hexByte(val); has_type = true; }
            else if (key == "version") { t.version = hexByte(val); }
            else if (key.find("data[") == 0) {
                size_t s1 = key.find('['), s2 = key.find(']');
                if (s1 != std::string::npos && s2 != std::string::npos) {
                    int idx = std::stoi(key.substr(s1 + 1, s2 - s1 - 1));
                    uint8_t v = hexByte(val);
                    if (idx >= (int)t.data.size()) t.data.resize(idx + 1, 0);
                    t.data[idx] = v;
                }
            }
        }
        if (has_type && t.type != 0) { templates[t.type] = t; return true; }
        return false;
    }

public:
    PacketLoader(const std::string& dir = PACKETS_DIR) : packets_dir(dir) {}

    bool LoadAll() {
        const char* files[] = {
            "0x80.txt","0x8F.txt","0x87.txt","0x89.txt",
            "0x8B.txt","0x8C.txt","0x9D.txt","0x85.txt","0xB0.txt", nullptr
        };
        int loaded = 0;
        for (int i = 0; files[i]; i++) {
            std::string path = packets_dir + files[i];
            if (LoadFile(path)) { loaded++; printf("[+] Loaded %s\n", files[i]); }
            else printf("[-] Failed %s\n", files[i]);
        }
        printf("[+] Loaded %d templates\n", loaded);
        return loaded > 0;
    }

    const PacketTemplate* Get(uint8_t type) const {
        auto it = templates.find(type);
        return (it != templates.end()) ? &it->second : nullptr;
    }
};

// ================= GLOBALS =================
HCRYPTPROV hProv = 0;
HCRYPTKEY hKey = 0;
std::vector<BYTE> publicKeyDER;
SOCKET g_udp_socket = INVALID_SOCKET;
bool g_running = true;
std::mutex session_mutex;
PacketLoader g_loader;

// ================= SESSION =================
struct Session {
    SOCKET tcp = 0;
    sockaddr_in client_addr{};
    uint64_t key = 0;
    uint32_t last_seq = 0;
    uint32_t remote_id = 0;
    uint8_t ack_byte = 0x10;

    bool tcp_ready = false;
    bool udp_ready = false;
    uint16_t udp_seq_out = 0;
    uint8_t last_sent_seq = 0;
    bool waiting_for_ack = false;
    DWORD last_packet_sent_time = 0;
    DWORD last_packet_received = 0;
    DWORD lastKeepAliveSent = 0;
    bool lobby_initialized = false;
    bool connection_success_sent = false;
    bool client_addr_saved = false;
    bool active = true;
    int lobby_step = 0;
    int ack_timeout = 3000;
    bool waiting_for_53 = false;
    DWORD time_53_start = 0;
    uint8_t last_order_id = 0;
    std::string player_name = "TestPlayer";

    bool workshop_open = false;
    int workshop_60_count = 0;

    ProfileBuilder profile;
};

std::unordered_map<uint64_t, Session> sessions;
std::unordered_map<uint64_t, uint64_t> udp_to_session;
std::unordered_map<uint32_t, uint64_t> ip_to_session;

// ================= PROTOTYPES =================
void PrintTime();
bool GenerateRSAKey();
bool RecvAll(SOCKET s, BYTE* b, int n);
void SendPacket(SOCKET s, BYTE t, const std::vector<BYTE>& d);
uint64_t MakeKey(const sockaddr_in& a);
void DumpHex(const uint8_t* data, size_t size);
void BuildUDPHeader(Session* s, uint8_t* pkt, uint8_t type, uint16_t remote_seq);
void SendUDP_ACK(Session* s, SOCKET u, uint16_t ackSeq);
void SendFromConfig(Session* s, SOCKET u, uint8_t type, const char* name);
void SendItems(Session* s, SOCKET u);
void SendProfile(Session* s, SOCKET u);
void SendEquipResponse(Session* s, SOCKET u, uint32_t instanceId, uint8_t action);
void SendForceModelUpdate(Session* s, SOCKET u);
Session* FindOrCreateSession(sockaddr_in& from);
void HandleUDP(SOCKET u, BYTE* buf, int len, sockaddr_in& from, int fl);
void RunUDPServer();
void HandleClient(SOCKET c);
void KeepAliveThread();
void CheckTimeoutsThread();
void SendNextLobbyPacket(Session* s, SOCKET u);
void HandleLobbyACK(Session* s, SOCKET u, uint16_t ack);

// ================= HELPERS =================
void PrintTime() {
    SYSTEMTIME st; GetLocalTime(&st);
    printf("[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

void DumpHex(const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; i += 16) {
        printf("  %04X: ", (unsigned)i);
        for (size_t j = 0; j < 16 && i + j < size; j++)
            printf("%02X ", data[i + j]);
        for (size_t j = (size - i < 16 ? size - i : 16); j < 16; j++)
            printf("   ");
        printf(" ");
        for (size_t j = 0; j < 16 && i + j < size; j++) {
            uint8_t c = data[i + j];
            printf("%c", (c >= 32 && c <= 126) ? c : '.');
        }
        printf("\n");
    }
}

// ================= RSA =================
bool GenerateRSAKey() {
    if (!CryptAcquireContextA(&hProv, NULL, MS_ENHANCED_PROV_A, PROV_RSA_FULL, CRYPT_NEWKEYSET)) {
        if (GetLastError() == NTE_EXISTS) {
            if (!CryptAcquireContextA(&hProv, NULL, MS_ENHANCED_PROV_A, PROV_RSA_FULL, 0)) return false;
        } else return false;
    }
    if (!CryptGenKey(hProv, AT_KEYEXCHANGE, 1024 << 16, &hKey)) return false;

    DWORD bs = 0;
    CryptExportKey(hKey, 0, PUBLICKEYBLOB, 0, NULL, &bs);
    std::vector<BYTE> blob(bs);
    CryptExportKey(hKey, 0, PUBLICKEYBLOB, 0, blob.data(), &bs);

    RSAPUBKEY* rk = (RSAPUBKEY*)(blob.data() + sizeof(BLOBHEADER));
    BYTE* modLE = blob.data() + sizeof(BLOBHEADER) + sizeof(RSAPUBKEY);
    DWORD ms = rk->bitlen / 8;
    std::vector<BYTE> modBE(ms);
    for (DWORD i = 0; i < ms; i++) modBE[i] = modLE[ms - 1 - i];

    size_t si = 0, as = ms;
    if (modBE[0] == 0x00) { si = 1; as = ms - 1; }
    if (as < 128) {
        std::vector<BYTE> nm(128); nm[0] = 0;
        memcpy(nm.data() + 1, modBE.data() + si, as);
        modBE = nm; si = 0; as = 128;
    }

    std::vector<BYTE> der;
    der.push_back(0x30); der.push_back(0x81);
    der.push_back((BYTE)(3 + (as + 1) + 2 + 3));
    der.push_back(0x02); der.push_back(0x81); der.push_back((BYTE)(as + 1)); der.push_back(0x00);
    der.insert(der.end(), modBE.begin() + si, modBE.end());
    der.push_back(0x02); der.push_back(0x03);
    der.push_back(0x01); der.push_back(0x00); der.push_back(0x01);
    publicKeyDER = der;
    printf("[+] RSA generated (%zu bytes)\n", publicKeyDER.size());
    return true;
}

// ================= TCP =================
bool RecvAll(SOCKET s, BYTE* b, int n) {
    int t = 0;
    while (t < n) { int r = recv(s, (char*)b + t, n - t, 0); if (r <= 0) return false; t += r; }
    return true;
}

void SendPacket(SOCKET s, BYTE t, const std::vector<BYTE>& d) {
    BYTE sz = (BYTE)(1 + d.size());
    std::vector<BYTE> p; p.push_back(sz); p.push_back(t);
    p.insert(p.end(), d.begin(), d.end());
    send(s, (char*)p.data(), p.size(), 0);
    PrintTime(); printf("[S->C] type=%d, %d bytes\n", t, p.size());
}

// ================= UDP CORE =================
uint64_t MakeKey(const sockaddr_in& a) {
    return ((uint64_t)a.sin_addr.s_addr << 16) | ntohs(a.sin_port);
}

void BuildUDPHeader(Session* s, uint8_t* pkt, uint8_t type, uint16_t remote_seq) {
    uint16_t seq = s->udp_seq_out & 0x1FF;
    uint16_t remote = remote_seq & 0x1FF;

    pkt[0] = seq & 0xFF;
    pkt[1] = remote & 0xFF;

    uint8_t ack_byte = 0x10;
    ack_byte |= ((seq >> 8) & 1) << 1;
    ack_byte |= ((remote >> 8) & 1) << 2;
    pkt[2] = ack_byte;
    pkt[3] = type;

    s->udp_seq_out = (s->udp_seq_out + 1) & 0x1FF;
}

void SendUDP_ACK(Session* s, SOCKET u, uint16_t ackSeq) {
    BYTE pkt[4];
    BuildUDPHeader(s, pkt, 0xFC, ackSeq);
    sendto(u, (char*)pkt, 4, 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));
}

// ===== PACKET FROM CONFIG =====
void SendFromConfig(Session* s, SOCKET u, uint8_t type, const char* name) {
    const PacketTemplate* tmpl = g_loader.Get(type);
    if (!tmpl) {
        PrintTime(); printf("[UDP] ERROR: 0x%02X not found!\n", type);
        return;
    }

    std::vector<uint8_t> pkt(4 + tmpl->data.size());
    BuildUDPHeader(s, pkt.data(), type, (uint16_t)s->last_seq);
    memcpy(&pkt[4], tmpl->data.data(), tmpl->data.size());
    // pkt[4] = data[0] из шаблона — НЕ перезаписываем

    if (pkt[4] > s->last_order_id)
        s->last_order_id = pkt[4];

    sendto(u, (char*)pkt.data(), pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));

    PrintTime();
    printf("[UDP >>>] %s 0x%02X: oid=%d, size=%zu\n", name, type, pkt[4], pkt.size());
    DumpHex(pkt.data(), pkt.size());
}

// ===== PROFILE 0x87 =====
void SendProfile(Session* s, SOCKET u) {
    if (!s->profile.ready) return;

    auto body = s->profile.Build();
    std::vector<uint8_t> pkt(4 + body.size());
    BuildUDPHeader(s, pkt.data(), 0x87, (uint16_t)s->last_seq);
    memcpy(&pkt[4], body.data(), body.size());

    uint8_t oid;
    if (s->lobby_initialized) {
        oid = s->last_order_id + 1;   // после лобби: инкрементный
        s->last_order_id = oid;
    } else {
        oid = 0x02;                    // в лобби: фиксированный
    }
    pkt[4] = oid;

    sendto(u, (char*)pkt.data(), pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));

    PrintTime();
    printf("[UDP >>>] Profile 0x87: oid=%d, size=%zu, items=%d\n",
           oid, pkt.size(), body[58]);
    DumpHex(pkt.data(), pkt.size());
}

// ===== ITEMS 0x89 =====
void SendItems(Session* s, SOCKET u) {
    if (!g_items89.ready) {
        PrintTime();
        printf("[UDP] ERROR: items not generated!\n");
        return;
    }

    // Динамический oid
    uint8_t oid = s->last_order_id + 1;

    auto body = g_items89.BuildBody(oid);
    std::vector<uint8_t> pkt(4 + body.size());
    BuildUDPHeader(s, pkt.data(), 0x89, (uint16_t)s->last_seq);
    memcpy(&pkt[4], body.data(), body.size());

    s->last_order_id = oid;

    // ===== HEX-ДАМП ПОСЛЕ СОЗДАНИЯ pkt =====
    PrintTime();
    printf("[89] FULL hex dump: oid=%d, items=%u, size=%zu\n",
           oid, g_items89.item_count, pkt.size());
    DumpHex(pkt.data(), pkt.size());

    sendto(u, (char*)pkt.data(), pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
}

// ===== 0x83 =====
void Send83(Session* s, SOCKET u, const std::vector<uint8_t>& payload) {
    uint8_t oid = s->last_order_id + 1;
    std::vector<uint8_t> pkt(4 + 1 + payload.size());  // header + order_id + payload
    BuildUDPHeader(s, pkt.data(), 0x83, (uint16_t)s->last_seq);
    pkt[4] = oid;
    memcpy(&pkt[5], payload.data(), payload.size());
    s->last_order_id = oid;

    sendto(u, (char*)pkt.data(), pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));

    PrintTime();
    printf("[UDP >>>] 0x83: oid=%d, sub='%c', size=%zu\n",
           oid, payload[0], pkt.size());
    DumpHex(pkt.data(), pkt.size());
}


// ===== 0x83/'E'/7 =====
void SendEquipResponse(Session* s, SOCKET u, uint32_t instanceId, uint8_t action) {
    uint8_t oid = s->last_order_id + 1;
    uint8_t pkt[16] = {};
    BuildUDPHeader(s, pkt, 0x83, (uint16_t)s->last_seq);
    pkt[4]  = oid;
    pkt[5]  = 0x45;
    pkt[6]  = 0x07;
    pkt[7]  = action;
    pkt[8]  = instanceId & 0xFF;
    pkt[9]  = (instanceId >> 8) & 0xFF;
    pkt[10] = (instanceId >> 16) & 0xFF;
    pkt[11] = (instanceId >> 24) & 0xFF;
    pkt[12] = 0; pkt[13] = 0; pkt[14] = 0; pkt[15] = 0;

    sendto(u, (char*)pkt, sizeof(pkt), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    s->last_order_id = oid;

    PrintTime();
    printf("[UDP >>>] 0x83/E/7: oid=%d, inst=0x%08X, action=%d\n", oid, instanceId, action);
    DumpHex(pkt, sizeof(pkt));
}

// ===== 0x83/'H'/5 — FORCE MODEL UPDATE =====
void SendForceModelUpdate(Session* s, SOCKET u) {
    uint8_t oid = s->last_order_id + 1;
    uint8_t pkt[8];
    BuildUDPHeader(s, pkt, 0x83, (uint16_t)s->last_seq);
    pkt[4] = oid;
    pkt[5] = 0x48;
    pkt[6] = 0x05;
    pkt[7] = 0x00;

    sendto(u, (char*)pkt, sizeof(pkt), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    s->last_order_id = oid;

    PrintTime();
    printf("[UDP >>>] 0x83/H/5: oid=%d (model update)\n", oid);
    DumpHex(pkt, sizeof(pkt));
}

// ===== 0xB3 — WORKSHOP =====
void SendB3(Session* s, SOCKET u, uint16_t dictId,
            const std::unordered_map<uint16_t, PacketB3Builder::WeaponConfig>& cfgs) {
    auto body = PacketB3Builder::Build(dictId, cfgs);
    
    uint8_t oid = s->last_order_id + 1;
    std::vector<uint8_t> pkt(4 + 1 + body.size());  // header + oid + body
    
    BuildUDPHeader(s, pkt.data(), 0xB3, (uint16_t)s->last_seq);
    pkt[4] = oid;                                    // oid в pkt[4]
    memcpy(&pkt[5], body.data(), body.size());       // body в pkt[5..]
    s->last_order_id = oid;

    sendto(u, (char*)pkt.data(), pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));

    PrintTime();
    printf("[UDP >>>] 0xB3: oid=%d, dictId=0x%04X, size=%zu\n",
           oid, dictId, pkt.size());
    DumpHex(pkt.data(), pkt.size());
}

void SendWorkshopData(Session* s, SOCKET u, uint16_t dictId) {
    uint8_t oid = s->last_order_id + 1;

    static const char* slot_names[] = {
        "fire_point",
        "aim",
        "body_aim",
        "charging_handle",
        "scope_dovetail",
        "pistolgrip",
        "forend",
    };
    int slot_count = 7;

    // 5 (header+oid) + 2+4+4+4 (fields) + 65*7 (slots) + 4 (count2)
    int total = 5 + 14 + 65 * slot_count + 4;
    std::vector<uint8_t> pkt(total);

    BuildUDPHeader(s, pkt.data(), 0xB3, (uint16_t)s->last_seq);
    pkt[4] = oid;

    int o = 5;
    *(uint16_t*)&pkt[o] = dictId;     o += 2;
    *(uint32_t*)&pkt[o] = 0;          o += 4;
    *(uint32_t*)&pkt[o] = 0;          o += 4;
    *(uint32_t*)&pkt[o] = slot_count; o += 4;

    for (int i = 0; i < slot_count; i++) {
        memset(&pkt[o], 0, 65);
        strncpy((char*)&pkt[o], slot_names[i], 64);
        o += 65;
    }

    *(uint32_t*)&pkt[o] = 0; o += 4;  // count2 = 0

    sendto(u, (char*)pkt.data(), o, 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    s->last_order_id = oid;

    PrintTime();
    printf("[UDP >>>] 0xB3: oid=%d, dictId=0x%04X, slots=%d, size=%d\n",
           oid, dictId, slot_count, o);
}

// ================= LOBBY FLOW =================
void SendNextLobbyPacket(Session* s, SOCKET u) {
    if (s->lobby_initialized) return;
    PrintTime(); printf("[UDP] Lobby step %d\n", s->lobby_step);

    switch (s->lobby_step) {
        case 1: SendFromConfig(s, u, 0x8F, "AccountName"); break;
        case 2: SendItems(s, u); break;
        case 3: SendProfile(s, u); break;
        case 4: SendFromConfig(s, u, 0x8B, "Prices"); break;
        case 5: SendFromConfig(s, u, 0x9D, "Settings"); break;
        case 6: SendFromConfig(s, u, 0x8C, "Progress"); break;
        case 7: SendFromConfig(s, u, 0x85, "State"); break;
        case 8: SendFromConfig(s, u, 0xB0, "Finalize"); break;
        case 9:
            s->lobby_initialized = true;
            PrintTime(); printf("[UDP] Lobby complete!\n");
            Send83(s, u, Packet83Builder::ForceModelUpdate());
            break;
    }

    if (s->lobby_step < 9) {
        s->last_sent_seq = (uint8_t)((s->udp_seq_out - 1) & 0xFF);
        s->waiting_for_ack = true;
        s->last_packet_sent_time = GetTickCount();
    }
}

void HandleLobbyACK(Session* s, SOCKET u, uint16_t ack) {
    if ((uint8_t)(ack & 0xFF) == s->last_sent_seq && s->waiting_for_ack) {
        s->waiting_for_ack = false;
        s->lobby_step++;
        if (s->lobby_step > 9) s->lobby_initialized = true;
        else SendNextLobbyPacket(s, u);
    }
}

// ================= SESSION MANAGEMENT =================
Session* FindOrCreateSession(sockaddr_in& from) {
    std::lock_guard<std::mutex> lock(session_mutex);
    uint64_t ak = MakeKey(from);
    uint32_t ip = from.sin_addr.s_addr;

    auto ipIt = ip_to_session.find(ip);
    if (ipIt != ip_to_session.end()) {
        auto sit = sessions.find(ipIt->second);
        if (sit != sessions.end() && sit->second.active) {
            Session* s = &sit->second;
            udp_to_session.erase(MakeKey(s->client_addr));
            s->client_addr = from;
            udp_to_session[ak] = ipIt->second;
            return s;
        }
    }

    auto it = udp_to_session.find(ak);
    if (it != udp_to_session.end()) {
        auto sit = sessions.find(it->second);
        if (sit != sessions.end() && sit->second.active) return &sit->second;
    }

    for (auto& p : sessions) {
        if (p.second.client_addr.sin_addr.s_addr == ip && p.second.active) {
            p.second.active = false;
            udp_to_session.erase(MakeKey(p.second.client_addr));
            ip_to_session.erase(ip);
        }
    }

    uint64_t sk = ((uint64_t)GetTickCount64() << 32) ^ (uint64_t)ip ^ ntohs(from.sin_port);
    Session& s = sessions[sk];
    s.key = sk;
    s.client_addr = from;
    s.udp_ready = true;
    s.client_addr_saved = true;
    s.udp_seq_out = 0;
    s.last_seq = 0;
    s.lobby_initialized = false;
    s.lobby_step = 0;
    s.last_order_id = 0;
    s.waiting_for_ack = false;
    s.waiting_for_53 = false;
    s.connection_success_sent = false;
    s.active = true;
    s.last_packet_received = GetTickCount();
    s.player_name = "TestPlayer";

    // Инициализация профиля из кэша
    s.profile.Init(s.player_name.c_str());
    const PacketTemplate* t87 = g_loader.Get(0x87);
    if (t87)
        s.profile.LoadOrCreate(t87->data.data(), (int)t87->data.size());

    udp_to_session[ak] = sk;
    ip_to_session[ip] = sk;
    return &s;
}

// ================= UDP HANDLER =================
void HandleUDP(SOCKET u, BYTE* buf, int len, sockaddr_in& from, int fl) {
    if (len < 4) return;

    uint16_t seq    = buf[0] | (((buf[2] >> 1) & 1) << 8);
    uint16_t remote = buf[1] | (((buf[2] >> 2) & 1) << 8);
    uint8_t ackBits = buf[2];
    uint8_t type    = buf[3];

    if (type != 0xFC) {
        PrintTime();
        printf("[UDP <<<] type=0x%02X, seq=%d, remote=%d, ack=0x%02X, len=%d\n",
               type, seq, remote, ackBits, len);
        DumpHex(buf, len);
    }

    Session* s = FindOrCreateSession(from);
    if (!s) return;
    s->last_packet_received = GetTickCount();
    s->last_seq = seq;

        // ===== 0x45: EQUIP REQUEST =====
        if (type == 0x45) {
            SendUDP_ACK(s, u, seq);

            if (len >= 35) {
                uint8_t  count  = buf[10];
                uint32_t instId = *(uint32_t*)(buf + 11);
                uint16_t dictId = *(uint16_t*)(buf + 15);
                uint8_t  slot   = (buf[17] < buf[18]) ? buf[17] : buf[18];

                int extra_off = 11 + count * 16;
                uint32_t action = (extra_off + 8 <= len)
                    ? *(uint32_t*)(buf + extra_off + 4) : 0x11;
                bool isEquip = (action & 1) != 0;

                PrintTime();
                printf("[UDP] %s: item=0x%04X, slot=%d, inst=0x%08X, action=0x%02X\n",
                    isEquip ? "EQUIP" : "UNEQUIP", dictId, slot, instId, action);


                Send83(s, u, Packet83Builder::InventoryRefresh());

                // 1. Подтверждение
                Send83(s, u, Packet83Builder::EquipConfirm(instId, isEquip ? 1 : 2));

                // 2. Профиль
                if (isEquip)
                    s->profile.EquipItem(dictId, slot, instId);
                else
                    s->profile.UnequipSlot(slot);
                SendProfile(s, u);

                // 3. Обновление инвентаря (UI)
                Send83(s, u, Packet83Builder::InventoryRefresh());

                // 4. Обновление модели
                Send83(s, u, Packet83Builder::ForceModelUpdate());

                PrintTime();
                printf("[UDP] %s complete: 0x%04X slot %d\n",
                    isEquip ? "EQUIP" : "UNEQUIP", dictId, slot);
            }
            return;
        }

        // ===== 0x60: WORKSHOP ACTION =====
        if (type == 0x60 && len > 12) {
            SendUDP_ACK(s, u, seq);

            uint8_t* body = buf + 4;
            uint32_t weaponInst = *(uint32_t*)(body + 2);
            uint16_t weaponDict = *(uint16_t*)(body + 6);
            uint32_t count = *(uint32_t*)(body + 8);

            PrintTime();
            printf("[UDP <<<] 0x60 ACTION: weapon=0x%04X inst=0x%08X, ops=%d\n",
                weaponDict, weaponInst, count);

            // Получаем ссылку на конфиг этого оружия
            auto& cfg = g_weaponConfigs[weaponDict];

            // ===== ВЕКТОР ОПЕРАЦИЙ (ДО цикла!) =====
            std::vector<Packet89Builder::Op> ops;

            int off = 12;
            for (uint32_t i = 0; i < count && off + 15 <= len; i++) {
                uint32_t action   = *(uint32_t*)(body + off); off += 4;
                uint8_t  pad      = body[off++];
                uint32_t instId   = *(uint32_t*)(body + off); off += 4;
                uint16_t dictId   = *(uint16_t*)(body + off); off += 2;
                uint8_t  slotLen  = body[off++];

                std::string slot;
                if (slotLen > 0 && slotLen < 32 && off + slotLen <= len) {
                    slot = std::string((char*)(body + off), slotLen);
                    off += slotLen + 1;
                }
                uint16_t extra  = *(uint16_t*)(body + off); off += 2;
                uint8_t  extra2 = body[off++];

                const char* actName = (action == 1) ? "DETACH" :
                                    (action == 6) ? "BIND"   :
                                    (action == 0) ? "ATTACH" : "?";
                printf("  [%d] %s: module=0x%04X inst=0x%08X slot='%s'\n",
                    i, actName, dictId, instId, slot.c_str());

                // ===== ДОБАВЛЯЕМ ОПЕРАЦИЮ В ВЕКТОР =====
                ops.push_back({ action, instId, dictId, slot });

                // ===== СЕРВЕРНАЯ ЛОГИКА: обновление bindings =====
                if (action == 1) {
                    // DETACH: убрать модуль из bindings (по dictId)
                    auto& b = cfg.bindings;
                    b.erase(std::remove_if(b.begin(), b.end(),
                        [&](const std::pair<std::string,uint16_t>& m){ return m.second == dictId; }),
                        b.end());
                    printf("    -> DETACH applied (removed 0x%04X from bindings)\n", dictId);
                }
                else if (action == 0) {
                    // ATTACH: установить модуль на слот
                    auto& b = cfg.bindings;
                    b.erase(std::remove_if(b.begin(), b.end(),
                        [&](const std::pair<std::string,uint16_t>& m){ return m.first == slot; }),
                        b.end());
                    b.push_back({ slot, dictId });
                    printf("    -> ATTACH applied (slot '%s' = 0x%04X)\n", slot.c_str(), dictId);
                }
                else if (action == 6) {
                    // BIND: привязан к оружию, но не надет
                    // → удалить из bindings (не надет), но оставить owner=weaponDict
                    auto& b = cfg.bindings;
                    b.erase(std::remove_if(b.begin(), b.end(),
                        [&](const std::pair<std::string,uint16_t>& m){ return m.second == dictId; }),
                        b.end());
                    printf("    -> BIND applied (0x%04X removed from bindings, will be binded)\n", dictId);
                }
            }

            // ===== ПЕРЕСБОРКА СОСТОЯНИЯ =====
            cfg.equippedModules.clear();
            for (auto& b : cfg.bindings)
                cfg.equippedModules.push_back(b.second);

            printf("[UDP] Workshop state updated: %zu bindings, %zu ops\n",
                cfg.bindings.size(), ops.size());

            // После обновления g_items89 и отправки 0x89/0xB3:
            // Отправим точечное обновление надетого модуля
            Send83(s, u, Packet83Builder::ReceiveItem(
                0x00002720,     // instId модуля
                0xFFFFFFFF,     // qty=надет
                0x0003,         // owner=dict оружия
                0x07DB          // dictId модуля
            ));

            // 2. Отправить обновлённый 0xB3
            SendB3(s, u, weaponDict, g_weaponConfigs);
            //Send83(s, u, Packet83Builder::InventoryRefresh());

            // ===== ОТПРАВКА ОБНОВЛЕНИЙ КЛИЕНТУ =====
            // 1. Применить операции к 0x89 (сохраняя оригинальные instId!)
            //g_items89.ApplyOperations(ops, weaponDict, weaponInst);
            //g_items89.Rebuild("cache/89_TestPlayer.bin", "cache/89_TestPlayer_encrypt.bin");

            // 3. Отправить обновлённый 0x89
            SendItems(s, u);


            


            SendProfile(s, u);
            // 3. Отправить обновлённый 0x89
            //SendItems(s, u);
            


            // 4. Обновить модель
            //Send83(s, u, Packet83Builder::ForceModelUpdate());

            // 5. Подтвердить сохранение (с weaponInst = 0x2714)
            //Send83(s, u, Packet83Builder::WorkshopClose(weaponInst));

            return;
        }

        // ===== 0x60: WORKSHOP REQUEST =====
        if (type == 0x60) {
            SendUDP_ACK(s, u, seq);
            s->workshop_60_count++;

            if (len >= 8) {
                uint16_t dictId = *(uint16_t*)(buf + 6);
                uint32_t instId = 0;
                auto it = g_items89.dict_to_inst.find(dictId);
                if (it != g_items89.dict_to_inst.end())
                    instId = it->second;

                PrintTime();
                printf("[UDP <<<] 0x60 #%d dictId=0x%04X instId=0x%08X\n",
                    s->workshop_60_count, dictId, instId);

                // 1. Открыть мастерскую
                SendFromConfig(s, u, 0x9D, "Settings");
                // 2. Данные мастерской
                SendB3(s, u, dictId, g_weaponConfigs);
            }
            return;
        }
        

    // ===== 0x2E: Session Reset =====
    if (type == 0x2E) {
        PrintTime(); printf("[UDP] Session Reset\n");
        s->lobby_initialized = false; s->lobby_step = 0;
        s->waiting_for_ack = false; s->waiting_for_53 = false;
        s->connection_success_sent = false;
        s->workshop_open = false;
        s->workshop_60_count = 0;
        s->udp_seq_out = 0;
        s->last_seq = 0;
        s->last_order_id = 0;
        s->workshop_open = false;
        SendUDP_ACK(s, u, 0);
        SendFromConfig(s, u, 0x80, "ConnSuccess");
        return;
    }

    // ===== 0xFC: ACK =====
    if (type == 0xFC) {
        SendUDP_ACK(s, u, seq);
        if (s->waiting_for_ack && (uint8_t)(remote & 0xFF) == s->last_sent_seq)
            HandleLobbyACK(s, u, remote);
        return;
    }

    // ===== ACK for all others =====
    SendUDP_ACK(s, u, seq);

    // ===== 0x50: Hardware Info =====
    if (type == 0x50) {
        PrintTime(); printf("[UDP] Hardware Info\n");
        s->waiting_for_53 = true; s->time_53_start = GetTickCount();
        return;
    }

    // ===== 0x53: System Info =====
    if (type == 0x53) {
        PrintTime(); printf("[UDP] System Info -> lobby start\n");
        s->waiting_for_53 = false;
        if (!s->lobby_initialized) { s->lobby_step = 1; SendNextLobbyPacket(s, u); }
        return;
    }

    // ===== 0xFA: Client keepalive =====
    if (type == 0xFA) return;

    PrintTime(); printf("[UDP] UNKNOWN type=0x%02X\n", type);
}

// ================= THREADS =================
void KeepAliveThread() {
    while (g_running) {
        Sleep(2000);
        bool disable_keepalive = true;
        if (disable_keepalive) continue;

        DWORD now = GetTickCount();
        for (auto& p : sessions) {
            Session* s = &p.second;
            if (!s->active || !s->udp_ready || !s->lobby_initialized) continue;
            if (now - s->lastKeepAliveSent >= 3000) {
                BYTE ka[4];
                BuildUDPHeader(s, ka, 0xFC, (uint16_t)s->last_seq);
                sendto(g_udp_socket, (char*)ka, 4, 0,
                       (sockaddr*)&s->client_addr, sizeof(s->client_addr));
                s->lastKeepAliveSent = now;
            }
        }
    }
}

void CheckTimeoutsThread() {
    while (g_running) {
        Sleep(500);
        DWORD now = GetTickCount();
        for (auto& p : sessions) {
            Session* s = &p.second;
            if (!s->active || !s->udp_ready) continue;

            if (s->waiting_for_53 && now - s->time_53_start > 5000) {
                s->waiting_for_53 = false; s->lobby_step = 1;
                SendNextLobbyPacket(s, g_udp_socket);
                continue;
            }

            if (s->waiting_for_ack && now - s->last_packet_sent_time > s->ack_timeout) {
                if (now - s->last_packet_received < 30000) {
                    SendNextLobbyPacket(s, g_udp_socket);
                    s->last_packet_sent_time = now;
                } else {
                    s->waiting_for_ack = false; s->lobby_step = 0;
                }
            }
        }
    }
}

void RunUDPServer() {
    g_udp_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_udp_socket == INVALID_SOCKET) { printf("[-] UDP socket fail\n"); return; }

    int rb = 65536;
    setsockopt(g_udp_socket, SOL_SOCKET, SO_RCVBUF, (char*)&rb, sizeof(rb));

    sockaddr_in a; a.sin_family = AF_INET;
    a.sin_port = htons(UDP_PORT); a.sin_addr.s_addr = INADDR_ANY;

    if (bind(g_udp_socket, (sockaddr*)&a, sizeof(a)) == SOCKET_ERROR) {
        printf("[-] UDP bind fail: %d\n", WSAGetLastError()); return;
    }
    printf("[+] UDP on port %d\n", UDP_PORT);

    std::thread t1(KeepAliveThread); t1.detach();
    std::thread t2(CheckTimeoutsThread); t2.detach();

    BYTE buf[65536];
    while (g_running) {
        sockaddr_in from; int fl = sizeof(from);
        int len = recvfrom(g_udp_socket, (char*)buf, sizeof(buf), 0, (sockaddr*)&from, &fl);
        if (len > 0) HandleUDP(g_udp_socket, buf, len, from, fl);
    }
}

// ================= TCP HANDLER =================
void HandleClient(SOCKET c) {
    PrintTime(); printf("[+] TCP client connected\n");

    BYTE loginBuf[1024];
    int ls = recv(c, (char*)loginBuf, sizeof(loginBuf), 0);
    if (ls <= 0) { closesocket(c); return; }
    PrintTime(); printf("[C->S] LOGIN (%d bytes)\n", ls);

    std::vector<BYTE> ch;
    ch.push_back(0); ch.push_back(0);
    DWORD ks = (DWORD)publicKeyDER.size();
    ch.push_back((BYTE)ks); ch.push_back((BYTE)(ks >> 8));
    ch.push_back((BYTE)(ks >> 16)); ch.push_back((BYTE)(ks >> 24));
    ch.insert(ch.end(), publicKeyDER.begin(), publicKeyDER.end());
    ch.insert(ch.end(), { 0,0,0,0 });
    SendPacket(c, 13, ch);

    BYTE secBuf[256];
    int ss = recv(c, (char*)secBuf, sizeof(secBuf), 0);
    if (ss <= 0) { closesocket(c); return; }
    PrintTime(); printf("[C->S] SECURE (%d bytes)\n", ss);

    std::vector<BYTE> succ = { 0x00,0x01,0x00,0x00,0x00,0x01,0x00,0x00,0x7F,0xE9,0xFD };
    SendPacket(c, 11, succ);
    PrintTime(); printf("[*] TCP handshake complete\n");
    closesocket(c);
}

// ================= MAIN =================
int main() {
    ModuleGenerator gen(0x10000); 

    printf("\n===================================================\n");
    printf("|  Survarium Emulator v26.0 (ProfileBuilder)      |\n");
    printf("===================================================\n\n");

    if (!g_loader.LoadAll()) { printf("[-] Packet load failed\n"); return 1; }
    if (!GenerateRSAKey()) { printf("[-] RSA failed\n"); return 1; }
    
    // Загрузка баз данных и кэша
    if (!g_items89.Init(
            "items_list.txt",
            "base/items_all.csv",
            "base/items_default_weapon.csv",   // ← 0x89 читает default-модули САМ
            "cache/89_TestPlayer.bin",
            "cache/89_TestPlayer_encrypt.bin")) {
        printf("[-] Items 0x89 init failed\n");
    }

     // Загрузка баз данных для генератора
    if (!gen.LoadDatabase("base/items_spec_pair_mod.csv")) {
        printf("[-] Failed to load module database!\n");
        return 1;
    }


    if (!PacketB3Builder::LoadWeaponConfigs("base/items_default_weapon.csv", g_weaponConfigs)) {printf("[-] Weapon configs load failed\n"); return 1;}
    
    


    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { printf("[-] WSA fail\n"); return 1; }

    std::thread udp(RunUDPServer); udp.detach();

    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in ta = {}; ta.sin_family = AF_INET;
    ta.sin_port = htons(TCP_PORT); ta.sin_addr.s_addr = INADDR_ANY;
    bind(ls, (sockaddr*)&ta, sizeof(ta));
    listen(ls, SOMAXCONN);

    printf("[+] TCP on port %d\n", TCP_PORT);
    printf("[+] UDP on port %d\n\n[*] Waiting...\n\n", UDP_PORT);

    while (g_running) {
        sockaddr_in ca; int cl = sizeof(ca);
        SOCKET c = accept(ls, (sockaddr*)&ca, &cl);
        if (c != INVALID_SOCKET) { std::thread t(HandleClient, c); t.detach(); }
    }

    closesocket(ls); WSACleanup();
    return 0;
}