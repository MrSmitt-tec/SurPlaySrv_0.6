#pragma once
#include <vector>
#include <string>
#include <set>
#include <unordered_map>
#include <functional>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cctype>
#include "ProfileInventory.h"
#include "ProfileJson.h"
#include "ItemWire.h"
#include "ModGen.h"
#include "lzma.h"


// ================= writers =================
static inline void SP8 (std::vector<uint8_t>& p, uint8_t v){ p.push_back(v); }
static inline void SP16(std::vector<uint8_t>& p, uint16_t v){ p.push_back(v&0xFF); p.push_back((v>>8)&0xFF); }
static inline void SP32(std::vector<uint8_t>& p, uint32_t v){ for(int i=0;i<4;i++) p.push_back((v>>(8*i))&0xFF); }
static inline void SPF (std::vector<uint8_t>& p, float f){ uint8_t t[4]; memcpy(t,&f,4); p.insert(p.end(),t,t+4); }

static uint8_t g_activeFaction = 0;

static void ShopDump(const char* tag, const std::vector<uint8_t>& p){
    printf("[SHOP] %s (%zu bytes):\n", tag, p.size());
    for(size_t i=0;i<p.size();i+=16){
        printf("  %04X: ", (unsigned)i);
        for(size_t j=0;j<16 && i+j<p.size();j++) printf("%02X ", p[i+j]);
        printf("\n");
        if(i>=256){ printf("  ... (truncated)\n"); break; }
    }
}

// ================= LZMA2 =================
// Порог датаграммы клиента: 1108 проходит, 1209 — обрыв потока и assert("result").
static bool ShopLZMA2p(const std::vector<uint8_t>& in, std::vector<uint8_t>& out,
                       int lc, int pb)
{
    lzma_options_lzma opt;
    if(lzma_lzma_preset(&opt, 9 | LZMA_PRESET_EXTREME)) return false;
    opt.dict_size = 4096;
    opt.mode      = LZMA_MODE_NORMAL;
    opt.nice_len  = 273;
    opt.mf        = LZMA_MF_BT4;
    opt.depth     = 0;
    opt.lc = lc; opt.lp = 0; opt.pb = pb;

    lzma_filter f[2]={{LZMA_FILTER_LZMA2,&opt},{LZMA_VLI_UNKNOWN,NULL}};
    lzma_stream s=LZMA_STREAM_INIT;
    if(lzma_raw_encoder(&s,f)!=LZMA_OK) return false;
    out.assign(in.size()*2+4096, 0);
    s.next_in=in.data();   s.avail_in=in.size();
    s.next_out=out.data(); s.avail_out=out.size();
    lzma_ret r=lzma_code(&s,LZMA_FINISH);
    size_t produced=out.size()-s.avail_out;
    lzma_end(&s);
    if(r!=LZMA_STREAM_END){ out.clear(); return false; }
    out.resize(produced);
    return true;
}

static bool ShopLZMA2(const std::vector<uint8_t>& in, std::vector<uint8_t>& out){
    return ShopLZMA2p(in, out, 3, 2);
}
static void ShopStoredLZMA2(const std::vector<uint8_t>& in, std::vector<uint8_t>& out){
    const size_t CH = 0x10000;
    for(size_t i=0;i<in.size();i+=CH){
        size_t n = min(CH, in.size()-i);
        out.push_back(i==0 ? 0x01 : 0x02);
        out.push_back((uint8_t)(((n-1)>>8)&0xFF));
        out.push_back((uint8_t)((n-1)&0xFF));
        out.insert(out.end(), in.begin()+i, in.begin()+i+n);
    }
    out.push_back(0x00);
}

// ================= данные предметов =================
static std::unordered_map<uint16_t,uint8_t>     g_saleConf;
static std::unordered_map<uint16_t,uint8_t>     g_itemLevel;
static std::unordered_map<uint16_t,uint8_t>     g_itemFaction;
static std::unordered_map<uint16_t,std::string> g_itemName;
static std::set<uint16_t> g_premiumSet;
static std::set<uint16_t> g_eventSet;

static std::vector<std::string> ShopSplit(const std::string& s, char sep){
    std::vector<std::string> v; std::string c;
    for(char ch : s){ if(ch==sep){ v.push_back(c); c.clear(); } else if(ch!='\r') c.push_back(ch); }
    v.push_back(c); return v;
}
static std::string ShopTrim(std::string s){
    size_t b=s.find_first_not_of(" \t\r\n");
    if(b==std::string::npos) return std::string();
    size_t e=s.find_last_not_of(" \t\r\n");
    return s.substr(b,e-b+1);
}
// авто-определение разделителя (Excel может сохранить с табами)
static char ShopSep(const std::string& hdr){
    if(hdr.find(';')!=std::string::npos) return ';';
    if(hdr.find('\t')!=std::string::npos) return '\t';
    if(hdr.find(',')!=std::string::npos) return ',';
    return ';';
}

static bool ShopLoadItemInfo(const char* path){
    std::ifstream f(path, std::ios::binary);
    if(!f.is_open()){ printf("[SHOP] ERROR: cannot open %s\n", path); return false; }
    std::string line;
    if(!std::getline(f,line)) return false;
    if(line.size()>=3 && (unsigned char)line[0]==0xEF) line=line.substr(3);

    char sep = ShopSep(line);
    auto hdr = ShopSplit(line,sep);
    int iName=-1,iDict=-1,iConf=-1,iLvl=-1,iFac=-1;
    for(int i=0;i<(int)hdr.size();++i){
        std::string h=ShopTrim(hdr[i]);
        if(h=="name") iName=i;
        else if(h=="dict_id") iDict=i;
        else if(h=="sale_confirmation_level") iConf=i;
        else if(h=="item_level") iLvl=i;
        else if(h=="faction") iFac=i;
    }
    if(iDict<0){ printf("[SHOP] ERROR: no dict_id column in %s\n", path); return false; }

    auto num=[&](const std::vector<std::string>& c,int idx)->uint32_t{
        if(idx<0||idx>=(int)c.size()) return 0;
        std::string v=ShopTrim(c[idx]);
        if(v.empty()||v=="-") return 0;
        return (uint32_t)strtoul(v.c_str(),0,10);
    };

    size_t rows=0;
    while(std::getline(f,line)){
        if(ShopTrim(line).empty()) continue;
        auto c=ShopSplit(line,sep);
        uint16_t d=(uint16_t)num(c,iDict);
        if(!d) continue;
        if(iName>=0 && iName<(int)c.size()) g_itemName[d]=ShopTrim(c[iName]);
        g_saleConf[d]    =(uint8_t)num(c,iConf);
        g_itemLevel[d]   =(uint8_t)num(c,iLvl);
        g_itemFaction[d] =(uint8_t)num(c,iFac);
        ++rows;
    }
    printf("[SHOP] item info: %zu rows (sep='%c')\n", rows, sep=='\t'?'T':sep);
    return rows>0;
}

static size_t ShopLoadDictSet(const char* path, std::set<uint16_t>& out){
    out.clear();
    std::ifstream f(path, std::ios::binary);
    if(!f.is_open()) return 0;
    std::string line; std::getline(f,line);
    while(std::getline(f,line)){
        if(line.empty()) continue;
        uint32_t d=(uint32_t)strtoul(line.c_str(),0,10);
        if(d && d<=0xFFFF) out.insert((uint16_t)d);
    }
    return out.size();
}

static bool ShopLoadPremium(const char* path){
    size_t n=ShopLoadDictSet(path,g_premiumSet);
    printf("[SHOP] premium set: %zu items (%s)\n", n, n?path:"MISSING -> name fallback");
    return n>0;
}

static bool ShopLoadEvents(const char* path){
    size_t n=ShopLoadDictSet(path,g_eventSet);
    if(n){ printf("[SHOP] event set: %zu items (file)\n", n); return true; }
    static const char* marks[]={
        "victoryday","leagues_","_ny1","newyear","summer","hw20","hw_1",
        "snow_20","event_","daily_bonus","daily_quest","sum19","_camo",
        "patrick2","legend_0","halloween","stpatrick", nullptr
    };
    for(const auto& kv : g_itemName){
        std::string s=kv.second;
        for(char& c:s) c=(char)tolower((unsigned char)c);
        for(int i=0;marks[i];++i)
            if(s.find(marks[i])!=std::string::npos){ g_eventSet.insert(kv.first); break; }
    }
    printf("[SHOP] event set: %zu items (name fallback)\n", g_eventSet.size());
    return !g_eventSet.empty();
}

static std::set<uint16_t> g_priorityDicts;

static void ShopSetPriorityFromInventory(const std::vector<ProfileItem>& items){
    g_priorityDicts.clear();
    for(const auto& it : items){
        g_priorityDicts.insert(it.id_dict);
        for(const auto& a : it.attachments)
            for(const auto& o : items)
                if(o.id_inst == a.second){ g_priorityDicts.insert(o.id_dict); break; }
    }
    printf("[SHOP] priority dicts: %zu\n", g_priorityDicts.size());
}

static std::set<uint16_t> g_leagueSet;

static bool ShopLoadLeague(const char* path){
    size_t n = ShopLoadDictSet(path, g_leagueSet);
    printf("[SHOP] league set: %zu items\n", n);
    return n > 0;
}

// лига + ивент → жетоны
inline bool ShopIsLeague(uint16_t d){
    return g_leagueSet.count(d) != 0;    // больше НЕ смотрим на g_eventSet
}

// индекс валюты в ProfileResources (0 silver, 1 gold, 6 tokens)
static int ShopCurrencyIndex(uint8_t kind){
    if(kind == 1) return 1;
    if(kind == 7) return 6;
    return 0;
}

// цена в жетонах по тиру — заглушка, реальных цен в клиенте нет
static uint32_t ShopTokenPrice(uint8_t L){
    static const uint32_t T[6] = {0, 200, 400, 800, 1600, 3200};
    return T[L];
}

inline bool ShopIsPremium(uint16_t d){
    if(!g_premiumSet.empty()) return g_premiumSet.count(d)!=0;
    auto n=g_itemName.find(d);
    if(n==g_itemName.end()) return false;
    std::string s=n->second;
    for(char& c:s) c=(char)tolower((unsigned char)c);
    if(s.rfind("league_",0)==0 || s.rfind("leagues_",0)==0) return false;
    return s.find("_premium")!=std::string::npos;
}

// ================= цены (wiki) =================
static uint8_t ShopLevelOf(uint16_t d){
    auto it=g_itemLevel.find(d);
    uint8_t L=(it==g_itemLevel.end())?1:it->second;
    if(L<1) L=1;
    if(L>5) L=5;
    return L;
}
static uint32_t ShopArmorPrice(uint8_t cat, uint8_t L){
    static const uint32_t A[6]={0,150,2300,6600,17500,35000};   // 1,2,4,6,7
    static const uint32_t B[6]={0,450,7000,19250,50000,100000}; // 3 торс
    static const uint32_t C[6]={0,300,4550,12400,37500,75000};  // 5 штаны
    if(cat==3) return B[L];
    if(cat==5) return C[L];
    return A[L];
}
static uint32_t ShopWeaponPrice(uint8_t cat, uint8_t L){
    static const uint32_t W[6]={0,750,11200,33000,87500,175000};
    static const uint32_t P[6]={0,750, 4550,13200,35000, 70000}; // пистолеты
    return (cat==17)?P[L]:W[L];
}
static uint32_t ShopGoldPrice(uint8_t cat, uint8_t L){
    static const uint32_t G[6]={0,350,700,1500,2000,3000};
    if(cat==17 && L>1) L--;
    return G[L];
}

struct ShopPrice { uint32_t a=0,b=0; uint16_t c=0; uint8_t kind=0; };

// единый источник цен для 8A, покупки и продажи
static ShopPrice ShopPriceOf(uint16_t dict, uint8_t type){
    ShopPrice r;
    bool module=(type>=41&&type<=53);
    bool ammo = (type==9 || type==18 || type==19 || type==20 || type==21);
    bool weapon=(type==8||type==13||type==14||type==15||type==16||type==17||type==36);
    uint8_t L=ShopLevelOf(dict);
    if(module)                   { r.a=200; r.b=0; r.c=(uint16_t)(r.a/20); }
    else if(ammo) {
        uint32_t clip = IW_ClipSize(dict);        // clip_size из ammo_params.csv
        if(!clip) clip = 30;
        r.a = clip * 3;                            // серебро за магазин
        r.b = 0;                                   // патроны не продаём обратно
        r.c = (uint16_t)(1 + ShopLevelOf(dict));   // золото — альтернатива
    }
    else if(ShopIsLeague(dict))  { r.a=ShopTokenPrice(L); r.b=r.a/4; r.kind=7;
                                   r.c=ShopGoldPrice(type,L); }
    else if(ShopIsPremium(dict)) { r.a=ShopGoldPrice(type,L);   r.b=r.a/4; r.kind=1; }
    else if(weapon)              { r.a=ShopWeaponPrice(type,L); r.b=r.a/4;
                                   r.c=ShopGoldPrice(type,L); }        // ← новое
    else                         { r.a=ShopArmorPrice(type,L);  r.b=r.a/4;
                                   r.c=ShopGoldPrice(type,L); }        // ← новое
    return r;
}

// ================= 8A: цены =================
static std::vector<uint8_t> ShopPrices8A(const std::unordered_map<uint16_t,uint8_t>& types,
                                         int filter = 0)
{
    struct Rec { uint32_t a,b; uint16_t dict,c; uint8_t kind,fs; };
    std::vector<Rec> recs;
    size_t nPrem=0;

    for(const auto& kv : types){
        uint16_t dict=kv.first; uint8_t type=kv.second;
        if(dict==0) continue;

        bool armour=(type>=1&&type<=7);
        bool weapon=(type==8||type==13||type==14||type==15||type==16||type==17||type==36);
        bool ammo  =(type==9||type==18||type==19||type==20||type==21);
        //bool module=(type>=41&&type<=53);
        bool isMod = (type>=41 && type<=53);

        if(!(armour||weapon||ammo||isMod)) continue;   // ← ammo снова шлём
        // if(g_eventSet.count(dict)) continue;         // ивент — мимо магазина
        if(filter==1 && !isMod) continue;   // только модули
        if(filter==2 &&  isMod) continue;   // всё кроме модулей
        ShopPrice pr=ShopPriceOf(dict,type);
        if(pr.kind==1) ++nPrem;
        Rec r; r.a=pr.a; r.b=pr.b; r.dict=dict; r.c=pr.c; r.kind=pr.kind; r.fs=1;
        recs.push_back(r);
    }

    // одинаковые цены подряд -> длинные постоянные участки -> лучше сжатие
    // --- сериализация + сжатие; mode: 0=цена, 1=dict, 2=категория+цена ---
    auto build = [&](std::vector<Rec> v, int mode, std::vector<uint8_t>& out) -> size_t {
        auto cat = [&](uint16_t d)->uint8_t {
            auto it = types.find(d);
            return it == types.end() ? 0 : it->second;
        };
        if(mode == 1)
            std::sort(v.begin(), v.end(), [](const Rec& x, const Rec& y){
                return x.dict < y.dict;
            });
        else if(mode == 2)
            std::sort(v.begin(), v.end(), [&](const Rec& x, const Rec& y){
                uint8_t cx = cat(x.dict), cy = cat(y.dict);
                if(cx != cy)       return cx < cy;
                if(x.kind != y.kind) return x.kind < y.kind;
                if(x.a != y.a)     return x.a < y.a;
                if(x.c != y.c)     return x.c < y.c;
                return x.dict < y.dict;
            });
        else
            std::sort(v.begin(), v.end(), [](const Rec& x, const Rec& y){
                if(x.kind != y.kind) return x.kind < y.kind;
                if(x.a != y.a)       return x.a < y.a;
                if(x.c != y.c)       return x.c < y.c;
                return x.dict < y.dict;
            });

        std::vector<uint8_t> raw; raw.reserve(v.size()*16);
        for(const auto& r : v){
            SP32(raw,r.a); SP32(raw,r.b); SP16(raw,r.dict); SP16(raw,r.c);
            SP8(raw,r.kind); SP8(raw,r.fs); SP8(raw,0); SP8(raw,0);
        }
        std::vector<uint8_t> blob;
        if(!ShopLZMA2(raw,blob)) return 0;
        out.clear(); SP8(out,0);
        out.insert(out.end(), blob.begin(), blob.end());
        return out.size()+5;
    };

        auto bestOf = [&](const std::vector<Rec>& v, std::vector<uint8_t>& out,
                        size_t& packet, const char*& mode) -> bool {
        size_t bs = 0; bool ok = false;
        const char* names[3] = {"price","dict","cat"};
        for(int m = 0; m < 3; ++m){
            std::vector<uint8_t> tmp;
            size_t s = build(v, m, tmp);
            if(s && (!bs || s < bs)){ bs = s; out = tmp; mode = names[m]; ok = true; }
        }
        packet = bs;
        return ok;
    };

    const size_t LIMIT = 1100;
    std::vector<uint8_t> best;
    size_t packet = 0;
    const char* mode = "price";
    bestOf(recs, best, packet, mode);

    printf("[SHOP] 8A: %zu records (%zu premium) best=%zu (%s)\n",
           recs.size(), nPrem, packet, mode);

    size_t dropped = 0;
    while(packet > LIMIT){
        std::vector<int> mods;
        for(int i=0;i<(int)recs.size();++i){
            uint8_t t = types.count(recs[i].dict) ? types.at(recs[i].dict) : 0;
            if(t>=41 && t<=53) mods.push_back(i);
        }
        if(mods.empty()) break;

        // сначала не-приоритетные, внутри группы — с наибольшим dict
        std::sort(mods.begin(), mods.end(), [&](int a,int b){
            bool pa = g_priorityDicts.count(recs[a].dict) != 0;
            bool pb = g_priorityDicts.count(recs[b].dict) != 0;
            if(pa != pb) return !pa;
            return recs[a].dict > recs[b].dict;
        });

        int chunk = std::min<int>(16, (int)mods.size());
        std::vector<int> kill(mods.begin(), mods.begin()+chunk);
        bool hitPriority = false;
        for(int idx : kill)
            if(g_priorityDicts.count(recs[idx].dict)) hitPriority = true;
        std::sort(kill.begin(), kill.end(), std::greater<int>());
        for(int idx : kill) recs.erase(recs.begin()+idx);
        dropped += kill.size();

        if(!bestOf(recs, best, packet, mode)) break;
        printf("[SHOP] 8A: trimmed %zu (total %zu) -> %zu records, packet=%zu%s\n",
               kill.size(), dropped, recs.size(), packet,
               hitPriority ? " [PRIORITY!]" : "");
    }

    if(best.empty() || packet > LIMIT){
        printf("[SHOP] 8A: FAILED (packet=%zu > %zu), not sent\n", packet, LIMIT);
        return std::vector<uint8_t>();
    }
    printf("[SHOP] 8A: SENT packet=%zu (%s order)\n", packet, mode);
    return best;
}

// ================= прочие пакеты =================
static std::vector<uint8_t> ShopGate9D(uint8_t faction){
    std::vector<uint8_t> p;
    SP8 (p,0);
    SP32(p,0x4E2);
    SP32(p,0);
    SP8 (p,faction);
    SP16(p,0);
    return p;
}

// 7 записей: 0 + фракции 1..6 (пакет 0x8E = 92 байта)
static std::vector<uint8_t> ShopFactions8E(uint8_t active){
    std::vector<uint8_t> p;
    SP8(p,7);
    SP32(p,0); SP32(p,0); SP32(p,0);
    for(uint32_t f=1; f<=6; ++f){ SP32(p,f); SP32(p,10); SP32(p,0); }
    SP8(p,active);
    SP8(p,0);
    return p;
}

// уровень развития фракции игрока (индекс = faction_id)
static uint8_t g_factionLevel[8] = {0,1,1,1,1,1,1,1};

static bool ShopLoadProgress(const char* path){
    std::ifstream f(path, std::ios::binary);
    if(!f.is_open()){ printf("[SHOP] no progress file, levels=1\n"); return false; }
    std::stringstream ss; ss<<f.rdbuf(); std::string t=ss.str();
    if(t.size()>=3 && (unsigned char)t[0]==0xEF) t=t.substr(3);
    pjson::Parser p(t); auto r=p.parse();
    if(!p.good()||r.t!=pjson::Val::OBJ) return false;
    const pjson::Val* a=r.find("levels");
    if(a && a->t==pjson::Val::ARR)
        for(size_t i=0;i<a->arr.size() && i<8;++i)
            if(a->arr[i].t==pjson::Val::NUM) g_factionLevel[i]=(uint8_t)a->arr[i].num;
    printf("[SHOP] faction levels: %d %d %d %d %d %d\n",
           g_factionLevel[1],g_factionLevel[2],g_factionLevel[3],
           g_factionLevel[4],g_factionLevel[5],g_factionLevel[6]);
    return true;
}

static bool ShopSaveProgress(const char* path){
    std::ofstream f(path, std::ios::binary|std::ios::trunc);
    if(!f.is_open()) return false;
    f << "{\n  \"levels\": [";
    for(int i=0;i<8;++i){ if(i) f<<", "; f<<(unsigned)g_factionLevel[i]; }
    f << "]\n}\n";
    return true;
}

static bool g_gatePremium = false;   // true = гейтить и премиум тоже

static void ShopSetActiveFaction(uint8_t f){
    g_activeFaction = (f >= 1 && f <= 6) ? f : 1;
}

static bool ShopLevelAllowed(uint16_t dict){
    uint8_t need = ShopLevelOf(dict);
    if(need <= 1) return true;                              // тир 1 всегда открыт
    if(!g_gatePremium && ShopIsPremium(dict)) return true;   // премиум — вне прогрессии

    auto fa = g_itemFaction.find(dict);
    uint8_t fac = (fa == g_itemFaction.end()) ? 0 : fa->second;

    // faction==0 → берём уровень АКТИВНОЙ фракции, а не пропускаем
    uint8_t idx  = (fac >= 1 && fac <= 6) ? fac : g_activeFaction;
    uint8_t have = g_factionLevel[idx];

    if(need <= have) return true;
    printf("[SHOP] LOCKED dict=0x%04X need=%u fac=%u idx=%u have=%u\n",
           dict, need, fac, idx, have);
    return false;
}

static bool g_allowGoldUnlock = true;   // false = старое поведение (жёсткий отказ)

// 0 серебро, 1 золото, 6 жетоны; -1 = покупка запрещена
static int ShopResolveCurrency(uint16_t dict, uint8_t kind){
    if(ShopLevelAllowed(dict)) return ShopCurrencyIndex(kind);
    if(!g_allowGoldUnlock) return -1;
    printf("[SHOP] level-locked dict=0x%04X -> GOLD unlock\n", dict);
    return 1;
}

// диагностика: что сервер знает о предмете
static void ShopDumpInfo(uint16_t dict){
    auto lv = g_itemLevel.find(dict);
    auto fa = g_itemFaction.find(dict);
    auto nm = g_itemName.find(dict);
    printf("[SHOP] info dict=%u name=%s level=%d faction=%d premium=%d league=%d\n", dict,
           nm == g_itemName.end() ? "?" : nm->second.c_str(),
           lv == g_itemLevel.end() ? -1 : (int)lv->second,
           fa == g_itemFaction.end() ? -1 : (int)fa->second,
           (int)ShopIsPremium(dict), (int)ShopIsLeague(dict));
}

static std::vector<uint8_t> ShopFactions92(uint8_t active){
    std::vector<uint8_t> p=ShopFactions8E(active);
    SP8(p,1);
    return p;
}

static std::vector<uint8_t> ShopService8D(){
    std::vector<uint8_t> p;
    uint32_t costs[6]={100,100,0,100,1000,0};
    for(uint32_t c:costs) SP32(p,c);
    for(int i=0;i<4;i++) SPF(p,1.0f);
    SP32(p,250);
    SP8(p,0);
    return p;
}

// ================= запись предмета =================
// единый формат с 89/87 (порядок n4 + отсев сирот и dict=0)
static void ShopWriteRecord(std::vector<uint8_t>& p, const ProfileItem& it,
                            const std::vector<ProfileItem>& all)
{
    IW w; WriteItemRecord(w, it, all);
    p.insert(p.end(), w.b.begin(), w.b.end());
}

static std::vector<uint8_t> ShopSellReply(uint32_t item, uint32_t amount){
    std::vector<uint8_t> p{0x46,0x01}; SP32(p,item); SP32(p,amount); return p;
}
static std::vector<uint8_t> ShopBuyReply(const std::vector<ProfileItem>& bought,
                                         const std::vector<ProfileItem>& all)
{
    std::vector<uint8_t> p{0x46,0x00}; SP8(p,0); SP8(p,(uint8_t)bought.size());
    for(const auto& it:bought) ShopWriteRecord(p,it,all);
    return p;
}

// ================= продажа =================
static bool ShopSell(std::vector<ProfileItem>& items, uint32_t uid, uint32_t amount){
    for(size_t i=0;i<items.size();++i){
        if(items[i].id_inst!=uid) continue;
        bool stack=(items[i].id_qty!=0 && items[i].id_qty!=0xFFFFFFFF);
        if(stack && items[i].id_qty>amount){ items[i].id_qty-=amount; return true; }
        for(auto& w:items)
            for(auto a=w.attachments.begin(); a!=w.attachments.end(); )
                if(a->second==uid) a=w.attachments.erase(a); else ++a;
        items.erase(items.begin()+i);
        return true;
    }
    return false;
}

// ================= покупка =================
// та же схема inst, что и ProfileInventory::GenerateInstId — без коллизий
static uint32_t ShopNextIndex(const std::vector<ProfileItem>& items){
    uint32_t mx=0;
    for(const auto& it:items){
        uint32_t block=(it.id_inst>>8)&0xFFFF, offset=it.id_inst&0xFF;
        if(block>=0x27 && offset>=0x10){
            uint32_t idx=(block-0x27)*240+(offset-0x10);
            if(idx>=mx) mx=idx+1;
        }
    }
    return mx;
}
static uint32_t ShopMakeInst(uint32_t idx){
    uint32_t block=0x27+(idx/240), offset=0x10+(idx%240);
    return (block<<8)|offset;
}

static std::vector<ProfileItem> ShopBuy(std::vector<ProfileItem>& items, uint16_t dict, uint8_t type,
        const std::unordered_map<uint16_t,std::vector<SlotMod>>& defMods)
{
    std::vector<ProfileItem> created;
    uint32_t idx=ShopNextIndex(items);

    ProfileItem it;
    it.id_inst=ShopMakeInst(idx++);
    it.id_dict=dict; it.id_camodict=dict;
    it.id_qty=0; it.id_owner=0;

    bool module=(type>=41&&type<=53);
    if(module){
        it.id_rar=(1u<<16)|0x0138;                 // group 312 = редкость модуля
        auto mods=modgen::Roll(dict,2);
        it.id_mod_1=mods.size()>0?mods[0]:0;
        it.id_mod_2=mods.size()>1?mods[1]:0;
        it.modifier_count=(uint8_t)(1+mods.size());
        printf("[SHOP] module 0x%04X mods: %08X %08X\n", dict, it.id_mod_1, it.id_mod_2);
    } else if(ShopIsPremium(dict)){
        auto mods=modgen::Roll(dict,3);            // премиум: 3 случайных
        it.id_mod_1=mods.size()>0?mods[0]:0;
        it.id_mod_2=mods.size()>1?mods[1]:0;
        it.id_mod_3=mods.size()>2?mods[2]:0;
        it.modifier_count=(uint8_t)mods.size();
        printf("[SHOP] premium 0x%04X mods: %08X %08X %08X\n",
               dict, it.id_mod_1, it.id_mod_2, it.id_mod_3);
    }

    uint32_t weaponInst=it.id_inst;
    items.push_back(it);

    const std::vector<SlotMod>* dm = nullptr;
    const char* src = "none";
    auto it1 = defMods.find(dict);
    if (it1 != defMods.end() && !it1->second.empty()) { dm = &it1->second; src = "csv"; }
    else {
        auto it2 = g_defMods.find(dict);
        if (it2 != g_defMods.end() && !it2->second.empty()) { dm = &it2->second; src = "extracted"; }
    }
    printf("[SHOP] buy 0x%04X default modules: %zu (%s)\n",
           dict, dm ? dm->size() : 0, src);

    if (dm) {
        for (const auto& b : *dm) {
            ProfileItem m;
            m.id_inst = ShopMakeInst(idx++);
            m.id_dict = b.dict; m.id_camodict = b.dict;
            m.id_qty = 0xFFFFFFFF; m.id_owner = 0;
            items.push_back(m);
            for (auto& w : items)
                if (w.id_inst == weaponInst) { w.attachments[b.slot] = m.id_inst; break; }
        }
    }
    // снимок оружия с уже заполненными привязками
    for(const auto& w:items)
        if(w.id_inst==weaponInst){ created.push_back(w); break; }
    for(const auto& b:items)
        for(const auto& a:created[0].attachments)
            if(b.id_inst==a.second){ created.push_back(b); break; }

    return created;
}