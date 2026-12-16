#pragma once
// Единый слой S->C push, повторяет skhid: crates/protocol/src/s2c/lobby.rs
//                                     servers/lobby-server/src/build.rs
#include <vector>
#include <string>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <unordered_map>
#include "lzma.h"

namespace srp {

// ---------- Writer (аналог protocol::Writer) ----------
struct W {
    std::vector<uint8_t> b;
    void u8 (uint8_t v){ b.push_back(v); }
    void u16(uint16_t v){ b.push_back(v&0xFF); b.push_back((v>>8)&0xFF); }
    void u32(uint32_t v){ for(int i=0;i<4;i++) b.push_back((v>>(8*i))&0xFF); }
    void f32(float v){ uint8_t t[4]; memcpy(t,&v,4); b.insert(b.end(),t,t+4); }
    void zeros(size_t n){ b.insert(b.end(), n, 0); }
    void str(const std::string& s){ b.push_back((uint8_t)s.size());
                                    for(char c:s) b.push_back((uint8_t)c); }
};

// ---------- LZMA2 ----------
// dict = 4096: декодер 8A/95 фиксированный 4 KiB (lzma2.rs, PROVEN)
inline bool lzma2(const std::vector<uint8_t>& in, std::vector<uint8_t>& out,
                  uint32_t dict = 4096)
{
    lzma_options_lzma opt;
    if (lzma_lzma_preset(&opt, 6)) return false;
    opt.dict_size = dict;
    lzma_filter f[2] = {{LZMA_FILTER_LZMA2,&opt},{LZMA_VLI_UNKNOWN,NULL}};
    lzma_stream s = LZMA_STREAM_INIT;
    if (lzma_raw_encoder(&s,f) != LZMA_OK) return false;
    out.resize(in.size()*2 + 1024);
    s.next_in = in.data();  s.avail_in  = in.size();
    s.next_out= out.data(); s.avail_out = out.size();
    lzma_ret r = lzma_code(&s, LZMA_FINISH);
    out.resize(out.size() - s.avail_out);
    lzma_end(&s);
    return r == LZMA_STREAM_END;
}

// ---------- кошелёк (build.rs: money_8b) ----------
struct Money {
    uint32_t silver = 1000000;
    uint32_t gold   = 10000;
    uint32_t event1 = 0;
    uint32_t parts  = 100000;   // spare parts — для мастерской
    uint32_t event2 = 0, event3 = 0, league = 0;
};

// ---------- 8B money ----------
inline std::vector<uint8_t> money_8b(const Money& m){
    W w; w.u32(m.silver); w.u32(m.gold); w.u32(m.event1);
    w.u32(m.parts); w.u32(m.event2); w.u32(m.event3); w.u32(m.league);
    return w.b;
}

// ---------- 8A prices (build.rs: prices_8a) ----------
// PriceRecord: a=цена, b=база продажи, dict, c=золото, d=kind(0 серебро/1 золото/7 лига), e=for_sale
inline std::vector<uint8_t> prices_8a(const std::unordered_map<uint16_t,uint8_t>& types)
{
    std::vector<std::pair<uint16_t,uint8_t>> items(types.begin(), types.end());
    std::sort(items.begin(), items.end());          // по dict, как BTreeMap в skhid

    W raw; size_t n = 0;
    for (auto& kv : items) {
        uint16_t dict = kv.first; uint8_t t = kv.second;
        if (!dict) continue;
        bool armour = (t>=1 && t<=7);
        bool weapon = (t==8||t==13||t==14||t==15||t==16||t==17||t==36||t==40);
        bool ammo   = (t==9);
        bool module = (t>=41 && t<=53);
        if (!(armour||weapon||ammo||module)) continue;

        uint32_t a, b, c; uint8_t kind = 0, for_sale = 1;
        if (module)      { a = 200;  b = 0;     c = a/20; }
        else if (ammo)   { a = 0;    b = 0;     c = 0;    }
        else if (weapon) { a = 3000; b = a/4;   c = 0;    }
        else             { a = 1500; b = a/4;   c = 0;    }

        raw.u32(a); raw.u32(b); raw.u16(dict); raw.u16((uint16_t)c);
        raw.u8(kind); raw.u8(for_sale); raw.zeros(2);
        n++;
    }
    std::vector<uint8_t> blob; lzma2(raw.b, blob);
    W w; w.u8(0);                                   // idx = 0
    w.b.insert(w.b.end(), blob.begin(), blob.end()); // БЕЗ поля размера
    printf("[8A] %zu items, raw=%zu packed=%zu\n", n, raw.b.size(), blob.size());
    return w.b;
}

// ---------- 8E factions (build.rs: factions_8e) ----------
inline std::vector<uint8_t> factions_8e(uint8_t active, uint32_t points = 1000000)
{
    W w; w.u8(5);
    w.u32(0); w.u32(0);  w.u32(0);                  // запись фракции 0 — нули
    for (uint32_t f=1; f<=4; f++){ w.u32(f); w.u32(10); w.u32(points); }
    w.u8(active);                                   // 0 = не вступил → магазин пуст
    w.u8(0);                                        // battle: нет
    return w.b;
}

// ---------- 92 = 8E + quests flag ----------
inline std::vector<uint8_t> factions_92(uint8_t active, uint32_t points = 1000000){
    std::vector<uint8_t> b = factions_8e(active, points);
    b.push_back(1);
    return b;
}

// ---------- 96 faction mask ----------
inline std::vector<uint8_t> faction_mask_96(){ return std::vector<uint8_t>{0x0F}; }

// ---------- 8D service prices (build.rs: service_prices_8d) ----------
inline std::vector<uint8_t> service_prices_8d(){
    W w;
    const uint32_t costs[6] = {100,100,0,100,1000,0};
    for (uint32_t c : costs) w.u32(c);
    for (int i=0;i<4;i++) w.f32(1.0f);              // sell_mult
    w.u32(250);                                     // exchange rate (0 делит на ноль)
    w.u8(0);
    return w.b;
}

// ---------- 8C level (build.rs: level_8c) ----------
inline std::vector<uint8_t> level_8c(uint8_t level=1, uint8_t points=0,
                                     uint32_t exp=0, uint32_t prev=0, uint32_t next=100)
{
    W w; w.u8(level); w.u8(points); w.u32(exp); w.u32(prev); w.u32(next);
    w.u8(0);            // n_skills = 0
    w.zeros(2);         // ← хвост твоего билда (body = 17)
    return w.b;
}

// ---------- 9B craft chances ----------
inline std::vector<uint8_t> craft_chances_9b(float regular=50.0f, float gold=100.0f){
    W w; w.f32(regular); w.f32(gold); return w.b;
}

// ---------- 95 shop: пустые offers, но ТАБЫ есть ----------
// Shop95: u32 n, n×ShopElem, u8 n2, n2×{u32 id, str64 name, u8 flag}
inline std::vector<uint8_t> shop_95(){
    W w; w.u32(0);                                  // 0 элементов (B5/B6 не разыменуют NULL)
    w.u8(1);                                        // 1 таб
    w.u32(1); w.str("shop"); w.u8(1);
    return w.b;
}

// ---------- A4: снять limited access ----------
inline std::vector<uint8_t> limited_access_off_a4(){ return std::vector<uint8_t>{0}; }

} // namespace srp