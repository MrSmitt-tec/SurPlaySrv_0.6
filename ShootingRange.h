#pragma once
#include <vector>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <ctime>
#include <string>
#include <unordered_map>
#include <fstream>
#include "lzma.h"
#include "ItemWire.h"

static const uint16_t SR_AMMO_DICT       = 0x0007;
static const uint16_t SR_AMMO_ROUNDS     = 120;
static const uint32_t SR_AMMO_STORAGE    = 3000;
static const int      SR_BOT_COUNT       = 8;      // 0=без ботов; 1=тест одного
static const uint16_t SR_BOT_WEAPON_DICT = 0;      // 0=оружие игрока
static const uint16_t SR_BOT_AMMO_DICT   = 0;      // 0=SR_AMMO_DICT
static const bool SR_DEBUG_DUMP = true;
// броня бота: слоты 0..6 (helmet,mask,torso,back,legs,gloves,boots)
static const uint16_t SR_BOT_ARMOR[7] = {
    0x037C, 0x002B, 0x001F, 0x0031, 0x002D, 0x0029, 0x0025
};

inline void SR_StoredLZMA2(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
    const size_t CH = 0x10000;
    for (size_t i = 0; i < in.size(); i += CH) {
        size_t n = (in.size() - i < CH) ? (in.size() - i) : CH;
        out.push_back(i == 0 ? 0x01 : 0x02);
        out.push_back((uint8_t)(((n - 1) >> 8) & 0xFF));
        out.push_back((uint8_t)((n - 1) & 0xFF));
        out.insert(out.end(), in.begin() + i, in.begin() + i + n);
    }
    out.push_back(0x00);
}

struct SRWriter {
    std::vector<uint8_t> b;
    void u8(uint8_t v)  { b.push_back(v); }
    void u16(uint16_t v){ b.push_back(v & 0xFF); b.push_back((v >> 8) & 0xFF); }
    void u32(uint32_t v){ for (int i = 0; i < 4; i++) b.push_back((v >> (8*i)) & 0xFF); }
    void f32(float v)   { uint8_t t[4]; memcpy(t, &v, 4); b.insert(b.end(), t, t + 4); }
    void raw(const uint8_t* p, size_t n) { b.insert(b.end(), p, p + n); }
    void str(const char* s) { size_t n = strlen(s); b.push_back((uint8_t)n);
                              for (size_t i = 0; i < n; i++) b.push_back((uint8_t)s[i]); }
};

struct SRMod { uint16_t dict; uint32_t uid; std::string slot; };

static bool SR_CompressLZMA2(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
    lzma_options_lzma opt; memset(&opt, 0, sizeof(opt));
    opt.dict_size = 4096;              // как в проверенном примере skhid
    opt.lc = 4; opt.lp = 0; opt.pb = 0;
    opt.mode = LZMA_MODE_NORMAL; opt.nice_len = 64; opt.mf = LZMA_MF_BT4;
    lzma_filter filters[2] = { {LZMA_FILTER_LZMA2, &opt}, {LZMA_VLI_UNKNOWN, NULL} };
    lzma_stream strm = LZMA_STREAM_INIT;
    if (lzma_raw_encoder(&strm, filters) != LZMA_OK) return false;
    out.resize(in.size() * 2 + 1024);
    strm.next_in = in.data();  strm.avail_in = in.size();
    strm.next_out = out.data(); strm.avail_out = out.size();
    lzma_ret ret = lzma_code(&strm, LZMA_FINISH);
    out.resize(out.size() - strm.avail_out);
    lzma_end(&strm);
    return ret == LZMA_STREAM_END;
}

static bool SR_ParseWeapon(const uint8_t* buf, int len,
                           const uint8_t*& rec, int& recLen,
                           uint32_t& weaponIid, uint16_t& weaponDict,
                           std::vector<SRMod>& mods) {
    if (len < 6 + 16 + 1) return false;
    rec = buf + 6; recLen = len - 6 - 1;
    memcpy(&weaponIid, rec, 4);
    memcpy(&weaponDict, rec + 10, 2);
    int p = 16;
    auto need=[&](int n){ return p + n <= recLen; };
    auto rd8 =[&]()->uint8_t { return rec[p++]; };
    auto rd16=[&]()->uint16_t{ uint16_t v=(uint16_t)(rec[p]|(rec[p+1]<<8)); p+=2; return v; };
    auto rd32=[&]()->uint32_t{ uint32_t v=0; for(int i=0;i<4;i++) v|=(uint32_t)rec[p+i]<<(8*i); p+=4; return v; };
    if (!need(1)) return false; uint8_t n1 = rd8(); if (!need(4*n1)) return false; p += 4*n1;
    if (!need(1)) return false; rd8();
    if (!need(1)) return false; uint8_t n3 = rd8(); if (!need(15*n3)) return false; p += 15*n3;
    if (!need(1)) return false; uint8_t n4 = rd8();
    for (int i = 0; i < n4; i++) {
        if (!need(10)) return false;
        SRMod m; m.dict = rd16(); m.uid = rd32(); rd32();
        if (!need(1)) return false; uint8_t sl = rd8(); if (!need(sl)) return false;
        m.slot.assign((const char*)rec + p, sl); p += sl;
        if (!need(1)) return false; uint8_t np = rd8(); if (!need(4*np)) return false; p += 4*np;
        mods.push_back(m);
    }
    return mods.size() <= 20;
}

static std::unordered_map<uint16_t,uint16_t> g_weaponAmmo;

static void SR_LoadAmmo(const char* path){
    g_weaponAmmo.clear();
    std::ifstream f(path, std::ios::binary);
    if(!f.is_open()){ printf("[SR] ERROR: cannot open %s\n", path); return; }

    std::string line;
    if(!std::getline(f, line)) return;
    if(line.size()>=3 && (unsigned char)line[0]==0xEF) line = line.substr(3);

    char sep = ';';
    if(line.find(';') == std::string::npos){
        if(line.find('\t') != std::string::npos) sep = '\t';
        else if(line.find(',') != std::string::npos) sep = ',';
    }
    auto split = [&](const std::string& s){
        std::vector<std::string> v; std::string c;
        for(char ch : s){
            if(ch == sep){ v.push_back(c); c.clear(); }
            else if(ch != '\r') c += ch;
        }
        v.push_back(c); return v;
    };

    auto hdr = split(line);
    int iW = -1, iA = -1;
    for(int i = 0; i < (int)hdr.size(); ++i){
        if(hdr[i] == "weapon_dict") iW = i;
        if(hdr[i] == "ammo_dict")   iA = i;
    }
    if(iW < 0) iW = 0;
    if(iA < 0) iA = 2;

    size_t n = 0;
    while(std::getline(f, line)){
        auto c = split(line);
        if((int)c.size() <= max(iW, iA)) continue;
        uint32_t w = (uint32_t)strtoul(c[iW].c_str(), 0, 10);
        uint32_t a = (uint32_t)strtoul(c[iA].c_str(), 0, 10);
        if(w && w <= 0xFFFF && a && a <= 0xFFFF){
            g_weaponAmmo[(uint16_t)w] = (uint16_t)a;
            ++n;
        }
    }
    printf("[SR] weapon_ammo: %zu (sep='%c')\n", n, sep == '\t' ? 'T' : sep);
}

static const ProfileItem* SR_FindWeapon(const std::vector<ProfileItem>& items,
                                        uint16_t dict, uint32_t inst)
{
    if (inst)
        for (const auto& it : items)
            if (it.id_inst == inst) return &it;

    const ProfileItem* best = nullptr;
    for (const auto& it : items)
        if (it.id_dict == dict)
            if (!best || it.attachments.size() > best->attachments.size())
                best = &it;
    return best;
}

static std::unordered_map<uint16_t, std::vector<SlotMod>> g_defMods;
static std::unordered_map<uint16_t, uint16_t> g_baseItem;

static void SR_LoadDefMods(const char* path){
    std::ifstream f(path);
    if(!f.is_open()){ printf("[SR] no %s\n", path); return; }
    std::string line; std::getline(f,line);
    while(std::getline(f,line)){
        if(line.empty()) continue;
        std::vector<std::string> c; std::string cur;
        for(char ch:line){ if(ch==';'){c.push_back(cur);cur.clear();} else cur+=ch; }
        c.push_back(cur);
        if(c.size()<4) continue;
        uint16_t w=(uint16_t)strtoul(c[0].c_str(),0,10);
        uint16_t m=(uint16_t)strtoul(c[3].c_str(),0,10);
        if(w&&m&&!c[2].empty()) g_defMods[w].push_back(SlotMod{c[2],m});
    }
    printf("[SR] default modules: %zu weapons\n", g_defMods.size());
}

static void SR_LoadBaseItems(const char* path){    // items.csv
    std::ifstream f(path);
    if(!f.is_open()) return;
    std::string line; std::getline(f,line);
    auto sp=[](const std::string& s){ std::vector<std::string> v; std::string c;
        for(char ch:s){ if(ch==';'){v.push_back(c);c.clear();} else c+=ch; } v.push_back(c); return v; };
    auto hdr=sp(line); int iD=-1,iB=-1;
    for(int i=0;i<(int)hdr.size();++i){
        if(hdr[i]=="dict_id") iD=i;
        if(hdr[i]=="base_item_dict_id") iB=i;
    }
    if(iD<0||iB<0) return;
    while(std::getline(f,line)){
        auto c=sp(line);
        if((int)c.size()<=max(iD,iB)) continue;
        uint16_t d=(uint16_t)strtoul(c[iD].c_str(),0,10);
        uint16_t b=(uint16_t)strtoul(c[iB].c_str(),0,10);
        if(d&&b) g_baseItem[d]=b;
    }
    printf("[SR] base items: %zu\n", g_baseItem.size());
}

static uint16_t SR_AmmoFor(uint16_t wd){
    for(int hop=0; hop<4; ++hop){
        auto it=g_weaponAmmo.find(wd);
        if(it!=g_weaponAmmo.end() && it->second) return it->second;
        auto b=g_baseItem.find(wd);
        if(b==g_baseItem.end()||!b->second||b->second==wd) break;
        wd=b->second;                       // премиум-вариант → базовое оружие
    }
    printf("[SR] WARNING: no compatible_ammo for %u, fallback %u\n", wd, SR_AMMO_DICT);
    return SR_AMMO_DICT;
}

static void SR_AiBlock(SRWriter& w) {
    const float g1[12] = { 90.f,1.6f,0.2f,150.f,4.f,2.f,0.4f,1.f, 8.f,20.f,120.f,30.f };
    for (float x : g1) w.f32(x);
    w.str("silent");
    const float g2[18] = { 1.f,2.f,0.f,0.2f,90.f,  1.f,2.f,0.f,0.2f,60.f,
                           0.5f,3.f,0.5f,3.f,60.f,0.45f,0.45f,12.f };
    for (float x : g2) w.f32(x);
    w.u32(3);
    const uint32_t ints[9] = { 150,400,250,400,150,450,800,900,4000 };
    for (uint32_t x : ints) w.u32(x);
    const uint32_t fq[3][4] = { {2,2,80,60},{3,3,120,80},{4,4,200,120} };
    const float dist[3] = { 20.f,50.f,100.f };
    for (int i = 0; i < 3; i++) { w.u32(fq[i][0]); w.u32(fq[i][1]); w.u32(fq[i][2]); w.u32(fq[i][3]); w.f32(dist[i]); }
}

static void SR_BotRecord(SRWriter& w, int k, uint16_t weaponDict, uint16_t ammoDict,
                         const std::vector<SRMod>& mods) {
    const bool hasAmmo = (ammoDict != 0);
    const int nMods = (int)mods.size();
    const int nItems = 7 + 1 + (hasAmmo ? 1 : 0) + nMods;   // броня+оружие+ammo+модули
    const uint32_t base = 1000 + k * 40;
    const uint32_t weaponIid = base + 7;

    w.u8(1);                                                // team 1
    char name[32]; snprintf(name, sizeof(name), "Bot %d", k + 1);
    w.str(name); w.str("");
    uint64_t acc = (0xB07ULL << 32) | (uint64_t)(k + 1);
    w.raw((const uint8_t*)&acc, 8);
    w.u32(0); w.u32(0); w.u32((uint32_t)k);                 // ai_id
    w.u8(0); w.u8(0); w.u8(0);
    w.u32(0); w.u32(0); w.u16(0);
    w.u8(1); w.u8((uint8_t)nItems);

    // профиль: слоты 0..6 броня, 7 оружие, 8 ammo
    w.u8(0); w.u8(1); w.u32(1); w.str("p");
    uint32_t mask = (1u << 7);
    for (int s = 0; s < 7; s++) mask |= (1u << s);
    if (hasAmmo) mask |= (1u << 8);
    w.u32(mask);
    for (int s = 0; s < 7; s++) { w.u16((uint16_t)s); w.u16(0); }
    w.u16(7); w.u16(0);
    if (hasAmmo) { w.u16(8); w.u16(30); }
    for (int i = 0; i < 18; i++) w.u8(0);
    w.str("silent");

    // item[0..6]: броня
    for (int s = 0; s < 7; s++) {
        w.u32(base + s); w.u32(0); w.u16(0); w.u16(SR_BOT_ARMOR[s]); w.u32(100);
        w.u8(0); w.u8(0); w.u8(0); w.u8(0);
    }
    // item[7]: оружие; n4 ссылается на РЕАЛЬНЫЕ uid модулей (ниже)
    w.u32(weaponIid); w.u32(0); w.u16(0); w.u16(weaponDict); w.u32(weaponDict);
    w.u8(0); w.u8(0); w.u8(0);
    w.u8((uint8_t)nMods);
    for (int i = 0; i < nMods; i++) {
        const auto& m = mods[i];
        w.u16(m.dict); w.u32(base + 9 + i); w.u32(0);       // реальный uid модуля
        w.u8((uint8_t)m.slot.size());
        for (char c : m.slot) w.u8((uint8_t)c);
        w.u8(0);
    }
    // item[8]: ammo
    if (hasAmmo) {
        w.u32(base + 8); w.u32(0); w.u16(0); w.u16(ammoDict); w.u32(3000);
        w.u8(0); w.u8(0); w.u8(0); w.u8(0);
    }
    // item[9..]: модули как отдельные предметы (owner = оружие)
    for (int i = 0; i < nMods; i++) {
        w.u32(base + 9 + i); w.u32(weaponIid); w.u16(0); w.u16(mods[i].dict); w.u32(1);
        w.u8(0); w.u8(0); w.u8(0); w.u8(0);
    }

    SR_AiBlock(w);
    w.u8((uint8_t)(k % 31)); w.u8((uint8_t)((k * 7 + 3) % 30));
    w.u32(3); w.f32(1.0f); w.u8(75); w.u8(1);
}

inline bool SR_BuildOptions(const uint8_t* buf, int len,
                            const std::vector<ProfileItem>& items,
                            std::vector<uint8_t>& out)
{
    const uint8_t* rec = nullptr; int recLen = 0;
    uint32_t weaponIid = 0; uint16_t weaponDict = 0;
    std::vector<SRMod> mods;
    if (!SR_ParseWeapon(buf, len, rec, recLen, weaponIid, weaponDict, mods)) return false;
    if (weaponDict == 0) weaponDict = 0x0003;

    // модули берём из профиля, а не из пустого запроса клиента
        mods.clear();
    std::vector<ProfileItem> local = items;          // копия — пополнится синтетикой
    const ProfileItem* pw = SR_FindWeapon(local, weaponDict, weaponIid);
    uint32_t useIid = weaponIid ? weaponIid : 0x7FFF0002u;

    if (!pw) {
        ProfileItem synth;
        synth.id_inst = useIid;
        synth.id_dict = weaponDict;
        synth.id_camodict = weaponDict;
        synth.id_qty = 0;
        uint32_t mid = 0x7FFF1000u;
        auto dm = g_defMods.find(weaponDict);
        if (dm != g_defMods.end())
            for (const auto& b : dm->second) {
                ProfileItem m;
                m.id_inst = mid++; m.id_dict = b.dict; m.id_camodict = b.dict;
                m.id_qty = 0xFFFFFFFF; m.id_owner = 0;
                local.push_back(m);
                synth.attachments[b.slot] = m.id_inst;
            }
        local.push_back(synth);
        pw = &local.back();
        printf("[SR] synth weapon 0x%04X, default modules=%zu\n",
               weaponDict, synth.attachments.size());
    }
    useIid = pw->id_inst;
    for (const auto& a : pw->attachments) {
        SRMod m; m.slot = a.first; m.uid = a.second; m.dict = 0;
        for (const auto& o : local) if (o.id_inst == a.second) { m.dict = o.id_dict; break; }
        if (m.dict) mods.push_back(m);
    }
    printf("[SR] weapon dict=%u inst=0x%08X profile=%s mods=%zu\n",
           weaponDict, useIid, pw ? "yes" : "NO", mods.size());

    const uint16_t ammoDict  = SR_AmmoFor(weaponDict);
    const bool     hasAmmo   = (ammoDict != 0);
    const uint16_t botWeapon = SR_BOT_WEAPON_DICT ? SR_BOT_WEAPON_DICT : weaponDict;
    const uint16_t botAmmo   = SR_BOT_AMMO_DICT   ? SR_BOT_AMMO_DICT   : ammoDict;
    const int bots   = SR_BOT_COUNT;
    const int nItems = 1 + (hasAmmo ? 1 : 0) + (int)mods.size();
    if (nItems > 255 || 1 + bots > 20) return false;
    uint32_t matchId = (uint32_t)((time(nullptr) & 0x7FFFFFFF) | 1);

    SRWriter w;
    w.u16(100); w.u16(0); w.u8(50);
    w.u8((uint8_t)(1 + bots));
    w.u32(matchId);
    w.u8(0); w.u8(1); w.u8(0); w.u8(0); w.u8(1); w.u8(0);
    w.str("shooting_range"); w.str("shooting_range/test");

    // человек
    w.u8(0); w.str("TestPlayer"); w.str("");
    uint64_t acc = 1; w.raw((const uint8_t*)&acc, 8);
    w.u32(0); w.u32(0); w.u32(0xFFFFFFFF);
    w.u8(0); w.u8(0); w.u8(0); w.u32(0); w.u32(0); w.u16(0);
    w.u8(1); w.u8((uint8_t)nItems);
    w.u8(0); w.u8(1); w.u32(1); w.str("p");
    uint32_t mask = (1u << 7); if (hasAmmo) mask |= (1u << 8);
    w.u32(mask);
    w.u16(0); w.u16(0);
    if (hasAmmo) { w.u16(1); w.u16(SR_AMMO_ROUNDS); }
    for (int i = 0; i < 18; i++) w.u8(0);
    w.str("");

    // оружие: полная запись из профиля (модификаторы + n4)
    if (pw) {
        IW iw; WriteItemRecord(iw, *pw, local);
        w.raw(iw.b.data(), iw.b.size());
    } else {
        std::vector<uint8_t> wrec(rec, rec + recLen);
        memcpy(wrec.data(), &useIid, 4);
        uint32_t val = weaponDict; memcpy(wrec.data() + 12, &val, 4);
        w.raw(wrec.data(), wrec.size());
    }
    if (hasAmmo) {
        w.u32(0x7FFF0001); w.u32(0); w.u16(0); w.u16(ammoDict); w.u32(SR_AMMO_STORAGE);
        w.u8(0); w.u8(0); w.u8(0); w.u8(0);
    }
    for (const auto& m : mods) {
        const ProfileItem* mi = nullptr;
        for (const auto& o : local) if (o.id_inst == m.uid) { mi = &o; break; }
        if (mi) { IW iw; WriteItemRecord(iw, *mi, local); w.raw(iw.b.data(), iw.b.size()); }
        else {
            w.u32(m.uid); w.u32(useIid); w.u16(0); w.u16(m.dict); w.u32(1);
            w.u8(0); w.u8(0); w.u8(0); w.u8(0);
        }
    }

    for (int k = 0; k < bots; k++) SR_BotRecord(w, k, botWeapon, botAmmo, mods);
    for (int i = 0; i < 100; i++) w.u8(0);
    out.swap(w.b);
    return true;
}

inline bool SR_Make83Payload(const uint8_t* buf, int len,
                             const std::vector<ProfileItem>& items,
                             std::vector<uint8_t>& payload)
{
    std::vector<uint8_t> opts;
    if (!SR_BuildOptions(buf, len, items, opts)) return false;
    printf("[SR] options: %zu bytes, players=%d\n", opts.size(), 1 + SR_BOT_COUNT);
    if (SR_DEBUG_DUMP) {
        for (size_t i = 0; i < opts.size(); i += 16) {
            printf("  %04X: ", (unsigned)i);
            for (size_t j = 0; j < 16 && i + j < opts.size(); j++) printf("%02X ", opts[i + j]);
            printf("\n");
        }
    }
    std::vector<uint8_t> blob;
    if (!SR_CompressLZMA2(opts, blob)) { blob.clear(); SR_StoredLZMA2(opts, blob); }
    printf("[SR] raw=%zu packed=%zu\n", opts.size(), blob.size());

    payload.clear();
    payload.push_back(0x5B); payload.push_back(0x03);
    uint32_t sz = (uint32_t)blob.size();
    for (int i = 0; i < 4; i++) payload.push_back((sz >> (8 * i)) & 0xFF);
    payload.insert(payload.end(), blob.begin(), blob.end());
    return true;
}