#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#include <stdio.h>
#include <vector>
#include <set>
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
#include <functional>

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
#include "ItemWire.h"
#include "ShootingRange.h"
#include "Workshop60.h"
#include "Craft45.h"
#include "Shop.h"
#include "SrpPush.h"
#include "PlayerLobby.h"
#include "FactionPush.h"
#include "ModuleSlots.h"
#include "WeaponSlotsCsv.h"
#include "ProfileResources.h"
#include "ModGen.h"

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "advapi32.lib")

#define TCP_PORT 65000
#define UDP_PORT 65001
#define PACKETS_DIR "packets/"

// ================= ГЛОБАЛЬНЫЕ ОБЪЕКТЫ =================
PlayerLobby g_lobby;

Packet89Builder g_items89;
PacketB3Builder g_itemsB3;
ModifierGenerator g_modGen;
ProfileInventory g_profile("TestPlayer", 0x10270000);
ProfileResources g_resources("TestPlayer");

std::unordered_map<uint16_t, uint8_t> g_itemTypes;
std::unordered_map<uint32_t, std::vector<uint32_t>> g_pendingModifiers;
std::unordered_map<uint32_t, uint32_t> g_pendingReroll;

// дефолтные модули, созданные вместе с оружием: удаляются при вытеснении
static std::set<uint32_t> g_defaultModInsts;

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
            "0x80.txt","0x8F.txt","0x87.txt","0x89.txt", "0x8B.txt",
            "0x8C.txt","0x9D.txt","0x85.txt","0xB0.txt", nullptr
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

static std::set<uint16_t> g_ammoDicts;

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
    int ack_timeout = 1000;
    bool waiting_for_53 = false;
    DWORD time_53_start = 0;
    uint8_t last_order_id = 0;
    std::string player_name = "TestPlayer";

    DWORD lobby_done_time = 0;
    bool  faction_refreshed = false;

    bool  in_local_match = false;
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
    if (!tmpl) { PrintTime(); printf("[UDP] ERROR: 0x%02X not found!\n", type); return; }

    std::vector<uint8_t> pkt(4 + tmpl->data.size());
    BuildUDPHeader(s, pkt.data(), type, (uint16_t)s->last_seq);
    memcpy(&pkt[4], tmpl->data.data(), tmpl->data.size());

    if (pkt[4] > s->last_order_id) s->last_order_id = pkt[4];

    sendto(u, (char*)pkt.data(), (int)pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] %s 0x%02X: oid=%d, size=%zu\n", name, type, pkt[4], pkt.size());
}

void SendProfile(Session* s, SOCKET u) {
    if (!s->profile.ready) return;
    auto body = s->profile.Build(g_profile.GetItems());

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

// ---- выделенный счётчик oid для ранних 8A (не пересекается с 0..8 лобби) ----
static uint8_t g_priceOid = 0xF0;
static uint8_t NextPriceOid() {
    uint8_t v = g_priceOid;
    g_priceOid = (g_priceOid >= 0xFE) ? 0xF0 : (uint8_t)(g_priceOid + 1);
    return v;
}

void SendRaw(Session* s, SOCKET u, uint8_t type, const std::vector<uint8_t>& body) {
    uint8_t oid = ++s->last_order_id;
    std::vector<uint8_t> pkt(4 + 1 + body.size());
    BuildUDPHeader(s, pkt.data(), type, (uint16_t)s->last_seq);
    pkt[4] = oid;
    memcpy(&pkt[5], body.data(), body.size());
    sendto(u, (char*)pkt.data(), (int)pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] 0x%02X: oid=%d, size=%zu\n", type, oid, pkt.size());
}

// отправка с ЯВНЫМ oid — для ранних пакетов
static void SendRawOid(Session* s, SOCKET u, uint8_t type,
                       const std::vector<uint8_t>& body, uint8_t oid) {
    std::vector<uint8_t> pkt(4 + 1 + body.size());
    BuildUDPHeader(s, pkt.data(), type, (uint16_t)s->last_seq);
    pkt[4] = oid;
    memcpy(&pkt[5], body.data(), body.size());
    sendto(u, (char*)pkt.data(), (int)pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] 0x%02X (early): oid=%d, size=%zu\n", type, oid, pkt.size());
}

// прайс двумя половинами:early — через выделенный счётчик oid
static void SendPricesSplit(Session* s, SOCKET u, bool early = false) {
    auto a1 = ShopPrices8A(g_itemTypes, 2);   // оружие / броня / патроны
    auto a2 = ShopPrices8A(g_itemTypes, 1);   // модули
    if (early) {
        if (!a1.empty()) SendRawOid(s, u, 0x8A, a1, NextPriceOid());
        if (!a2.empty()) SendRawOid(s, u, 0x8A, a2, NextPriceOid());
    } else {
        if (!a1.empty()) SendRaw(s, u, 0x8A, a1);
        if (!a2.empty()) SendRaw(s, u, 0x8A, a2);
    }
}

// ================= 0x8D: СЕРВИСНЫЕ ЦЕНЫ =================
// раскладка из sub_2001806D0: 11 x u32, затем u8 флаг, при флаге — u16
static std::vector<uint8_t> BuildServicePrices8D() {
    std::vector<uint8_t> b;
    auto u32 = [&](uint32_t v) {
        b.push_back((uint8_t)(v & 0xFF));
        b.push_back((uint8_t)((v >> 8) & 0xFF));
        b.push_back((uint8_t)((v >> 16) & 0xFF));
        b.push_back((uint8_t)((v >> 24) & 0xFF));
    };
    auto f32 = [&](float f) { uint32_t u; memcpy(&u, &f, 4); u32(u); };

    u32(500);      // [0] reroll generic
    u32(50);       // [1] reroll premium
    u32(1000);     // [2] profile cost
    u32(500);      // [3] change name cost
    u32(100000);   // [4] clan creation cost
    u32(100);      // [5] quests reroll cost
    f32(1.0f);     // [6] sell multiplier: 0 модификаторов
    f32(1.25f);    // [7] 1 модификатор
    f32(1.5f);     // [8] 2 модификатора
    f32(2.0f);     // [9] 3 модификатора
    u32(20);       // [10] premium exchange rate
    b.push_back(0);
    return b;
}

void SendGate9D(Session* s, SOCKET u, uint8_t faction) {
    const PacketTemplate* t = g_loader.Get(0x9D);
    if (!t) { SendFromConfig(s, u, 0x9D, "Settings"); return; }

    std::vector<uint8_t> data = t->data;
    if (data.size() > 10) data[10] = faction;

    std::vector<uint8_t> pkt(4 + data.size());
    BuildUDPHeader(s, pkt.data(), 0x9D, (uint16_t)s->last_seq);
    memcpy(&pkt[4], data.data(), data.size());

    if (s->lobby_initialized) pkt[4] = ++s->last_order_id;
    else if (pkt[4] > s->last_order_id) s->last_order_id = pkt[4];

    sendto(u, (char*)pkt.data(), (int)pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] 0x9D faction=%d: oid=%d, size=%zu\n", faction, pkt[4], pkt.size());
}

void SendFactionData(Session* s, SOCKET u) {
    SendRaw(s, u, 0x96, fac::mask_96());
    SendRaw(s, u, 0x8E, ShopFactions8E(g_lobby.faction));
    SendRaw(s, u, 0x8D, BuildServicePrices8D());
    SendPricesSplit(s, u);
}

void SendAccountPushes(Session* s, SOCKET u) {
    SendRaw(s, u, 0x8B, g_resources.Body8B());
    SendRaw(s, u, 0x96, srp::faction_mask_96());
    SendRaw(s, u, 0x8E, srp::factions_8e(g_activeFaction));
    SendRaw(s, u, 0x92, srp::factions_92(g_activeFaction));
    SendRaw(s, u, 0x8D, BuildServicePrices8D());
    SendRaw(s, u, 0x9B, srp::craft_chances_9b());
    SendRaw(s, u, 0x95, srp::shop_95());
    SendRaw(s, u, 0xA4, srp::limited_access_off_a4());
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

static uint32_t FindWeaponInstForWorkshop(Session* s, uint16_t dictId) {
    for (const auto& e : s->profile.equipment)
        for (const auto& it : g_profile.GetItems())
            if (it.id_inst == e.second.inst_id && it.id_dict == dictId)
                return it.id_inst;
    for (const auto& it : g_profile.GetItems())
        if (it.id_dict == dictId) return it.id_inst;
    return 0;
}

void SendB3(Session* s, SOCKET u, uint16_t dictId) {
    uint32_t weaponInstId = FindWeaponInstForWorkshop(s, dictId);
    if (weaponInstId == 0) {
        PrintTime(); printf("[UDP] ERROR: Weapon 0x%04X not found for B3!\n", dictId);
        return;
    }
    g_itemsB3.BuildAndSave(dictId, weaponInstId, g_profile.GetItems(),
                           "cache/B3_TestPlayer_raw.bin");
    uint8_t oid = ++s->last_order_id;
    std::vector<uint8_t> pkt(4 + 1 + g_itemsB3.compressed.size());
    BuildUDPHeader(s, pkt.data(), 0xB3, (uint16_t)s->last_seq);
    pkt[4] = oid;
    memcpy(&pkt[5], g_itemsB3.compressed.data(), g_itemsB3.compressed.size());
    sendto(u, (char*)pkt.data(), (int)pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
    PrintTime(); printf("[UDP >>>] 0xB3: oid=%d, dictId=0x%04X, inst=0x%08X, size=%zu\n",
                        oid, dictId, weaponInstId, pkt.size());
}

void Send84(Session* s, SOCKET u, const std::vector<uint8_t>& body) {
    uint8_t oid = s->last_order_id + 1;
    std::vector<uint8_t> pkt(4 + 1 + body.size());
    BuildUDPHeader(s, pkt.data(), 0x84, (uint16_t)s->last_seq);
    pkt[4] = oid;
    std::memcpy(&pkt[5], body.data(), body.size());
    s->last_order_id = oid;
    sendto(u, (char*)pkt.data(), pkt.size(), 0,
           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
}

// ================= ДЕФОЛТНЫЕ МОДУЛИ =================
// помечаем модули, которые стоят в слотах и входят в дефолтную таблицу оружия
static void MarkDefaultModules() {
    auto& V = g_profile.GetItems();
    for (auto& w : V) {
        auto dm = g_items89.default_weapon_mods.find(w.id_dict);
        if (dm == g_items89.default_weapon_mods.end()) continue;
        for (auto& a : w.attachments) {
            for (auto& m : V) {
                if (m.id_inst != a.second) continue;
                for (auto& b : dm->second)
                    if (b.dict == m.id_dict && b.slot == a.first)
                        g_defaultModInsts.insert(m.id_inst);
            }
        }
    }
    printf("[INIT] default modules tracked: %zu\n", g_defaultModInsts.size());
}

// удаляем дефолты, которые больше ни к чему не привязаны (вытеснены покупкой)
static void CleanupOrphanDefaults() {
    if (g_defaultModInsts.empty()) return;
    auto& V = g_profile.GetItems();

    std::set<uint32_t> attached;
    for (auto& it : V)
        for (auto& a : it.attachments) attached.insert(a.second);

    std::vector<uint32_t> kill;
    for (uint32_t inst : g_defaultModInsts)
        if (!attached.count(inst)) kill.push_back(inst);
    if (kill.empty()) return;

    for (uint32_t k : kill) g_defaultModInsts.erase(k);
    V.erase(std::remove_if(V.begin(), V.end(),
            [&](const ProfileItem& x) {
                return std::find(kill.begin(), kill.end(), x.id_inst) != kill.end();
            }), V.end());
    printf("[WS] removed %zu orphan default modules\n", kill.size());
}

// установка модуля в слот с удалением вытесненного дефолта
static void AttachModuleReplace(ProfileItem& weapon, const std::string& slot, uint32_t newInst) {
    auto& V = g_profile.GetItems();
    auto old = weapon.attachments.find(slot);
    if (old != weapon.attachments.end() && old->second != newInst) {
        uint32_t oldInst = old->second;
        if (g_defaultModInsts.count(oldInst)) {
            g_defaultModInsts.erase(oldInst);
            V.erase(std::remove_if(V.begin(), V.end(),
                    [&](const ProfileItem& x) { return x.id_inst == oldInst; }), V.end());
            printf("[WS] slot '%s': удалён дефолтный модуль inst=0x%08X\n", slot.c_str(), oldInst);
        } else {
            printf("[WS] slot '%s': модуль inst=0x%08X возвращён в инвентарь\n", slot.c_str(), oldInst);
        }
    }
    weapon.attachments[slot] = newInst;
}

// ================= LOBBY FLOW =================
void SendNextLobbyPacket(Session* s, SOCKET u) {
    if (s->lobby_initialized) return;
    PrintTime(); printf("[UDP] Lobby step %d\n", s->lobby_step);

    switch (s->lobby_step) {
        case 1: SendFromConfig(s, u, 0x8F, "AccountName"); break;
        case 2: SendItems(s, u); SendPricesSplit(s, u, true); break;   // early: oid 240+
        case 3: SendProfile(s, u); break;
        case 4: SendRaw(s, u, 0x8B, g_resources.Body8B()); break;
        case 5: SendGate9D(s, u, g_lobby.faction); break;
        case 6: SendFromConfig(s, u, 0x8C, "Progress"); break;
        case 7: SendFromConfig(s, u, 0x85, "State"); break;
        case 8: SendFromConfig(s, u, 0xB0, "Finalize"); break;
        case 9:
            s->lobby_initialized = true;
            s->lobby_done_time = GetTickCount();
            s->faction_refreshed = false;
            PrintTime(); printf("[UDP] Lobby complete!\n");
            Send83(s, u, Packet83Builder::ForceModelUpdate());
            SendRaw(s, u, 0x8D, BuildServicePrices8D());   // сервисные цены
            SendPricesSplit(s, u);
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

static uint32_t CreateItemByDict(uint16_t dict, uint32_t qty) {
    if (qty > 0) {
        for (auto& i : g_profile.GetItems()) {
            if (i.id_dict == dict && i.id_qty != 0 && i.id_qty != 0xFFFFFFFF) {
                if (i.id_qty < qty)  i.id_qty = qty;
                if (i.id_qty > 3000) i.id_qty = 3000;
                printf("[45 00] reuse stack dict=0x%04X inst=0x%08X qty=%u\n",
                       dict, i.id_inst, i.id_qty);
                return i.id_inst;
            }
        }
    }
    uint32_t mx = 0;
    for (auto& i : g_profile.GetItems()) mx = max(mx, i.id_inst);
    ProfileItem it;
    it.id_inst = mx + 1;
    it.id_dict = dict; it.id_camodict = dict;
    it.id_qty = qty; it.id_owner = 0;
    uint32_t uid = it.id_inst;
    g_profile.GetItems().push_back(it);
    printf("[45 00] created dict=0x%04X inst=0x%08X qty=%u\n", dict, uid, qty);
    return uid;
}

static bool ParsePacket45(const uint8_t* buf, int len, Packet45Data& out) {
    if (len < 6) return false;
    out.action = buf[5];

    switch (out.action) {
        case 0x07:
            if (len < 11) return false;
            out.instId  = *(uint32_t*)(buf + 6);
            out.payType = buf[10];
            return true;
        case 0x08:
            if (len < 14) return false;
            out.instId = *(uint32_t*)(buf + 6);
            out.choice = *(uint32_t*)(buf + 10);
            return true;
        case 0x05:
            if (len < 15) return false;
            out.instId  = *(uint32_t*)(buf + 6);
            out.oldMod  = *(uint32_t*)(buf + 10);
            out.payType = buf[14];
            return true;
        case 0x06:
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
    g_items89.hide_insts = g_defaultModInsts;
    ShopSetPriorityFromInventory(g_profile.GetItems());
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

    if(d.action==0x07){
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
    else if(d.action==0x08){
        auto o=g_craftOffer.find(d.instId);
        if(o==g_craftOffer.end()||d.choice>=o->second.rows.size()){ Send83(s,u,R_Craft(2,d.instId,{})); return; }
        uint32_t nm=o->second.rows[d.choice]; g_craftOffer.erase(o);
        if(AddModToFreeSlot(d.instId,nm)){ Send83(s,u,R_CraftDone(d.instId,0,nm)); RefreshInventory(s,u); }
    }
    else if(d.action==0x05){
        uint16_t cur = d.oldMod & 0xFFFF;
        std::vector<uint16_t> other;
        for(uint32_t m : {it->id_mod_1, it->id_mod_2, it->id_mod_3})
            if((m & 0xFFFF) != cur && (m & 0xFFFF)) other.push_back(m & 0xFFFF);

        auto rows = g_modGen.GenerateRerollOptions(type, cur, 3, other);

        if(rows.empty()){
            g_rerollOffer.erase(d.instId);
            Send83(s, u, R_Reroll(d.instId, {d.oldMod, d.oldMod, d.oldMod}));
            return;
        }
        while(rows.size() < 3) rows.push_back(d.oldMod);
        g_rerollOffer[d.instId] = {rows, d.oldMod, gold};
        Send83(s, u, R_Reroll(d.instId, rows));
    }
    else if(d.action==0x06){
        auto o=g_rerollOffer.find(d.instId);
        uint32_t keep=d.oldMod;
        bool changed=false;
        if(o!=g_rerollOffer.end() && d.choice<o->second.rows.size()){
            uint32_t nm=o->second.rows[d.choice];
            if(ReplaceMod(d.instId,d.oldMod,nm)){ keep=nm; changed=true; }
            g_rerollOffer.erase(o);
        }
        Send83(s,u,R_RerollDone(d.instId,d.oldMod,keep));
        if(changed) RefreshInventory(s,u);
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

    // --- 0x45: ЭКИПИРОВКА ---

    if (type == 0x45 && len >= 6 && buf[5] != 0x00) {
        SendUDP_ACK(s, u, seq);
        Packet45Data d;
        if (ParsePacket45(buf, len, d)) {
            PrintTime(); printf("[45 %02X] inst=0x%08X choice=%u pay=%02X\n",
                                d.action, d.instId, d.choice, d.payType);
            HandleWorkshop45(s, u, d);
        } else {
            PrintTime(); printf("[45 %02X] parse failed (len=%d)\n", buf[5], len);
        }
        return;
    }

    if (type == 0x45 && len >= 11 && buf[5] == 0x00) {
        SendUDP_ACK(s, u, seq);
        uint32_t profileId = *(uint32_t*)(buf+6);
        uint8_t  n = buf[10];
        int c = 11;
        PrintTime(); printf("[45 00] profile=%u entries=%u\n", profileId, n);

        for (int i = 0; i < n; i++) {
            if (c + 16 > len) break;
            uint32_t uid  = *(uint32_t*)(buf+c);
            uint16_t dict = *(uint16_t*)(buf+c+4);
            uint8_t  fromSlot = buf[c+6];
            uint8_t  to   = buf[c+7];
            c += 16;
            printf("  [%d] uid=0x%08X dict=0x%04X %d -> %d\n", i, uid, dict, fromSlot, to);

            if (to >= 100) {
                if (fromSlot < 23) s->profile.UnequipSlot(fromSlot);
            } else if (to < 23) {
                if (!dict) dict = g_profile.GetDictByInst(uid);
                if (!dict && uid <= 0xFFFF) dict = (uint16_t)uid;

                bool found = false;
                for (auto& it : g_profile.GetItems()) if (it.id_inst == uid) { found = true; break; }
                if (!found && dict) {
                    uint32_t q = g_ammoDicts.count(dict) ? 3000 : 0;
                    uid = CreateItemByDict(dict, q);
                    g_profile.Save();
                    RefreshInventory(s, u);
                }
                if (dict) s->profile.EquipItem(dict, to, uid);
            }
        }
        SendProfile(s, u);
        Send83(s, u, Packet83Builder::ForceModelUpdate());
        return;
    }

    // --- 0x46: МАГАЗИН ---
    if (type == 0x46) {
        SendUDP_ACK(s, u, seq);
        if (len < 6) return;
        uint8_t sub = buf[5];

        // ПРОДАЖА
        if (sub == 0x01 && len >= 14) {
            uint32_t item   = *(uint32_t*)(buf+6);
            uint32_t amount = *(uint32_t*)(buf+10);
            if (!amount) amount = 1;

            auto& V = g_profile.GetItems();
            const ProfileItem* target = nullptr;
            for (auto& it : V) if (it.id_inst == item) { target = &it; break; }
            if (!target) { printf("[SHOP] SELL: inst 0x%08X not found\n", item); return; }

            uint16_t dict = target->id_dict;
            uint8_t  ty   = g_itemTypes.count(dict) ? g_itemTypes[dict] : 0;
            ShopPrice pr  = ShopPriceOf(dict, ty);
            uint32_t refund = pr.b * amount;

            // снимаем со всех слотов экипировки
            for (auto it = s->profile.equipment.begin(); it != s->profile.equipment.end(); ) {
                if (it->second.inst_id == item) {
                    printf("[SHOP] SELL: unequip slot %u\n", it->first);
                    it = s->profile.equipment.erase(it);
                } else ++it;
            }
            s->profile.Save();

            // предмет + все привязанные модули рекурсивно
            std::set<uint32_t> kill;
            std::function<void(uint32_t)> collect = [&](uint32_t inst){
                if (kill.count(inst)) return;
                kill.insert(inst);
                for (auto& it : V)
                    if (it.id_inst == inst)
                        for (auto& a : it.attachments) collect(a.second);
            };
            collect(item);

            for (uint32_t k : kill) g_defaultModInsts.erase(k);
            V.erase(std::remove_if(V.begin(), V.end(),
                    [&](const ProfileItem& x){ return kill.count(x.id_inst) != 0; }),
                    V.end());

            g_resources.add(ProfileResources::SILVER, refund);
            g_resources.Save();
            g_profile.Save();

            printf("[SHOP] SELL dict=0x%04X inst=0x%08X removed=%zu refund=%u\n",
                   dict, item, kill.size(), refund);

            Send83(s, u, ShopSellReply(item, amount));
            SendRaw(s, u, 0x8B, g_resources.Body8B());
            RefreshInventory(s, u);
            SendProfile(s, u);
            return;
        }

        // ПОКУПКА
        if (sub == 0x00 && len >= 18) {
            uint16_t dict  = *(uint16_t*)(buf+6);
            uint32_t count = *(uint32_t*)(buf+8);
            uint8_t  slot  = buf[12];
            uint8_t  ty    = g_itemTypes.count(dict) ? g_itemTypes[dict] : 0;
            if (count == 0) count = 1;

            PrintTime(); printf("[SHOP] BUY dict=0x%04X count=%u slot=%d type=%u\n",
                                dict, count, slot, ty);
            printf("[SHOP] BUY hex:");
            for (int i = 5; i < len; i++) printf(" %02X", buf[i]);
            printf("\n");
            ShopDumpInfo(dict);

            ShopPrice pr = ShopPriceOf(dict, ty);
            int cur = ShopResolveCurrency(dict, pr.kind);
            if (cur < 0) {
                PrintTime(); printf("[SHOP] BUY REFUSED: level locked\n");
                Send83(s, u, ShopBuyReply({}, g_profile.GetItems()));
                return;
            }

            uint32_t unit = (cur == ShopCurrencyIndex(pr.kind))
                          ? pr.a
                          : ShopGoldPrice(ty, ShopLevelOf(dict));
            uint32_t need = unit * count;
            printf("[SHOP] price cur=%d unit=%u need=%u have=%u\n",
                   cur, unit, need, g_resources.get(cur));

            if (!g_resources.spend(cur, need)) {
                PrintTime(); printf("[SHOP] BUY REFUSED: not enough funds\n");
                Send83(s, u, ShopBuyReply({}, g_profile.GetItems()));
                return;
            }
            g_resources.Save();

            auto created = ShopBuy(g_profile.GetItems(), dict, ty, g_items89.default_weapon_mods);

            // помечаем дефолты, созданные вместе с оружием
            auto dm = g_items89.default_weapon_mods.find(dict);
            if (dm != g_items89.default_weapon_mods.end())
                for (const auto& c : created)
                    for (const auto& b : dm->second)
                        if (b.dict == c.id_dict) g_defaultModInsts.insert(c.id_inst);

            g_profile.Save();
            Send83(s, u, ShopBuyReply(created, g_profile.GetItems()));
            SendRaw(s, u, 0x8B, g_resources.Body8B());
            RefreshInventory(s, u);
            if (slot < 23 && !created.empty()) {
                s->profile.EquipItem(dict, slot, created[0].id_inst);
                SendProfile(s, u);
            }
            return;
        }
        return;
    }

    // --- 0x4A: ФРАКЦИЯ ---
    if (type == 0x4A) {
        SendUDP_ACK(s, u, seq);
        if (len >= 7 && buf[5] == 0x00) {
            uint8_t f = buf[6];
            PrintTime(); printf("[4A 00] faction request = %d (current %d)\n", f, g_lobby.faction);
            if (f >= 1 && f <= 4) {
                if (f != g_lobby.faction) g_lobby.SetFaction(f);
                ShopSetActiveFaction(g_lobby.faction);
                SendRaw(s, u, 0x8E, ShopFactions8E(g_lobby.faction));
                SendGate9D(s, u, g_lobby.faction);
                SendPricesSplit(s, u);
                Send83(s, u, std::vector<uint8_t>{0x4A, 0x00});
            }
        }
        return;
    }

    // --- 0x4F ---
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

    // --- 0x5B: ТИР ---
    if (type == 0x5B) {
        SendUDP_ACK(s, u, seq);
        if (len < 6) return;

        uint8_t sub = buf[5];
        PrintTime(); printf("[UDP] 0x5B sub=%d, len=%d\n", sub, len);

        if (sub == 0x03) {
            uint32_t weaponInstId = 0;
            if (len >= 10) memcpy(&weaponInstId, buf + 6, 4);
            PrintTime(); printf("[SR] range request, weapon=0x%08X\n", weaponInstId);

            std::vector<uint8_t> payload;
            if (!SR_Make83Payload(buf, len, g_profile.GetItems(), payload)) {
                PrintTime(); printf("[SR] ERROR: bad 5B weapon record\n");
                return;
            }

            SendQueueState(s, u, 2);
            Send83(s, u, payload);

            s->in_local_match = true;
            s->local_match_start = GetTickCount();
            PrintTime(); printf("[SR] LOCAL range started (payload=%zu bytes)\n", payload.size());
            return;
        }

        PrintTime(); printf("[UDP] 0x5B sub=%d not implemented yet\n", sub);
        return;
    }

    if (type == 0x39 || type == 0x37 || type == 0x34 ||
        type == 0x35 || type == 0x3A) {
        SendUDP_ACK(s, u, seq);
        return;
    }

    // --- 0x60: МАСТЕРСКАЯ ---
    if (type == 0x60) {
        SendUDP_ACK(s, u, seq);
        if (len < 8) return;

        uint16_t dictId = *(uint16_t*)(buf + 6);

        if (len == 8) {
            PrintTime(); printf("[UDP <<<] 0x60 REQUEST dictId=0x%04X\n", dictId);
            SendFromConfig(s, u, 0x9D, "Settings");

            uint32_t weaponInstId = FindWeaponInstForWorkshop(s, dictId);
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
                    sendto(u, (char*)pkt.data(), pkt.size(), 0,
                           (sockaddr*)&s->client_addr, sizeof(s->client_addr));
                    PrintTime(); printf("[UDP >>>] 0xB3: oid=%d, dictId=0x%04X, size=%zu\n",
                                        oid, dictId, pkt.size());
                }
            }
            return;
        }

        if (len > 8 && len >= 16) {
            PrintTime(); printf("[UDP] 0x60 ACTION hex dump (len=%d):\n", len);
            for (int i = 0; i < len; i++) {
                printf("%02X ", buf[i]);
                if ((i + 1) % 16 == 0) printf("\n");
            }
            printf("\n");

            uint32_t weaponInstId = *(uint32_t*)(buf + 6);
            uint16_t wdict        = *(uint16_t*)(buf + 10);
            uint8_t  opCount      = buf[12];

            PrintTime(); printf("[UDP <<<] 0x60 ACTION dictId=0x%04X, instId=0x%08X, ops=%d, len=%d\n",
                                wdict, weaponInstId, opCount, len);

            uint32_t wuid; uint16_t wd; std::vector<WSAction> acts;
            if (ParseWorkshop60(buf, len, wuid, wd, acts)) {
                ApplyWorkshop60(g_profile.GetItems(), wuid, wd, acts);
                CleanupOrphanDefaults();          // вытесненные дефолты убираем
                g_profile.Save();
                printf("[WS60] applied %zu actions on weapon 0x%08X\n", acts.size(), wuid);
            } else {
                printf("[WS60] parse failed\n");
            }

            g_profile.Save();

            g_itemsB3.BuildAndSave(wdict, weaponInstId,
                                   g_profile.GetItems(),
                                   "cache/B3_TestPlayer_raw.bin");

            if (g_itemsB3.compressed.size() > 0) {
                uint8_t oid = s->last_order_id + 1;
                std::vector<uint8_t> pkt(4 + 1 + g_itemsB3.compressed.size());
                BuildUDPHeader(s, pkt.data(), 0xB3, (uint16_t)s->last_seq);
                pkt[4] = oid;
                memcpy(&pkt[5], g_itemsB3.compressed.data(), g_itemsB3.compressed.size());
                s->last_order_id = oid;
                sendto(u, (char*)pkt.data(), pkt.size(), 0,
                       (sockaddr*)&s->client_addr, sizeof(s->client_addr));
                PrintTime(); printf("[UDP >>>] 0xB3 updated: size=%zu\n", pkt.size());
            }

            RefreshInventory(s, u);
            SendProfile(s, u);
            Send83(s, u, Packet83Builder::WorkshopClose(weaponInstId));
            PrintTime(); printf("[UDP] Workshop changes applied!\n");
            return;
        }
    }

    // --- 0x62 ---
    if (type == 0x62) {
        SendUDP_ACK(s, u, seq);
        if (len < 5) return;

        uint8_t oid = buf[4];
        uint8_t cmd = (len > 5) ? buf[5] : 0;
        PrintTime(); printf("[UDP] 0x62: oid=%d, cmd=%d (0x%02X)\n", oid, cmd, cmd);

        switch (cmd) {
            case 28: {
                uint64_t accId = 0;
                if (len >= 14) accId = *(uint64_t*)(buf + 6);
                PrintTime(); printf("[UDP] 0x62: CLOSE training battle (account=%llu)\n", accId);
                Send83(s, u, Packet83Builder::ShowWorkshopHint("process_succeeded_check_ready_for_clan_match"));
                break;
            }
            case 35:
                PrintTime(); printf("[UDP] 0x62: START MATCH!\n");
                break;
            case 34: {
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

    // --- ОСТАЛЬНЫЕ ---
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
        else if (s->in_local_match && GetTickCount() - s->local_match_start > 1000) {
            s->in_local_match = false;
            SendQueueState(s, u, 0);
            PrintTime(); printf("[SR] range left -> queue state 0\n");
        }
        else {
            s->faction_refreshed = false;
            s->lobby_done_time = GetTickCount();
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
            if (s->lobby_initialized && !s->faction_refreshed &&
                s->lobby_done_time && now - s->lobby_done_time > 3000)
            {
                s->faction_refreshed = true;
                PrintTime(); printf("[LOBBY] late faction refresh\n");
                SendRaw(s, g_udp_socket, 0x96, fac::mask_96());
                SendRaw(s, g_udp_socket, 0x8E, ShopFactions8E(g_lobby.faction));
                SendGate9D(s, g_udp_socket, g_lobby.faction);
                SendRaw(s, g_udp_socket, 0x8D, BuildServicePrices8D());
                SendPricesSplit(s, g_udp_socket);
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
    printf("|  Survarium Emulator v26.1 (ProfileBuilder)      |\n");
    printf("===================================================\n\n");

    if (!g_loader.LoadAll()) { printf("[-] Packet load failed\n"); return 1; }
    if (!GenerateRSAKey()) { printf("[-] RSA failed\n"); return 1; }

    g_profile.Init();
    g_resources.Load();
    g_resources.Save();
    g_lobby.Load();

    ShopSetActiveFaction(g_lobby.faction);

    InitializeInventoryFromProfile();

    // склеиваем дубликаты стеков патронов
    {
        auto& V = g_profile.GetItems();
        std::unordered_map<uint16_t, size_t> first;
        std::vector<size_t> kill;
        for (size_t i = 0; i < V.size(); ++i) {
            uint32_t q = V[i].id_qty;
            if (q == 0 || q == 0xFFFFFFFF) continue;
            auto f = first.find(V[i].id_dict);
            if (f == first.end()) { first[V[i].id_dict] = i; continue; }
            uint32_t sum = V[f->second].id_qty + q;
            V[f->second].id_qty = (sum > 3000) ? 3000 : sum;
            kill.push_back(i);
        }
        if (!kill.empty()) {
            for (auto& sp : sessions) {
                for (auto& e : sp.second.profile.equipment) {
                    for (size_t k : kill)
                        if (e.second.inst_id == V[k].id_inst) {
                            auto f = first.find(V[k].id_dict);
                            if (f != first.end()) {
                                e.second.inst_id = V[f->second].id_inst;
                                e.second.dict_id = V[f->second].id_dict;
                            }
                        }
                }
            }
            std::sort(kill.begin(), kill.end(), std::greater<size_t>());
            for (size_t k : kill) V.erase(V.begin() + k);
            g_profile.Save();
            if (g_items89.BuildPacketBodyFromProfile(V))
                g_items89.SaveEncrypted("cache/89_TestPlayer_encrypt.bin");
            printf("[INIT] merged %zu duplicate ammo stacks\n", kill.size());
        }
    }

    // чиним сохранённую экипировку после склейки
    {
        ProfileBuilder pb;
        pb.Init("TestPlayer");
        if (pb.Load()) {
            auto& V = g_profile.GetItems();
            size_t fixed = 0;
            for (auto& e : pb.equipment) {
                bool found = false;
                for (const auto& it : V)
                    if (it.id_inst == e.second.inst_id) { found = true; break; }
                if (found) continue;
                for (const auto& it : V)
                    if (it.id_dict == e.second.dict_id) {
                        printf("[INIT] equip slot %d: inst 0x%08X -> 0x%08X (dict 0x%04X)\n",
                               e.first, e.second.inst_id, it.id_inst, it.id_dict);
                        e.second.inst_id = it.id_inst;
                        ++fixed;
                        break;
                    }
            }
            if (fixed) { pb.Save(); printf("[INIT] equipment repaired: %zu slots\n", fixed); }
        }
    }

    if (!g_itemsB3.LoadWeaponConfigs("base/items_default_weapon.csv")) {
        printf("[-] Weapon configs load failed\n"); return 1;
    }

    modgen::Load("base/modifications.csv", "base/item_mod_masks.csv");
    wscsv::LoadSlots("base/weapon_slots.csv", g_itemsB3.defaultConfigs);
    ShopLoadItemInfo("base/items.csv");
    ShopLoadProgress("base/accounts/TestPlayer/TestPlayer_profile_progress.json");
    ShopLoadPremium("base/premium_items.csv");
    ShopLoadEvents("base/event_items.csv");
    ShopLoadLeague("base/league_items.csv");
    SR_LoadAmmo("base/weapon_ammo.csv");
    SR_LoadBaseItems("base/items.csv");
    IW_LoadAmmoInfo("base/ammo_params.csv", "base/equip_bags.csv");

    SR_LoadDefMods("base/weapon_default_modules.csv");
    for (const auto& kv : g_defMods) {
        auto& dst = g_items89.default_weapon_mods[kv.first];
        if (dst.empty()) dst = kv.second;
    }
    printf("[INIT] default_weapon_mods merged: %zu weapons\n",
           g_items89.default_weapon_mods.size());

    // добираем дефолты оружию, купленному до фикса
    {
        auto& V = g_profile.GetItems();
        uint32_t added = 0;
        std::vector<ProfileItem> extra;
        std::vector<size_t> owners;
        for (size_t wi = 0; wi < V.size(); ++wi) {
            auto& w = V[wi];
            if (!w.attachments.empty()) continue;
            auto dm = g_items89.default_weapon_mods.find(w.id_dict);
            if (dm == g_items89.default_weapon_mods.end()) continue;
            for (const auto& b : dm->second) {
                ProfileItem m;
                m.id_inst = 0;
                m.id_dict = b.dict; m.id_camodict = b.dict;
                m.id_qty = 0xFFFFFFFF; m.id_owner = 0;
                extra.push_back(m);
                owners.push_back(wi);
                w.attachments[b.slot] = (uint32_t)extra.size();   // временный индекс
                ++added;
            }
        }
        if (added) {
            uint32_t mx = 0;
            for (auto& it : V) {
                uint32_t blk = (it.id_inst >> 8) & 0xFFFF, off = it.id_inst & 0xFF;
                if (blk >= 0x27 && off >= 0x10) {
                    uint32_t i = (blk - 0x27) * 240 + (off - 0x10);
                    if (i >= mx) mx = i + 1;
                }
            }
            for (auto& m : extra) {
                uint32_t blk = 0x27 + (mx / 240), off = 0x10 + (mx % 240);
                m.id_inst = (blk << 8) | off; ++mx;
            }
            for (size_t wi = 0; wi < V.size(); ++wi)
                for (auto& a : V[wi].attachments)
                    if (a.second && a.second <= extra.size())
                        a.second = extra[a.second - 1].id_inst;
            for (auto& m : extra) g_defaultModInsts.insert(m.id_inst);
            V.insert(V.end(), extra.begin(), extra.end());
            g_profile.Save();
            printf("[INIT] migration: +%u default modules\n", added);
        }
    }

    for (const auto& kv : g_itemsB3.defaultConfigs)
        BaseSlots()[kv.first] = kv.second.slots;
    printf("[SLOTS] base slots registered for %zu weapons\n", BaseSlots().size());

    for (const auto& kv : g_weaponAmmo) g_ammoDicts.insert(kv.second);
    printf("[INIT] known ammo dicts: %zu\n", g_ammoDicts.size());

    // нормализация патронов по ВСЕМ известным типам
    {
        uint32_t fixed = 0;
        for (auto& it : g_profile.GetItems()) {
            if (!g_ammoDicts.count(it.id_dict)) continue;
            if (it.id_qty == 0 || it.id_qty == 0xFFFFFFFF) { it.id_qty = 3000; ++fixed; }
            if (it.id_qty > 3000) { it.id_qty = 3000; ++fixed; }
        }
        if (fixed) {
            g_profile.Save();
            if (g_items89.BuildPacketBodyFromProfile(g_profile.GetItems()))
                g_items89.SaveEncrypted("cache/89_TestPlayer_encrypt.bin");
            printf("[INIT] ammo normalized: %u stacks\n", fixed);
        }
    }

    MarkDefaultModules();
    g_items89.hide_insts = g_defaultModInsts;
    if (g_items89.BuildPacketBodyFromProfile(g_profile.GetItems()))
        g_items89.SaveEncrypted("cache/89_TestPlayer_encrypt.bin");
    ShopSetPriorityFromInventory(g_profile.GetItems());

    mslots::Load("base");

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