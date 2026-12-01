#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <algorithm>
#include "ProfileInventory.h"
#include "lzma.h"

// ---------- writers ----------
static inline void SP8 (std::vector<uint8_t>& p, uint8_t v){ p.push_back(v); }
static inline void SP16(std::vector<uint8_t>& p, uint16_t v){ p.push_back(v&0xFF); p.push_back((v>>8)&0xFF); }
static inline void SP32(std::vector<uint8_t>& p, uint32_t v){ for(int i=0;i<4;i++) p.push_back((v>>(8*i))&0xFF); }
static inline void SPF (std::vector<uint8_t>& p, float f){ uint8_t t[4]; memcpy(t,&f,4); p.insert(p.end(),t,t+4); }

static uint8_t g_activeFaction = 0;      // 0 = не вступил

// ---------- hex dump ----------
static void ShopDump(const char* tag, const std::vector<uint8_t>& p){
    printf("[SHOP] %s (%zu bytes):\n", tag, p.size());
    for(size_t i=0;i<p.size();i+=16){
        printf("  %04X: ", (unsigned)i);
        for(size_t j=0;j<16 && i+j<p.size();j++) printf("%02X ", p[i+j]);
        printf("\n");
        if(i>=256){ printf("  ... (truncated)\n"); break; }
    }
}

// ---------- LZMA2: словарь 4 KiB (декодер клиента) ----------
static bool ShopLZMA2(const std::vector<uint8_t>& in, std::vector<uint8_t>& out){
    lzma_options_lzma opt;
    if(lzma_lzma_preset(&opt,6)) return false;
    opt.dict_size = 4096;
    lzma_filter f[2]={{LZMA_FILTER_LZMA2,&opt},{LZMA_VLI_UNKNOWN,NULL}};
    lzma_stream s=LZMA_STREAM_INIT;
    if(lzma_raw_encoder(&s,f)!=LZMA_OK) return false;
    out.resize(in.size()*2+1024);
    s.next_in=in.data(); s.avail_in=in.size();
    s.next_out=out.data(); s.avail_out=out.size();
    lzma_ret r=lzma_code(&s,LZMA_FINISH);
    out.resize(out.size()-s.avail_out); lzma_end(&s);
    return r==LZMA_STREAM_END;
}

// ---------- 9D: гейт лобби + ФРАКЦИЯ ----------
static std::vector<uint8_t> ShopGate9D(uint8_t faction){
    std::vector<uint8_t> p;
    SP8 (p, 0);          // A
    SP32(p, 0x4E2);      // flags: полный UI лобби
    SP32(p, 0);          // G
    SP8 (p, faction);    // ← ФРАКЦИЯ (1..4), 0 = не вступил
    SP16(p, 0);          // H
    return p;
}

// ---------- 8A: цены ----------
static std::vector<uint8_t> ShopPrices8A(const std::unordered_map<uint16_t,uint8_t>& types){
    std::vector<std::pair<uint16_t,uint8_t>> items(types.begin(), types.end());
    std::sort(items.begin(), items.end());

    std::vector<uint8_t> raw; size_t n=0;
    for(const auto& kv : items){
        uint16_t dict = kv.first; uint8_t type = kv.second;
        if(dict == 0) continue;

        bool armour = (type>=1 && type<=7);
        bool weapon = (type==8||type==13||type==14||type==15||type==16||type==17||type==36);
        bool ammo   = (type==9);
        bool module = (type>=41 && type<=53);
        if(!(armour||weapon||ammo||module)) continue;

        //uint32_t a, b; uint16_t c; uint8_t kind = 0, forSale = 1;
        //if(module){ a=200; b=0; c=(uint16_t)(a/20); }

        // ЭКСПЕРИМЕНТ: kind=1 (gold) — обходит требование фракции
        uint32_t a = 50;          // цена в золоте
        uint32_t b = 750;         // база продажи (серебро) — продажа остаётся рабочей
        uint16_t c = 0;
        uint8_t kind = 0;         // ← 1 = gold item
        uint8_t forSale = 1;
        if (module) { a = 200; b = 0; c = 10; kind = 0; }   // модули не трогаем
        else if(ammo){ a=0; b=0; c=0; }                 // патроны бесплатны, но listed
        else if(weapon){ a=3000; b=a/4; c=0; }
        else { a=1500; b=a/4; c=0; }

        SP32(raw,a); SP32(raw,b); SP16(raw,dict); SP16(raw,c);
        SP8(raw,kind); SP8(raw,forSale); SP8(raw,0); SP8(raw,0);
        n++;
    }
    std::vector<uint8_t> blob; ShopLZMA2(raw,blob);
    std::vector<uint8_t> p; SP8(p,0);                   // idx = 0
    p.insert(p.end(),blob.begin(),blob.end());
    printf("[SHOP] 8A: %zu items, raw=%zu packed=%zu\n", n, raw.size(), blob.size());
    return p;
}

// ---------- 8E: фракции ----------
static std::vector<uint8_t> ShopFactions8E(uint8_t active){
    std::vector<uint8_t> p;
    SP8(p,5);
    SP32(p,0); SP32(p,0);  SP32(p,0);                   // запись фракции 0 — нули
    for(uint32_t f=1; f<=4; f++){
        SP32(p,f); SP32(p,10); SP32(p,0);         // unlocked=10, очки репутации
    }
    SP8(p,active);                                      // активная фракция
    SP8(p,0);                                           // battle: нет
    return p;
}

// ---------- 8D: услуги ----------
static std::vector<uint8_t> ShopService8D(){
    std::vector<uint8_t> p;
    uint32_t costs[6]={100,100,0,100,1000,0};
    for(uint32_t c:costs) SP32(p,c);
    for(int i=0;i<4;i++) SPF(p,1.0f);                   // sell_mult
    SP32(p,250);                                        // exchange rate
    SP8(p,0);
    return p;
}

// ---------- запись предмета (формат 89) ----------
static void ShopWriteRecord(std::vector<uint8_t>& p, const ProfileItem& it,
                            const std::vector<ProfileItem>& all){
    SP32(p,it.id_inst); SP32(p,0); SP16(p,it.id_owner); SP16(p,it.id_dict);
    bool stack=(it.id_qty!=0 && it.id_qty!=0xFFFFFFFF);
    SP32(p, stack?it.id_qty:(uint32_t)it.id_dict);
    std::vector<uint32_t> mods;
    if((it.id_rar&0xFFFF)==0x0138 && it.id_rar) mods.push_back(it.id_rar);
    if(it.id_mod_1) mods.push_back(it.id_mod_1);
    if(it.id_mod_2) mods.push_back(it.id_mod_2);
    if(it.id_mod_3) mods.push_back(it.id_mod_3);
    SP8(p,(uint8_t)mods.size()); for(uint32_t m:mods) SP32(p,m);
    SP8(p,0); SP8(p,0);
    SP8(p,(uint8_t)it.attachments.size());
    for(const auto& att : it.attachments){
        uint16_t md=0;
        for(const auto& o:all) if(o.id_inst==att.second){ md=o.id_dict; break; }
        SP16(p,md); SP32(p,att.second); SP32(p,0);
        SP8(p,(uint8_t)att.first.size());
        for(char ch:att.first) SP8(p,(uint8_t)ch);
        SP8(p,0);
    }
}

static std::vector<uint8_t> ShopFactions92(uint8_t active){
    std::vector<uint8_t> p = ShopFactions8E(active);
    SP8(p, 1);                           // quests flag != 0 → подсистема квестов
    return p;
}

// ---------- ответы ----------
static std::vector<uint8_t> ShopSellReply(uint32_t item, uint32_t amount){
    std::vector<uint8_t> p{0x46,0x01}; SP32(p,item); SP32(p,amount); return p;
}
static std::vector<uint8_t> ShopBuyReply(const std::vector<ProfileItem>& bought,
                                         const std::vector<ProfileItem>& all){
    std::vector<uint8_t> p{0x46,0x00}; SP8(p,0); SP8(p,(uint8_t)bought.size());
    for(const auto& it:bought) ShopWriteRecord(p,it,all);
    return p;
}

// ---------- продажа ----------
static bool ShopSell(std::vector<ProfileItem>& items, uint32_t uid, uint32_t amount){
    for(size_t i=0;i<items.size();i++){
        if(items[i].id_inst!=uid) continue;
        bool stack=(items[i].id_qty!=0 && items[i].id_qty!=0xFFFFFFFF);
        if(stack && items[i].id_qty>amount){ items[i].id_qty-=amount; return true; }
        for(auto& w:items){
            for(auto a=w.attachments.begin(); a!=w.attachments.end(); ){
                if(a->second==uid) a=w.attachments.erase(a); else ++a;
            }
        }
        items.erase(items.begin()+i);
        return true;
    }
    return false;
}

// ---------- покупка ----------
static std::vector<ProfileItem> ShopBuy(std::vector<ProfileItem>& items, uint16_t dict, uint8_t type,
        const std::unordered_map<uint16_t,std::vector<SlotMod>>& defMods)
{
    std::vector<ProfileItem> created;
    uint32_t mx=0; for(auto& it:items) mx=max(mx,it.id_inst);
    ProfileItem it;
    it.id_inst=++mx; it.id_dict=dict; it.id_camodict=dict;
    it.id_qty=0; it.id_owner=0;
    if(type>=41 && type<=53){ it.id_rar=(1u<<16)|0x0138; it.modifier_count=1; }
    items.push_back(it); created.push_back(it);

    auto dm=defMods.find(dict);
    if(dm!=defMods.end()){
        for(const auto& b:dm->second){
            ProfileItem m; m.id_inst=++mx; m.id_dict=b.dict; m.id_camodict=b.dict;
            m.id_qty=0xFFFFFFFF; m.id_owner=0;
            items.push_back(m); created.push_back(m);
            for(auto& w:items) if(w.id_inst==it.id_inst){ w.attachments[b.slot]=m.id_inst; break; }
        }
        for(auto& c:created) if(c.id_inst==it.id_inst)
            for(auto& w:items) if(w.id_inst==it.id_inst){ c.attachments=w.attachments; break; }
    }
    return created;
}