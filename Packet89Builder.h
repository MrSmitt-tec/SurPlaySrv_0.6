#pragma once
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <unordered_set>
#include <unordered_map>
#include <filesystem>
#include <algorithm>
#include <set>
#include "lzma.h"
#include "PacketB3Builder.h"
#include "ProfileInventory.h"
#include "ItemWire.h"

class Packet89Builder {
public:
    using SlotMod = ::SlotMod;

    std::unordered_map<uint16_t, uint32_t> dict_to_inst;
    std::vector<uint8_t> compressed;
    std::set<uint32_t> hide_insts;   // дефолтные модули — не показываем плиткой

    uint32_t item_count = 0;
    uint32_t uncompressed_size = 0;
    bool ready = false;

    static const uint8_t TYPE_WEAPON = 8;
    static const uint16_t NO_OWNER = 0xFFFF;

    struct Op { uint32_t action; uint32_t inst; uint16_t dict; std::string slot; };

    struct CachedItem {
        uint16_t dict; uint16_t camodict; uint32_t inst; uint32_t qty;
        uint16_t owner; uint16_t skin; uint8_t flags; uint8_t grade; uint8_t rarity;
        std::vector<uint32_t> modifiers; char slot[32];
        CachedItem() : dict(0), camodict(0), inst(0), qty(0), owner(0), skin(0),
                       flags(0), grade(0), rarity(0) { memset(slot, 0, sizeof(slot)); }
    };
    std::vector<CachedItem> items;
    std::unordered_map<uint16_t, std::vector<SlotMod>> default_weapon_mods;

    // ===== утилиты =====
    static std::string Trim(const std::string& s) {
        size_t b = s.find_first_not_of(" \t\r\n"); if (b == std::string::npos) return "";
        size_t e = s.find_last_not_of(" \t\r\n"); return s.substr(b, e - b + 1);
    }
    static bool ParseId(const std::string& raw, uint16_t& out) {
        std::string t = Trim(raw); if (t.empty()) return false;
        try { unsigned long v;
            if (t.size() > 2 && t[0]=='0' && (t[1]=='x'||t[1]=='X')) v = std::stoul(t.substr(2),nullptr,16);
            else v = std::stoul(t,nullptr,10);
            if (v > 0xFFFF) return false; out = (uint16_t)v; return true;
        } catch (...) { return false; }
    }
    static std::vector<std::string> SplitLine(const std::string& line, char sep) {
        std::vector<std::string> res; std::string cur;
        for (char c : line) { if (c==sep){res.push_back(cur);cur.clear();} else cur.push_back(c); }
        res.push_back(cur); return res;
    }
    static char DetectSep(const std::string& h) {
        if (h.find(',')!=std::string::npos) return ',';
        if (h.find(';')!=std::string::npos) return ';';
        if (h.find('\t')!=std::string::npos) return '\t'; return ',';
    }
    static std::string StripBOM(const std::string& s) {
        if (s.size()>=3 && (unsigned char)s[0]==0xEF && (unsigned char)s[1]==0xBB && (unsigned char)s[2]==0xBF) return s.substr(3);
        return s;
    }
    static void Put16(std::vector<uint8_t>& v, uint16_t x){ v.push_back(x&0xFF); v.push_back((x>>8)&0xFF); }
    static void Put32(std::vector<uint8_t>& v, uint32_t x){ for(int i=0;i<4;i++) v.push_back((x>>(8*i))&0xFF); }

    std::vector<uint16_t> ReadItemIds(const char* filename) {
        std::vector<uint16_t> ids; std::ifstream f(filename);
        if (!f.is_open()) { printf("[89] Cannot open %s\n", filename); return ids; }
        std::string line;
        while (std::getline(f,line)) {
            if (line.empty()||line[0]=='#'||line[0]=='[') continue;
            size_t pos=line.find("0x"); if(pos==std::string::npos)pos=line.find("0X");
            if (pos==std::string::npos) continue;
            size_t end=pos+2; while(end<line.size()&&isxdigit((unsigned char)line[end]))end++;
            uint16_t id; if (ParseId(line.substr(pos,end-pos),id)) ids.push_back(id);
        }
        printf("[89] Loaded %zu item IDs from %s\n", ids.size(), filename); return ids;
    }
    bool LoadItemsAll(const char* filename, std::unordered_map<uint16_t,uint8_t>& types) {
        std::ifstream f(filename); if(!f.is_open()){printf("[89] Cannot open %s\n",filename);return false;}
        std::string header; if(!std::getline(f,header))return false; header=StripBOM(header);
        char sep=DetectSep(header); auto cols=SplitLine(header,sep);
        int iId=-1,iType=-1;
        for(size_t i=0;i<cols.size();i++){std::string c=Trim(cols[i]);for(auto&x:c)x=(char)tolower((unsigned char)x);
            if(c=="id")iId=(int)i; else if(c=="type")iType=(int)i;}
        if(iId<0||iType<0){printf("[89] items_all: no id/type columns\n");return false;}
        std::string line; size_t n=0;
        while(std::getline(f,line)){line=StripBOM(line);if(Trim(line).empty())continue;
            auto v=SplitLine(line,sep);if((int)v.size()<=iType)continue;
            uint16_t id;if(!ParseId(v[iId],id))continue;uint8_t type;
            try{type=(uint8_t)std::stoul(Trim(v[iType]));}catch(...){continue;}
            types[id]=type;n++;}
        printf("[89] items_all: %zu entries\n",n);return true;
    }
    bool LoadDefaultWeapon(const char* filename) {
        std::ifstream f(filename); if(!f.is_open()){printf("[89] Cannot open %s\n",filename);return false;}
        std::string header; if(!std::getline(f,header))return false; header=StripBOM(header);
        char sep=DetectSep(header); auto cols=SplitLine(header,sep);
        printf("[89] Default weapon columns: ");
        for(size_t i=1;i<cols.size();i++)printf("'%s' ",Trim(cols[i]).c_str()); printf("\n");
        std::string line; size_t n=0;
        while(std::getline(f,line)){line=StripBOM(line);if(Trim(line).empty())continue;
            auto v=SplitLine(line,sep);if(v.empty())continue;uint16_t wid;if(!ParseId(v[0],wid))continue;
            std::vector<SlotMod> list;
            for(size_t i=1;i<v.size()&&i<cols.size();i++){uint16_t m;if(!ParseId(v[i],m))continue;if(m==0)continue;
                std::string slot=Trim(cols[i]);list.push_back({slot,m});
                printf("[89]   Weapon 0x%04X: slot='%s', module=0x%04X\n",wid,slot.c_str(),m);}
            if(!list.empty()){default_weapon_mods[wid]=list;n++;}}
        printf("[89] Loaded default modules for %zu weapons from %s\n",n,filename);return true;
    }

    bool CompressLZMA2(const std::vector<uint8_t>& input, std::vector<uint8_t>& output) {
        lzma_options_lzma opt; if (lzma_lzma_preset(&opt,6)) return false; opt.dict_size=1<<19;
        lzma_filter filters[2]={{LZMA_FILTER_LZMA2,&opt},{LZMA_VLI_UNKNOWN,NULL}};
        lzma_stream strm=LZMA_STREAM_INIT; if(lzma_raw_encoder(&strm,filters)!=LZMA_OK)return false;
        output.resize(input.size()*2+1024);
        strm.next_in=input.data();strm.avail_in=input.size();strm.next_out=output.data();strm.avail_out=output.size();
        lzma_ret ret=lzma_code(&strm,LZMA_FINISH);output.resize(output.size()-strm.avail_out);lzma_end(&strm);
        return ret==LZMA_STREAM_END;
    }

    bool SaveEncrypted(const char* filename) {
        std::ofstream f(filename,std::ios::binary); if(!f.is_open()){printf("[89] Cannot save %s\n",filename);return false;}
        uint32_t sz=(uint32_t)compressed.size();
        f.write((char*)&sz,4);f.write((char*)&item_count,4);f.write((char*)&uncompressed_size,4);
        f.write((char*)compressed.data(),sz);printf("[89] Saved encrypted %u bytes to %s\n",sz,filename);return true;
    }
    bool LoadEncrypted(const char* filename) {
        std::ifstream f(filename,std::ios::binary); if(!f.is_open())return false;
        uint32_t sz,ic,us;f.read((char*)&sz,4);f.read((char*)&ic,4);f.read((char*)&us,4);
        if(sz>10*1024*1024)return false;compressed.resize(sz);f.read((char*)compressed.data(),sz);
        item_count=ic;uncompressed_size=us;ready=true;
        printf("[89] Loaded encrypted %u bytes from %s (items=%u)\n",sz,filename,ic);return true;
    }

    // ===== модификаторы предмета (rarity + статы) =====
    static std::vector<uint32_t> CollectMods(const ProfileItem& p) {
        std::vector<uint32_t> mods;
        if ((p.id_rar & 0xFFFF) == 0x0138 && p.id_rar != 0) mods.push_back(p.id_rar);
        if (p.id_mod_1) mods.push_back(p.id_mod_1);
        if (p.id_mod_2) mods.push_back(p.id_mod_2);
        if (p.id_mod_3) mods.push_back(p.id_mod_3);
        return mods;
    }

    // ===== ГЛАВНОЕ: сборка 89 из профиля (исправленный owner/bound/c) =====
        // ===== ГЛАВНОЕ: сборка 89 из профиля =====
    bool BuildPacketBodyFromProfile(const std::vector<ProfileItem>& items) {
        // отправляем ВСЕ предметы, включая прикреплённые модули:
        // клиенту они нужны в инвентаре для лукапа в мастерской
        // (sub_20028C7F0 ищет предмет по inst, иначе fill_item_craft_data не сработает)
        IW w;
        uint32_t shown = 0, hidden = 0;
        for (const auto& it : items) {
            if (hide_insts.count(it.id_inst)) { ++hidden; continue; }
            WriteItemRecord(w, it, items);
            ++shown;
        }

        const auto& raw = w.b;
        uncompressed_size = (uint32_t)raw.size();
        printf("[89] items=%u (total=%zu, hidden_defaults=%u), raw=%zu\n",
               shown, items.size(), hidden, raw.size());

        // LZMA2, словарь 512 KiB
        lzma_options_lzma opt;
        if (lzma_lzma_preset(&opt, 6)) return false;
        opt.dict_size = 1u << 19;

        lzma_filter f[2] = { {LZMA_FILTER_LZMA2, &opt}, {LZMA_VLI_UNKNOWN, NULL} };
        lzma_stream s = LZMA_STREAM_INIT;
        if (lzma_raw_encoder(&s, f) != LZMA_OK) return false;

        std::vector<uint8_t> blob(raw.size() * 2 + 1024);
        s.next_in  = raw.data();  s.avail_in  = raw.size();
        s.next_out = blob.data(); s.avail_out = blob.size();
        lzma_ret r = lzma_code(&s, LZMA_FINISH);
        blob.resize(blob.size() - s.avail_out);
        lzma_end(&s);
        if (r != LZMA_STREAM_END) { printf("[89] lzma2 failed\n"); return false; }

        compressed = blob;
        item_count = shown;
        ready      = true;
        return true;
    }

    // ===== legacy-путь (CachedItem) — оставлен для совместимости =====
    bool BuildPacketBody() {
        std::vector<uint8_t> raw;
        for (auto& it : items) {
            Put32(raw, it.inst); Put32(raw, it.qty); Put16(raw, it.owner);
            Put16(raw, it.dict); Put32(raw, it.camodict);
            raw.push_back((uint8_t)(1 + it.modifiers.size()));
            raw.push_back(0x38); raw.push_back(0x01); raw.push_back(it.rarity); raw.push_back(0x00);
            for (uint32_t m : it.modifiers) Put32(raw, m);
            raw.push_back(0); raw.push_back(0); raw.push_back(0);
        }
        uncompressed_size=(uint32_t)raw.size(); item_count=(uint32_t)items.size();
        if (!CompressLZMA2(raw, compressed)) return false; ready=true; return true;
    }

    std::vector<uint8_t> BuildBody(uint8_t order_id) {
        std::vector<uint8_t> pkt; pkt.reserve(13+compressed.size());
        pkt.push_back(order_id);
        uint32_t capacity=item_count*2; if(capacity<256)capacity=256;
        Put32(pkt,capacity); Put32(pkt,item_count);
        pkt.push_back(0x09);pkt.push_back(0x01);pkt.push_back(0x11);pkt.push_back(0x04);
        pkt.insert(pkt.end(),compressed.begin(),compressed.end());
        return pkt;
    }

    // ===== заглушки-совместимости (не используются в текущем main) =====
    bool SaveBin(const char* f){ std::ofstream o(f,std::ios::binary); if(!o.is_open())return false;
        uint32_t magic=0x58394D43,count=(uint32_t)items.size();o.write((char*)&magic,4);o.write((char*)&count,4);
        for(auto&it:items)o.write((char*)&it,sizeof(CachedItem));return true; }
    bool LoadBin(const char* f){ std::ifstream i(f,std::ios::binary); if(!i.is_open())return false;
        uint32_t magic,count;i.read((char*)&magic,4);if(magic!=0x58394D43)return false;i.read((char*)&count,4);
        items.resize(count);for(auto&it:items)i.read((char*)&it,sizeof(CachedItem));return true; }
    bool CacheMatchesItemsList(const char* f){ std::ifstream i(f); if(!i.is_open())return false;
        size_t n=0;std::string l;while(std::getline(i,l)){if(l.find("0x")!=std::string::npos||l.find("0X")!=std::string::npos)n++;}
        size_t base=0;for(auto&it:items)if(it.qty!=0xFFFFFFFF)base++;return base==n; }
    void BuildFromItemsList(const std::vector<uint16_t>&,const std::unordered_map<uint16_t,uint8_t>&,
                            const std::unordered_map<uint16_t,std::vector<SlotMod>>&){}
    void ApplyOperations(const std::vector<Op>&,uint16_t,uint32_t){}
    void ApplyWorkshopChanges(const std::unordered_map<uint16_t,PacketB3Builder::WeaponConfig>&){}
    bool Rebuild(const char* b,const char* e){ SaveBin(b);BuildPacketBody();SaveEncrypted(e);return ready; }
    bool Init(const char*,const char*,const char*,const char*,const char*,const char* = "cache"){ return ready; }
};