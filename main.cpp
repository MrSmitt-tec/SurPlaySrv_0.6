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
#include <filesystem>

#include "ProfileBuilder.h"
#include "Packet82Builder.h"
#include "Packet83Builder.h"
#include "Packet84Builder.h"
#include "Packet89Builder.h"
#include "Packet98Builder.h"
#include "ModuleGenerator.h"
#include "ModifierGenerator.h"
#include "ProfileInventory.h"
#include "PacketB3Builder.h"
#include "GameServer.h"
#include "ShootingRange.h"
#include "Workshop60.h"
#include "Craft45.h"
#include "Shop.h"

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "advapi32.lib")

#define TCP_PORT 65000
#define UDP_PORT 65001
#define PACKETS_DIR "packets/"

// Глобальные объекты
Packet89Builder g_items89;
PacketB3Builder g_itemsB3;
ModifierGenerator g_modGen;
ProfileInventory g_profile("TestPlayer", 0x10270000);

std::unordered_map<uint16_t, uint8_t> g_itemTypes;
std::unordered_map<uint32_t, std::vector<uint32_t>> g_pendingModifiers;
std::unordered_map<uint32_t, uint32_t> g_pendingReroll;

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

    bool  in_local_match = false;      // тир/локальный матч запущен
    DWORD local_match_start = 0;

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
void SendQueueState(Session* s, SOCKET u, uint8_t state);
void SendUDP_ACK(Session* s, SOCKET u, uint16_t ackSeq);
void SendFromConfig(Session* s, SOCKET u, uint8_t type, const char* name);
void SendItems(Session* s, SOCKET u);
void SendProfile(Session* s, SOCKET u);
void Send83(Session* s, SOCKET u, const std::vector<uint8_t>& payload);
void SendB3(Session* s, SOCKET u, uint16_t dictId);
Session* FindOrCreateSession(sockaddr_in& from);
void HandleUDP(SOCKET u, BYTE* buf, int len, sockaddr_in& from, int fl);
void RunUDPServer();
void HandleClient(SOCKET c);
void KeepAliveThread();
void CheckTimeoutsThread();
void SendNextLobbyPacket(Session* s, SOCKET u);
void HandleLobbyACK(Session* s, SOCKET u, uint16_t ack);
void InitializeInventoryFromProfile();

// ================= HELPERS =================
void PrintTime() {
    SYSTEMTIME st; GetLocalTime(&st);
    printf("[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

void DumpHex(const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; i += 16) {
        printf("  %04X: ", (unsigned)i);
        for (size_t j = 0; j < 16 && i + j < size; j++) printf("%02X ", data[i + j]);
        for (size_t j = (size - i < 16 ? size - i : 16); j < 16; j++) printf("   ");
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
    PrintTime(); printf("[S->C] type=%d, %d bytes\n", t, (int)p.size());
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

void SendFromConfig(Session* s, SOCKET u, uint8_t type, const char* name) {
    const PacketTemplate* tmpl = g_loader.Get(type);
    if (!tmpl) {
        PrintTime(); printf("[UDP] ERROR: 0x%02X not found!\n", type);
        return;
    }

    std::vector<uint8_t> pkt(4 + tmpl->data.size());
    BuildUDPHeader(s, pkt.data(), type, (uint16_t)s->last_seq);
    memcpy(&pkt[4], tmpl->data.data(), tmpl->data.size());

    if (pkt[4] > s->last_order_id) s->last_order_id = pkt[4];

    sendto(u, (char*)pkt.data(), pkt.size(), 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] %s 0x%02X: oid=%d, size=%zu\n", name, type, pkt[4], pkt.size());
}

void SendProfile(Session* s, SOCKET u) {
    if (!s->profile.ready) return;
    auto body = s->profile.Build();

    PrintTime(); printf("[87] Profile packet dump (%zu bytes):\n", body.size());
    DumpHex(body.data(), body.size() < 256 ? body.size() : 256);

    std::vector<uint8_t> pkt(4 + body.size());
    BuildUDPHeader(s, pkt.data(), 0x87, (uint16_t)s->last_seq);
    memcpy(&pkt[4], body.data(), body.size());

    uint8_t oid = s->lobby_initialized ? s->last_order_id + 1 : 0x02;
    pkt[4] = oid;
    s->last_order_id = oid;

    sendto(u, (char*)pkt.data(), pkt.size(), 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] Profile 0x87: oid=%d, size=%zu\n", oid, pkt.size());
}

void SendItems(Session* s, SOCKET u) {
    if (!g_items89.ready) {
        PrintTime(); printf("[UDP] ERROR: items not generated!\n");
        return;
    }
    uint8_t oid = s->last_order_id + 1;
    auto body = g_items89.BuildBody(oid);
    std::vector<uint8_t> pkt(4 + body.size());
    BuildUDPHeader(s, pkt.data(), 0x89, (uint16_t)s->last_seq);
    memcpy(&pkt[4], body.data(), body.size());
    s->last_order_id = oid;

    PrintTime(); printf("[UDP >>>] Items 0x89: oid=%d, items=%u, size=%zu\n", oid, g_items89.item_count, pkt.size());
    sendto(u, (char*)pkt.data(), pkt.size(), 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));
}

void Send83(Session* s, SOCKET u, const std::vector<uint8_t>& payload) {
    uint8_t oid = s->last_order_id + 1;
    std::vector<uint8_t> pkt(4 + 1 + payload.size());
    BuildUDPHeader(s, pkt.data(), 0x83, (uint16_t)s->last_seq);
    pkt[4] = oid;
    memcpy(&pkt[5], payload.data(), payload.size());
    s->last_order_id = oid;

    sendto(u, (char*)pkt.data(), pkt.size(), 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] 0x83: oid=%d, sub='%c', size=%zu\n", oid, payload[0], pkt.size());
}

static const uint8_t SHOP_FACTION = 1;   // 1..4 — попробуй разные

void SendGate9D(Session* s, SOCKET u, uint8_t faction) {
    const PacketTemplate* t = g_loader.Get(0x9D);
    if (!t) { SendFromConfig(s, u, 0x9D, "Settings"); return; }

    std::vector<uint8_t> data = t->data;          // копия РАБОЧЕГО шаблона
    printf("[9D] template (%zu bytes): ", data.size());
    for (auto b : data) printf("%02X ", b);
    printf("\n");

    // data[0]=oid, body: a[1], flags[2..5], g[6..9], faction[10], h[11..12]
    if (data.size() > 10) {
        printf("[9D] faction byte at [10]: %02X -> %02X\n", data[10], faction);
        data[10] = faction;
    }

    std::vector<uint8_t> pkt(4 + data.size());
    BuildUDPHeader(s, pkt.data(), 0x9D, (uint16_t)s->last_seq);
    memcpy(&pkt[4], data.data(), data.size());
    if (pkt[4] > s->last_order_id) s->last_order_id = pkt[4];
    sendto(u, (char*)pkt.data(), (int)pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] 0x9D (patched): oid=%d, size=%zu\n", pkt[4], pkt.size());
}

void SendRaw(Session* s, SOCKET u, uint8_t type, const std::vector<uint8_t>& body){
    uint8_t oid = ++s->last_order_id;
    std::vector<uint8_t> pkt(4+1+body.size());
    BuildUDPHeader(s, pkt.data(), type, (uint16_t)s->last_seq);
    pkt[4]=oid; memcpy(&pkt[5], body.data(), body.size());
    sendto(u,(char*)pkt.data(),(int)pkt.size(),0,(sockaddr*)&s->client_addr,sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] 0x%02X: oid=%d, size=%zu\n", type, oid, pkt.size());
    char tag[32]; sprintf(tag,"0x%02X body",type); ShopDump(tag, body);   // ← HEX
}

void SendShopData(Session* s, SOCKET u){
    { std::vector<uint8_t> m{0x0F}; SendRaw(s,u,0x96,m); }
    SendRaw(s,u,0x8E, ShopFactions8E(g_activeFaction));   // 0 → кнопка «Вступить» видна
    SendRaw(s,u,0x92, ShopFactions92(g_activeFaction));
    SendRaw(s,u,0x8A, ShopPrices8A(g_itemTypes));
    SendRaw(s,u,0x8D, ShopService8D());
    { std::vector<uint8_t> z{0x00}; SendRaw(s,u,0xA4,z); } // снять «limited access»
}

void SendQueueState(Session* s, SOCKET u, uint8_t state) {
    std::vector<uint8_t> pkt(6);
    BuildUDPHeader(s, pkt.data(), 0x85, (uint16_t)s->last_seq);
    pkt[4] = ++s->last_order_id;
    pkt[5] = state;
    sendto(u, (char*)pkt.data(), (int)pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] QueueState 0x85: oid=%d, state=%d\n", pkt[4], state);
}


// ИСПРАВЛЕННАЯ ФУНКЦИЯ ОТПРАВКИ B3
void SendB3(Session* s, SOCKET u, uint16_t dictId) {
    uint32_t weaponInstId = 0;
    for (const auto& item : g_profile.GetItems()) {
        if (item.id_dict == dictId) {
            weaponInstId = item.id_inst;
            break;
        }
    }

    if (weaponInstId == 0) {
        PrintTime(); printf("[UDP] ERROR: Weapon 0x%04X not found in profile for B3!\n", dictId);
        return;
    }

    // Вызываем метод экземпляра g_itemsB3
    g_itemsB3.BuildAndSave(dictId, weaponInstId, 
                           g_profile.GetItems(), 
                           "cache/B3_TestPlayer_raw.bin");

    uint8_t oid = s->last_order_id + 1;
    std::vector<uint8_t> pkt(4 + 1 + g_itemsB3.compressed.size());
    
    BuildUDPHeader(s, pkt.data(), 0xB3, (uint16_t)s->last_seq);
    pkt[4] = oid;
    memcpy(&pkt[5], g_itemsB3.compressed.data(), g_itemsB3.compressed.size());
    s->last_order_id = oid;

    sendto(u, (char*)pkt.data(), pkt.size(), 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] 0xB3: oid=%d, dictId=0x%04X, size=%zu\n", oid, dictId, pkt.size());
}

void Send84(Session* s, SOCKET u, const std::vector<uint8_t>& body) {
    uint8_t oid = s->last_order_id + 1;
    std::vector<uint8_t> pkt(4 + 1 + body.size()); // 4 (UDP header) + 1 (oid) + body
    
    BuildUDPHeader(s, pkt.data(), 0x84, (uint16_t)s->last_seq);
    pkt[4] = oid;
    std::memcpy(&pkt[5], body.data(), body.size());
    
    s->last_order_id = oid;
    sendto(u, (char*)pkt.data(), pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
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
        case 6: SendFromConfig(s, u, 0x8C, "Progress"); SendShopData(s, u); break;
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

    s.profile.Init(s.player_name.c_str());
    const PacketTemplate* t87 = g_loader.Get(0x87);
    if (t87) s.profile.LoadOrCreate(t87->data.data(), (int)t87->data.size());

    udp_to_session[ak] = sk;
    ip_to_session[ip] = sk;
    return &s;
}

struct Packet45Data {
    uint8_t  action  = 0;
    uint32_t instId  = 0;
    uint32_t oldMod  = 0;
    uint32_t choice  = 0;
    uint8_t  payType = 0;
};

// Парсит пакет 0x45 со смещениями, зависящими от action
static bool ParsePacket45(const uint8_t* buf, int len, Packet45Data& out) {
    if (len < 6) return false;
    out.action = buf[5];

    switch (out.action) {
        case 0x07: // создать модификатор (len=11)
            if (len < 11) return false;
            out.instId  = *(uint32_t*)(buf + 6);
            out.payType = buf[10];
            return true;

        case 0x08: // выбрать при создании (len=14)
            if (len < 14) return false;
            out.instId = *(uint32_t*)(buf + 6);
            out.choice = *(uint32_t*)(buf + 10);
            return true;

        case 0x05: // реролл (len=15)
            if (len < 15) return false;
            out.instId  = *(uint32_t*)(buf + 6);
            out.oldMod  = *(uint32_t*)(buf + 10);
            out.payType = buf[14];
            return true;

        case 0x06: // выбрать при реролле (len=22)
            if (len < 22) return false;
            out.instId = *(uint32_t*)(buf + 6);
            out.oldMod = *(uint32_t*)(buf + 10);
            out.choice = *(uint32_t*)(buf + 14);
            return true;
    }
    return false;
}

bool AddModToFreeSlot(uint32_t instId, uint32_t newMod) {
    for (auto& item : g_profile.GetItems()) {
        if (item.id_inst == instId) {
            if (item.id_mod_1 == 0)      item.id_mod_1 = newMod;
            else if (item.id_mod_2 == 0) item.id_mod_2 = newMod;
            else if (item.id_mod_3 == 0) item.id_mod_3 = newMod;
            else return false;
            item.modifier_count++;
            g_profile.Save();
            return true;
        }
    }
    return false;
}

bool ReplaceMod(uint32_t instId, uint32_t oldMod, uint32_t newMod) {
    for (auto& item : g_profile.GetItems()) {
        if (item.id_inst == instId) {
            if (item.id_mod_1 == oldMod)      item.id_mod_1 = newMod;
            else if (item.id_mod_2 == oldMod) item.id_mod_2 = newMod;
            else if (item.id_mod_3 == oldMod) item.id_mod_3 = newMod;
            else return false;
            g_profile.Save();
            return true;
        }
    }
    return false;
}

void RefreshInventory(Session* s, SOCKET u) {
    if (g_items89.BuildPacketBodyFromProfile(g_profile.GetItems())) {
        g_items89.SaveEncrypted("cache/89_TestPlayer_encrypt.bin");
        SendItems(s, u);
    }
}

void HandleWorkshop45(Session* s, SOCKET u, const Packet45Data& d) {
    uint16_t dict = g_profile.GetDictByInst(d.instId);
    uint8_t type = g_itemTypes.count(dict)?g_itemTypes[dict]:0;
    ProfileItem* it=nullptr;
    for(auto&x:g_profile.GetItems()) if(x.id_inst==d.instId){it=&x;break;}
    if(!it) return;
    bool gold = (d.payType==0xFF);

    if(d.action==0x07){                       // CRAFT
        std::vector<uint16_t> ex{ (uint16_t)(it->id_mod_1&0xFFFF),(uint16_t)(it->id_mod_2&0xFFFF),(uint16_t)(it->id_mod_3&0xFFFF) };
        auto offer = g_modGen.Generate(type,3,ex);
        std::sort(offer.begin(), offer.end(), [](uint32_t a, uint32_t b){
            uint16_t ga=a&0xFFFF, gb=b&0xFFFF;
            if(ga!=gb) return ga<gb;
            return (a>>16)<(b>>16);
        });
        bool ok = gold || (rand()%100<50);
        if(offer.empty()){ Send83(s,u,R_Craft(2,d.instId,{})); return; }
        if(!ok){ Send83(s,u,R_Craft(0,d.instId,{})); return; }
        g_craftOffer[d.instId]={offer,0,gold};
        Send83(s,u,R_Craft(1,d.instId,offer));
    }
    else if(d.action==0x08){                  // CRAFT PICK
        auto o=g_craftOffer.find(d.instId);
        if(o==g_craftOffer.end()||d.choice>=o->second.rows.size()){ Send83(s,u,R_Craft(2,d.instId,{})); return; }
        uint32_t nm=o->second.rows[d.choice]; g_craftOffer.erase(o);
        if(AddModToFreeSlot(d.instId,nm)){ Send83(s,u,R_CraftDone(d.instId,0,nm)); RefreshInventory(s,u); }
    }
    else if(d.action==0x05){                  // REROLL
        uint16_t cur = d.oldMod & 0xFFFF;
        std::vector<uint16_t> other;
        for(uint32_t m : {it->id_mod_1, it->id_mod_2, it->id_mod_3})
            if((m & 0xFFFF) != cur && (m & 0xFFFF)) other.push_back(m & 0xFFFF);

        auto rows = g_modGen.GenerateRerollOptions(type, cur, 3, other);

        if(rows.empty()){                     // отказ: старая пара трижды
            g_rerollOffer.erase(d.instId);
            Send83(s, u, R_Reroll(d.instId, {d.oldMod, d.oldMod, d.oldMod}));
            return;
        }

        while(rows.size() < 3) rows.push_back(d.oldMod);   // добиваем до 3

        g_rerollOffer[d.instId] = {rows, d.oldMod, gold};  // ← ВОТ ЭТО БЫЛО ПОТЕРЯНО
        Send83(s, u, R_Reroll(d.instId, rows));            // ← И ЭТО
    }
    else if(d.action==0x06){                  // REROLL PICK
        auto o=g_rerollOffer.find(d.instId);
        uint32_t keep=d.oldMod;
        bool changed=false;
        if(o!=g_rerollOffer.end() && d.choice<o->second.rows.size()){
            uint32_t nm=o->second.rows[d.choice];
            if(ReplaceMod(d.instId,d.oldMod,nm)){ keep=nm; changed=true; }
            g_rerollOffer.erase(o);
        }
        Send83(s,u,R_RerollDone(d.instId,d.oldMod,keep));  // СНАЧАЛА ответ
        if(changed) RefreshInventory(s,u);                 // потом записи
    }
}


// ================= UDP HANDLER =================
void HandleUDP(SOCKET u, BYTE* buf, int len, sockaddr_in& from, int fl) {
    if (len < 4) return;

    uint16_t seq    = buf[0] | (((buf[2] >> 1) & 1) << 8);
    uint16_t remote = buf[1] | (((buf[2] >> 2) & 1) << 8);
    uint8_t ackBits = buf[2];
    uint8_t type    = buf[3];

    if (type != 0xFC) {
        PrintTime(); printf("[UDP <<<] type=0x%02X, seq=%d, remote=%d, ack=0x%02X, len=%d\n", type, seq, remote, ackBits, len);
    }

    Session* s = FindOrCreateSession(from);
    if (!s) return;
    s->last_packet_received = GetTickCount();
    s->last_seq = seq;

    // --- ОБРАБОТКА 0x45 (Экипировка) ---
    if (type == 0x45) {
        SendUDP_ACK(s, u, seq);

        // Дамп для отладки
        PrintTime(); printf("[UDP] 0x45 hex dump (len=%d):\n", len);
        for (int i = 0; i < len; i++) {
            printf("%02X ", buf[i]);
            if ((i + 1) % 16 == 0) printf("\n");
        }
        printf("\n");

        Packet45Data d;
        if (ParsePacket45(buf, len, d)) {
            // Мастерская: создание/реролл модификаторов
            HandleWorkshop45(s, u, d);
        }
        else if (len >= 35) {
            // Экипировка (твой существующий код)
            uint8_t  count  = buf[10];
            uint32_t instId = *(uint32_t*)(buf + 11);
            uint16_t dictId = *(uint16_t*)(buf + 15);
            uint8_t  slot   = (buf[17] < buf[18]) ? buf[17] : buf[18];

            if (dictId == 0 || dictId == 0xFFFF)
                dictId = g_profile.GetDictByInst(instId);
            if (dictId == 0) return;

            int extra_off = 11 + count * 16;
            uint32_t action = (extra_off + 8 <= len) ? *(uint32_t*)(buf + extra_off + 4) : 0x11;
            bool isEquip = (action & 1) != 0;

            Send83(s, u, Packet83Builder::InventoryRefresh(instId));
            Send83(s, u, Packet83Builder::ForceModelUpdate());

            if (isEquip) s->profile.EquipItem(dictId, slot, instId);
            else s->profile.UnequipSlot(slot);

            SendProfile(s, u);
            Send83(s, u, Packet83Builder::InventoryRefresh(instId));
            Send83(s, u, Packet83Builder::ForceModelUpdate());
        }
        return;
    }

    if (type == 0x46) {
        SendUDP_ACK(s, u, seq);
        if (len < 6) return;
        uint8_t sub = buf[5];

        if (sub == 0x01 && len >= 14) {                 // ПРОДАЖА
            uint32_t item = *(uint32_t*)(buf+6);
            uint32_t amount = *(uint32_t*)(buf+10);
            PrintTime(); printf("[SHOP] SELL item=0x%08X amount=%u\n", item, amount);
            if (ShopSell(g_profile.GetItems(), item, amount)) {
                g_profile.Save();
                Send83(s, u, ShopSellReply(item, amount));
                RefreshInventory(s, u);
                SendProfile(s, u);
            }
            return;
        }

        if (sub == 0x00 && len >= 18) {                 // ПОКУПКА
            uint16_t dict = *(uint16_t*)(buf+6);
            uint32_t count = *(uint32_t*)(buf+8);
            uint8_t  slot  = buf[12];
            uint8_t  type  = g_itemTypes.count(dict) ? g_itemTypes[dict] : 0;
            PrintTime(); printf("[SHOP] BUY dict=0x%04X count=%u slot=%d\n", dict, count, slot);
            auto created = ShopBuy(g_profile.GetItems(), dict, type, g_items89.default_weapon_mods);
            g_profile.Save();
            Send83(s, u, ShopBuyReply(created, g_profile.GetItems()));
            RefreshInventory(s, u);
            if (slot < 23 && !created.empty()) {
                s->profile.EquipItem(dict, slot, created[0].id_inst);
                SendProfile(s, u);
            }
            return;
        }
        return;
    }

    if (type == 0x4A) {
        SendUDP_ACK(s, u, seq);
        if (len >= 7 && buf[5] == 0x00) {
            uint8_t f = buf[6];
            PrintTime(); printf("[FACTION] 4A 00 set faction = %d\n", f);
            if (f >= 1 && f <= 4) {
                g_activeFaction = f;
                SendRaw(s, u, 0x8E, ShopFactions8E(f));      // ответ на 4A 00 — это 8E
                SendRaw(s, u, 0x92, ShopFactions92(f));
            }
        }
        return;
    }

    // --- ОБРАБОТКА 0x4F (Match Connection) ---
    if (type == 0x4F) {
        SendUDP_ACK(s, u, seq);
        
        PrintTime(); printf("[UDP] 0x4F hex dump (len=%d):\n", len);
        for (int i = 0; i < len; i++) {
            printf("%02X ", buf[i]);
            if ((i + 1) % 16 == 0) printf("\n");
        }
        printf("\n");
        
        PrintTime(); printf("[UDP] 0x4F: Match connection request\n");
        return;
    }

    // --- ОБРАБОТКА 0x5B (ТИР) ---
        // --- ОБРАБОТКА 0x5B (ТИР / Training / Tutorial) ---
    if (type == 0x5B) {
        SendUDP_ACK(s, u, seq);
        if (len < 6) return;

        uint8_t sub = buf[5];
        PrintTime(); printf("[UDP] 0x5B sub=%d, len=%d\n", sub, len);

        if (sub == 0x03) {                       // ТИР -> ЛОКАЛЬНЫЙ матч
            uint32_t weaponInstId = 0;
            if (len >= 10) memcpy(&weaponInstId, buf + 6, 4);
            PrintTime(); printf("[SR] range request, weapon=0x%08X\n", weaponInstId);

            std::vector<uint8_t> payload;
            if (!SR_Make83Payload(buf, len, payload)) {
                PrintTime(); printf("[SR] ERROR: bad 5B weapon record\n");
                return;
            }

            SendQueueState(s, u, 2);             // 85 02 (queue state 2)
            Send83(s, u, payload);               // 83 5B 03 [size][LZMA2 options]

            s->in_local_match = true;
            s->local_match_start = GetTickCount();
            PrintTime(); printf("[SR] LOCAL range started (payload=%zu bytes). Game server NOT needed.\n",
                                payload.size());
            return;
        }

        // sub 01 (training) / 02 (tutorial) — пока не реализованы
        PrintTime(); printf("[UDP] 0x5B sub=%d not implemented yet\n", sub);
        return;
    }

    // --- ОБРАБОТКА 0x60 (Мастерская) ---
    if (type == 0x60) {
        SendUDP_ACK(s, u, seq);
        
        if (len < 8) return;
        
        // Читаем dictId из фиксированной позиции [6-7]
        uint16_t dictId = *(uint16_t*)(buf + 6);
        
        // === КОРОТКИЙ ПАКЕТ (len=8): запрос данных мастерской ===
        if (len == 8) {
            uint16_t dictId = *(uint16_t*)(buf + 6);
            PrintTime(); printf("[UDP <<<] 0x60 REQUEST dictId=0x%04X\n", dictId);
            
            SendFromConfig(s, u, 0x9D, "Settings");
            
            uint32_t weaponInstId = 0;
            for (const auto& item : g_profile.GetItems()) {
                if (item.id_dict == dictId) {
                    weaponInstId = item.id_inst;
                    break;
                }
            }
            
            if (weaponInstId != 0) {
                g_itemsB3.BuildAndSave(dictId, weaponInstId, 
                                       g_profile.GetItems(), 
                                       "cache/B3_TestPlayer_raw.bin");
                
                if (g_itemsB3.compressed.size() > 0) {
                    uint8_t oid = s->last_order_id + 1;
                    std::vector<uint8_t> pkt(4 + 1 + g_itemsB3.compressed.size());
                    BuildUDPHeader(s, pkt.data(), 0xB3, (uint16_t)s->last_seq);
                    pkt[4] = oid;
                    memcpy(&pkt[5], g_itemsB3.compressed.data(), g_itemsB3.compressed.size());
                    s->last_order_id = oid;
                    
                    sendto(u, (char*)pkt.data(), pkt.size(), 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));
                    PrintTime(); printf("[UDP >>>] 0xB3: oid=%d, dictId=0x%04X, size=%zu\n", 
                                        oid, dictId, pkt.size());
                }
            }
            return;
        }
        

        // === ДЛИННЫЙ ПАКЕТ (len > 8): изменение привязок модулей ===
        if (len > 8 && len >= 16) {

            PrintTime(); printf("[UDP] 0x60 ACTION hex dump (len=%d):\n", len);
            for (int i = 0; i < len; i++) {
                printf("%02X ", buf[i]);
                if ((i + 1) % 16 == 0) printf("\n");
            }
            printf("\n");

            // Для длинного пакета структура другая:
            // buf[6-9] = instId оружия
            // buf[10-11] = dictId оружия
            // buf[12-15] = opCount
            uint32_t weaponInstId = *(uint32_t*)(buf + 6);
            uint16_t dictId = *(uint16_t*)(buf + 10);
            uint8_t opCount = buf[12];
            
            PrintTime(); printf("[UDP <<<] 0x60 ACTION dictId=0x%04X, instId=0x%08X, ops=%d, len=%d\n", 
                                dictId, weaponInstId, opCount, len);
            
            // Применяем изменения к профилю
            uint32_t wuid; uint16_t wdict; std::vector<WSAction> acts;
            if (ParseWorkshop60(buf, len, wuid, wdict, acts)) {
                ApplyWorkshop60(g_profile.GetItems(), wuid, wdict, acts);
                g_profile.Save();
                printf("[WS60] applied %zu actions on weapon 0x%08X\n", acts.size(), wuid);
            } else {
                printf("[WS60] parse failed\n");
            }
            
            // Сохраняем обновлённый профиль в CSV
            g_profile.Save();
            
            // Перегенерируем B3
            g_itemsB3.BuildAndSave(dictId, weaponInstId, 
                                   g_profile.GetItems(), 
                                   "cache/B3_TestPlayer_raw.bin");
            
            // Отправляем обновленный B3
            if (g_itemsB3.compressed.size() > 0) {
                uint8_t oid = s->last_order_id + 1;
                std::vector<uint8_t> pkt(4 + 1 + g_itemsB3.compressed.size());
                BuildUDPHeader(s, pkt.data(), 0xB3, (uint16_t)s->last_seq);
                pkt[4] = oid;
                memcpy(&pkt[5], g_itemsB3.compressed.data(), g_itemsB3.compressed.size());
                s->last_order_id = oid;
                sendto(u, (char*)pkt.data(), pkt.size(), 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));
                PrintTime(); printf("[UDP >>>] 0xB3 updated: size=%zu\n", pkt.size());
            }
            
            // Перегенерируем 89 (инвентарь)
            if (g_items89.BuildPacketBodyFromProfile(g_profile.GetItems())) {
                g_items89.SaveEncrypted("cache/89_TestPlayer_encrypt.bin");
                uint8_t oid = s->last_order_id + 1;
                auto body = g_items89.BuildBody(oid);
                std::vector<uint8_t> pkt_89(4 + body.size());
                BuildUDPHeader(s, pkt_89.data(), 0x89, (uint16_t)s->last_seq);
                memcpy(&pkt_89[4], body.data(), body.size());
                s->last_order_id = oid;
                sendto(u, (char*)pkt_89.data(), pkt_89.size(), 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));
                PrintTime(); printf("[UDP >>>] 0x89 updated: items=%u\n", g_items89.item_count);
            }
            
            // Перегенерируем 87 (экипировка)
            auto profileData = s->profile.Build();
            std::vector<uint8_t> pkt_87(4 + profileData.size());
            BuildUDPHeader(s, pkt_87.data(), 0x87, (uint16_t)s->last_seq);
            memcpy(&pkt_87[4], profileData.data(), profileData.size());
            uint8_t oid = s->last_order_id + 1;
            pkt_87[4] = oid;
            s->last_order_id = oid;
            sendto(u, (char*)pkt_87.data(), pkt_87.size(), 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));
            PrintTime(); printf("[UDP >>>] 0x87 updated: size=%zu\n", pkt_87.size());
            
            // Подтверждение закрытия мастерской
            Send83(s, u, Packet83Builder::WorkshopClose(weaponInstId));
            
            PrintTime(); printf("[UDP] Workshop changes applied!\n");
            return;
        }
    }

    // --- ОБРАБОТКА 0x62 (Закрытие меню тренировочного боя) ---
    if (type == 0x62) {
        SendUDP_ACK(s, u, seq);
        
        if (len < 5) return;
        
        uint8_t oid = buf[4];
        uint8_t cmd = (len > 5) ? buf[5] : 0;
        
        PrintTime(); printf("[UDP] 0x62: oid=%d, cmd=%d (0x%02X)\n", oid, cmd, cmd);
        
        switch (cmd) {
            case 28: { // Закрытие тренировочного боя
                uint64_t accId = 0;
                if (len >= 14) accId = *(uint64_t*)(buf + 6);
                PrintTime(); printf("[UDP] 0x62: CLOSE training battle (account=%llu)\n", accId);
                
                // Возвращаем в лобби: отправляем 0x83 'H' с подсказкой
                Send83(s, u, Packet83Builder::ShowWorkshopHint("process_succeeded_check_ready_for_clan_match"));
                break;
            }
            case 35: { // Старт матча
                PrintTime(); printf("[UDP] 0x62: START MATCH!\n");
                // TODO: запуск игровой сессии
                break;
            }
            case 34: { // Ready/Cancel
                uint8_t flag = (len > 6) ? buf[6] : 0;
                PrintTime(); printf("[UDP] 0x62: ready=%d\n", flag);
                break;
            }
            default:
                PrintTime(); printf("[UDP] 0x62 hex dump (len=%d):\n", len);
                for (int i = 0; i < len; i++) {
                    printf("%02X ", buf[i]);
                    if ((i + 1) % 16 == 0) printf("\n");
                }
                printf("\n");
                break;
        }
        return;
    }

    // --- ОСТАЛЬНЫЕ ПАКЕТЫ ---
    if (type == 0x2E) {
        PrintTime(); printf("[UDP] Session Reset\n");
        s->lobby_initialized = false; s->lobby_step = 0;
        s->waiting_for_ack = false; s->waiting_for_53 = false;
        s->connection_success_sent = false;
        s->udp_seq_out = 0; s->last_seq = 0; s->last_order_id = 0;
        SendUDP_ACK(s, u, 0);
        SendFromConfig(s, u, 0x80, "ConnSuccess");
        return;
    }

    if (type == 0xFC) {
        SendUDP_ACK(s, u, seq);
        if (s->waiting_for_ack && (uint8_t)(remote & 0xFF) == s->last_sent_seq)
            HandleLobbyACK(s, u, remote);
        return;
    }

    SendUDP_ACK(s, u, seq);

    if (type == 0x50) {
        PrintTime(); printf("[UDP] Hardware Info\n");
        s->waiting_for_53 = true; s->time_53_start = GetTickCount();
        return;
    }

    if (type == 0x53) {
        s->waiting_for_53 = false;
        if (!s->lobby_initialized) {
            PrintTime(); printf("[UDP] System Info -> lobby start\n");
            s->lobby_step = 1;
            SendNextLobbyPacket(s, u);
        }
        else if (s->in_local_match &&
                 GetTickCount() - s->local_match_start > 3000) {
            // первый 53-flush после старта = выход из тира
            s->in_local_match = false;
            SendQueueState(s, u, 0);             // 85 00 -> кнопка Play снова активна
            PrintTime(); printf("[SR] range left -> queue state 0\n");
        }
        return;
    }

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
                sendto(g_udp_socket, (char*)ka, 4, 0, (sockaddr*)&s->client_addr, sizeof(s->client_addr));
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

void HandleClient(SOCKET c) {
    PrintTime(); printf("[+] TCP client connected\n");
    BYTE loginBuf[1024];
    int ls = recv(c, (char*)loginBuf, sizeof(loginBuf), 0);
    if (ls <= 0) { closesocket(c); return; }
    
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
    
    std::vector<BYTE> succ = { 0x00,0x01,0x00,0x00,0x00,0x01,0x00,0x00,0x7F,0xE9,0xFD };
    SendPacket(c, 11, succ);
    PrintTime(); printf("[*] TCP handshake complete\n");
    closesocket(c);
}

// ================= ИНИЦИАЛИЗАЦИЯ ИНВЕНТАРЯ =================
void InitializeInventoryFromProfile() {
    printf("\n[INIT] Loading inventory profile...\n");
    
    ModuleGenerator gen(0x10000);
    if (!gen.LoadDatabase("base/items_spec_pair_mod.csv")) {
        printf("[-] Failed to load module database!\n");
        return;
    }

    g_items89.LoadDefaultWeapon("base/items_default_weapon.csv");
    printf("[INIT] Loaded default_weapon_mods: %zu weapons\n", g_items89.default_weapon_mods.size());

    //std::unordered_map<uint16_t, uint8_t> item_types;
    g_itemTypes.clear();
    std::ifstream f_all("base/items_all.csv");
    if (f_all.is_open()) {
        std::string line;
        if (std::getline(f_all, line)) {
            char sep = ',';
            if (line.find(';') != std::string::npos) sep = ';';
            else if (line.find('\t') != std::string::npos) sep = '\t';

            int loaded_count = 0;
            while (std::getline(f_all, line)) {
                line.erase(0, line.find_first_not_of(" \t\r\n"));
                line.erase(line.find_last_not_of(" \t\r\n") + 1);
                if (line.empty()) continue;
                size_t sep_pos = line.find(sep);
                if (sep_pos != std::string::npos) {
                    std::string id_str = line.substr(0, sep_pos);
                    std::string type_str = line.substr(sep_pos + 1);
                    id_str.erase(0, id_str.find_first_not_of(" \t\r\n"));
                    id_str.erase(id_str.find_last_not_of(" \t\r\n") + 1);
                    type_str.erase(0, type_str.find_first_not_of(" \t\r\n"));
                    type_str.erase(type_str.find_last_not_of(" \t\r\n") + 1);
                    try {
                        uint16_t id = (uint16_t)std::stoul(id_str, nullptr, 0);
                        uint8_t type = (uint8_t)std::stoul(type_str, nullptr, 10);
                        g_itemTypes[id] = type;
                        loaded_count++;
                    } catch (...) {}
                }
            }
            printf("[INIT] Loaded %d item types\n", loaded_count);
        }
    }

    std::string csv_path = g_profile.GetCSVPath();
    std::string raw_path = "cache/89_TestPlayer_raw.bin";
    std::string enc_path = "cache/89_TestPlayer_encrypt.bin";

    bool has_new_items = false;
    std::ifstream f_list("items_list.txt");
    if (f_list.is_open()) {
        std::string line;
        while (std::getline(f_list, line)) {
            line.erase(0, line.find_first_not_of(" \t\r\n"));
            line.erase(line.find_last_not_of(" \t\r\n") + 1);
            if (line.empty() || line[0] == '#') continue;
            
            size_t pos = line.find("0x");
            if (pos == std::string::npos) pos = line.find("0X");
            if (pos == std::string::npos) continue;
            
            size_t end = pos + 2;
            while (end < line.size() && isxdigit((unsigned char)line[end])) end++;
            
            uint16_t dict_id = (uint16_t)std::stoul(line.substr(pos, end - pos), nullptr, 16);
            uint8_t type = g_itemTypes.count(dict_id) ? g_itemTypes[dict_id] : 0;

            g_profile.AddItemFromList(dict_id, type, gen, g_items89.default_weapon_mods);
            has_new_items = true;
        }
        f_list.close();
        ProfileInventory::ClearItemsListFile("items_list.txt");
    }

    bool needs_rebuild = false;
    if (has_new_items) {
        printf("[INIT] New items added, rebuilding...\n");
        needs_rebuild = true;
    } else if (!std::filesystem::exists(raw_path)) {
        printf("[INIT] No raw.bin found, building from profile...\n");
        needs_rebuild = true;
    } else {
        std::ifstream f_raw(raw_path, std::ios::binary);
        if (f_raw.is_open()) {
            uint32_t cached_count, cached_size;
            f_raw.read((char*)&cached_count, 4);
            f_raw.read((char*)&cached_size, 4);
            f_raw.close();

            uint32_t profile_count = (uint32_t)g_profile.GetItems().size();
            if (cached_count != profile_count) {
                printf("[INIT] Count mismatch (raw=%u, profile=%u), rebuilding...\n", cached_count, profile_count);
                needs_rebuild = true;
            } else {
                printf("[INIT] Cache matches profile (count=%u), using encrypt.bin\n", cached_count);
            }
        } else {
            needs_rebuild = true;
        }
    }

    if (needs_rebuild) {
        printf("[INIT] Building packet 0x89 from profile...\n");
        if (g_items89.BuildPacketBodyFromProfile(g_profile.GetItems())) {
            g_items89.SaveEncrypted(enc_path.c_str());
            printf("[+] Saved encrypt.bin\n");
        } else {
            printf("[-] Build failed!\n");
        }
    } else {
        if (std::filesystem::exists(enc_path)) {
            printf("[INIT] Loading %s\n", enc_path.c_str());
            g_items89.LoadEncrypted(enc_path.c_str());
        } else {
            printf("[INIT] No encrypt.bin, rebuilding...\n");
            if (g_items89.BuildPacketBodyFromProfile(g_profile.GetItems())) {
                g_items89.SaveEncrypted(enc_path.c_str());
            }
        }
    }

    printf("[INIT] Packet 0x89 READY: items=%u\n", g_items89.item_count);
}

// ================= MAIN =================
int main(int argc, char** argv) {

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--gameserver") == 0) {
            return GameServerMain(argc, argv);
        }
    }

    printf("\n===================================================\n");
    printf("|  Survarium Emulator v26.0 (ProfileBuilder)      |\n");
    printf("===================================================\n\n");

    if (!g_loader.LoadAll()) { printf("[-] Packet load failed\n"); return 1; }
    if (!GenerateRSAKey()) { printf("[-] RSA failed\n"); return 1; }
    
    g_profile.Init();

    InitializeInventoryFromProfile();

    if (!g_itemsB3.LoadWeaponConfigs("base/items_default_weapon.csv")) {
        printf("[-] Weapon configs load failed\n"); return 1;
    }

    if(!g_modGen.LoadDatabase("base/items_spec_pair_item.csv")) {
        printf("[-] Items mods load failed\n"); return 1;
    }

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { printf("[-] WSA fail\n"); return 1; }

    std::thread udp(RunUDPServer); udp.detach();

    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in ta = {}; ta.sin_family = AF_INET;
    ta.sin_port = htons(TCP_PORT); ta.sin_addr.s_addr = INADDR_ANY;
    bind(ls, (sockaddr*)&ta, sizeof(ta));
    listen(ls, SOMAXCONN);

    printf("[+] TCP on port %d\n", TCP_PORT);
    printf("[+] UDP on port %d\n\n[*] Waiting for connections...\n\n", UDP_PORT);

    while (g_running) {
        sockaddr_in ca; int cl = sizeof(ca);
        SOCKET c = accept(ls, (sockaddr*)&ca, &cl);
        if (c != INVALID_SOCKET) { std::thread t(HandleClient, c); t.detach(); }
    }

    closesocket(ls); WSACleanup();
    return 0;
}