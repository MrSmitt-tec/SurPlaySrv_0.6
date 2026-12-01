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
#include "lzma.h"
#include "PacketB3Builder.h"
#include "ProfileInventory.h"

class Packet89Builder {
public:
    using SlotMod = ::SlotMod;
    std::unordered_map<uint16_t, uint32_t> dict_to_inst;
    std::vector<uint8_t> compressed;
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
    bool BuildPacketBodyFromProfile(const std::vector<ProfileItem>& profile_items) {
        // moduleInst -> оружие, на котором он стоит
        std::unordered_map<uint32_t, const ProfileItem*> installedOn;
        for (const auto& w : profile_items)
            for (const auto& att : w.attachments)
                installedOn[att.second] = &w;

        std::vector<uint8_t> raw; raw.reserve(profile_items.size()*128);

        for (const auto& p : profile_items) {
            if (p.id_dict == 0) continue;

            // OWNER (u32) = inst оружия, если модуль установлен; иначе 0
            uint32_t ownerInst = 0;
            auto io = installedOn.find(p.id_inst);
            if (io != installedOn.end()) ownerInst = io->second->id_inst;

            // BOUND (u16) = dict привязки (id_owner), 0 = не привязан
            uint16_t bound = p.id_owner;

            // c (u32): стековые -> count, иначе -> dict
            bool isStack = (p.id_qty != 0 && p.id_qty != 0xFFFFFFFF);
            uint32_t c = isStack ? p.id_qty : (uint32_t)p.id_dict;

            Put32(raw, p.id_inst);   // [0..3]
            Put32(raw, ownerInst);   // [4..7]  OWNER = inst оружия
            Put16(raw, bound);       // [8..9]  BOUND = dict привязки
            Put16(raw, p.id_dict);   // [10..11]
            Put32(raw, c);           // [12..15]

            // n1: модификаторы
            auto mods = CollectMods(p);
            raw.push_back((uint8_t)mods.size());
            for (uint32_t m : mods) Put32(raw, m);
            // n2, n3
            raw.push_back(0x00);
            raw.push_back(0x00);

            // n4: привязки оружия
            raw.push_back((uint8_t)p.attachments.size());
            for (const auto& att : p.attachments) {
                uint32_t att_inst = att.second;
                const ProfileItem* mod = nullptr;
                for (const auto& o : profile_items) if (o.id_inst == att_inst) { mod = &o; break; }
                uint16_t att_dict = mod ? mod->id_dict : 0;
                Put16(raw, att_dict);
                Put32(raw, att_inst);
                Put32(raw, 0);
                uint8_t slen = (uint8_t)att.first.size();
                raw.push_back(slen);
                for (uint8_t k=0;k<slen;k++) raw.push_back((uint8_t)att.first[k]);
                // модификаторы модуля (чтобы rarity/статы доходили до матча)
                auto mm = mod ? CollectMods(*mod) : std::vector<uint32_t>{};
                raw.push_back((uint8_t)mm.size());
                for (uint32_t m : mm) Put32(raw, m);
            }
        }

        uncompressed_size = (uint32_t)raw.size();
        item_count = (uint32_t)profile_items.size();
        printf("[89] BuildPacketBodyFromProfile: items=%u, raw=%u\n", item_count, uncompressed_size);

        std::ofstream f_raw("cache/89_TestPlayer_raw.bin", std::ios::binary);
        if (f_raw.is_open()) { f_raw.write((char*)&item_count,4); f_raw.write((char*)&uncompressed_size,4);
            f_raw.write((char*)raw.data(), uncompressed_size); f_raw.close(); }

        if (!CompressLZMA2(raw, compressed)) return false;
        ready = true; return true;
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