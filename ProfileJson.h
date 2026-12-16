#pragma once
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <utility>

namespace pjson {

// ---------------- минимальный JSON ----------------
struct Val {
    enum T { NUL, BOOL, NUM, STR, ARR, OBJ } t = NUL;
    double num = 0; bool b = false;
    std::string str;
    std::vector<Val> arr;
    std::vector<std::pair<std::string, Val>> obj;

    const Val* find(const char* k) const {
        for (const auto& kv : obj) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    uint32_t u(const char* k, uint32_t def = 0) const {
        const Val* p = find(k);
        return (p && p->t == NUM) ? (uint32_t)p->num : def;
    }
};

class Parser {
    const std::string& s; size_t i = 0; bool ok = true;
    void ws(){ while(i<s.size() && (s[i]==' '||s[i]=='\t'||s[i]=='\r'||s[i]=='\n')) i++; }
    bool eat(char c){ ws(); if(i<s.size() && s[i]==c){ i++; return true; } return false; }
    std::string jstr(){
        std::string r;
        if(!eat('"')){ ok=false; return r; }
        while(i<s.size()){
            char c=s[i++];
            if(c=='"') return r;
            if(c=='\\' && i<s.size()){
                char e=s[i++];
                switch(e){
                    case 'n': r+='\n'; break; case 'r': r+='\r'; break;
                    case 't': r+='\t'; break; case 'b': r+='\b'; break;
                    case 'f': r+='\f'; break;
                    case 'u': {
                        if(i+4<=s.size()){
                            unsigned v=(unsigned)strtoul(s.substr(i,4).c_str(),0,16); i+=4;
                            if(v<128) r+=(char)v;
                        }
                        break;
                    }
                    default: r+=e;
                }
            } else r+=c;
        }
        ok=false; return r;
    }
public:
    explicit Parser(const std::string& src):s(src){}
    bool good() const { return ok; }
    Val parse(){
        ws();
        if(i>=s.size()){ ok=false; return Val(); }
        char c=s[i];
        if(c=='{'){
            Val v; v.t=Val::OBJ; i++;
            if(eat('}')) return v;
            while(ok){
                std::string k=jstr();
                if(!eat(':')){ ok=false; break; }
                v.obj.push_back(std::make_pair(k, parse()));
                if(eat('}')) break;
                if(!eat(',')){ ok=false; break; }
            }
            return v;
        }
        if(c=='['){
            Val v; v.t=Val::ARR; i++;
            if(eat(']')) return v;
            while(ok){
                v.arr.push_back(parse());
                if(eat(']')) break;
                if(!eat(',')){ ok=false; break; }
            }
            return v;
        }
        if(c=='"'){ Val v; v.t=Val::STR; v.str=jstr(); return v; }
        if(c=='t'){ Val v; v.t=Val::BOOL; v.b=true;  i+=4; return v; }
        if(c=='f'){ Val v; v.t=Val::BOOL; v.b=false; i+=5; return v; }
        if(c=='n'){ Val v; v.t=Val::NUL;  i+=4; return v; }
        {
            size_t st=i;
            while(i<s.size() && (isdigit((unsigned char)s[i])||s[i]=='-'||s[i]=='+'||s[i]=='.'||s[i]=='e'||s[i]=='E')) i++;
            Val v;
            if(i==st){ ok=false; return v; }
            v.t=Val::NUM; v.num=strtod(s.substr(st,i-st).c_str(),0);
            return v;
        }
    }
};

inline std::string Esc(const std::string& s){
    std::string r;
    for(unsigned char c : s){
        if(c=='"'||c=='\\'){ r+='\\'; r+=(char)c; }
        else if(c=='\n') r+="\\n";
        else if(c=='\r') r+="\\r";
        else if(c=='\t') r+="\\t";
        else if(c<32){ char b[8]; sprintf(b,"\\u%04x",c); r+=b; }
        else r+=(char)c;
    }
    return r;
}

// ---------------- Load (шаблон: тип предмета не нужен заранее) ----------------
template<class Item>
inline bool Load(const std::string& path, std::vector<Item>& out, uint32_t& item_index)
{
    std::ifstream f(path, std::ios::binary);
    if(!f.is_open()) return false;
    std::stringstream ss; ss << f.rdbuf();
    std::string txt = ss.str();
    if(txt.size()>=3 && (unsigned char)txt[0]==0xEF && (unsigned char)txt[1]==0xBB && (unsigned char)txt[2]==0xBF)
        txt = txt.substr(3);

    Parser p(txt);
    Val root = p.parse();
    if(!p.good() || root.t != Val::OBJ){ printf("[PROFILE] JSON parse error: %s\n", path.c_str()); return false; }

    const Val* arr = root.find("items");
    if(!arr || arr->t != Val::ARR){ printf("[PROFILE] JSON: no items array\n"); return false; }

    out.clear();
    uint32_t maxInst = 0;
    for(const Val& e : arr->arr){
        if(e.t != Val::OBJ) continue;
        Item it;
        it.id_inst      = e.u("inst");
        it.id_qty       = e.u("qty", 0xFFFFFFFF);
        it.id_owner     = (uint16_t)e.u("owner");
        it.id_dict      = (uint16_t)e.u("dict");
        it.id_camodict  = (uint16_t)e.u("camo", it.id_dict);
        it.unk_14       = (uint8_t)e.u("unk14");
        it.unk_15       = (uint8_t)e.u("unk15");
        it.id_rar       = e.u("rar");
        it.id_mod_1     = e.u("mod1");
        it.id_mod_2     = e.u("mod2");
        it.id_mod_3     = e.u("mod3");
        it.unk_3        = (uint8_t)e.u("unk3");
        it.unk_4        = (uint8_t)e.u("unk4");
        it.unk_5        = (uint8_t)e.u("unk5");
        it.modifier_count = (uint8_t)((it.id_mod_1?1:0)+(it.id_mod_2?1:0)+(it.id_mod_3?1:0));

        const Val* at = e.find("attachments");
        if(at && at->t == Val::OBJ)
            for(const auto& kv : at->obj)
                if(kv.second.t == Val::NUM)
                    it.attachments[kv.first] = (uint32_t)kv.second.num;

        if(it.id_inst > maxInst) maxInst = it.id_inst;
        out.push_back(it);
    }

    item_index = root.u("item_index", 0);
    if(item_index == 0 && maxInst){
        // обратная формула к GenerateInstId(): block<<8 | offset
        uint32_t block  = (maxInst >> 8) & 0xFFFF;
        uint32_t offset = maxInst & 0xFF;
        if(block >= 0x27 && offset >= 0x10)
            item_index = (block - 0x27) * 240 + (offset - 0x10) + 1;
    }

    printf("[PROFILE] JSON loaded: %zu items, item_index=%u (%s)\n",
           out.size(), item_index, path.c_str());
    return true;
}

// ---------------- Save ----------------
template<class Item>
inline bool Save(const std::string& path, const std::vector<Item>& items, uint32_t item_index)
{
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if(!f.is_open()){ printf("[PROFILE] cannot write %s\n", path.c_str()); return false; }

    f << "{\n  \"item_index\": " << item_index << ",\n  \"items\": [\n";
    for(size_t i=0;i<items.size();++i){
        const Item& it = items[i];
        f << "    {\n";
        f << "      \"inst\": "  << it.id_inst     << ",\n";
        f << "      \"dict\": "  << it.id_dict     << ",\n";
        f << "      \"camo\": "  << it.id_camodict << ",\n";
        f << "      \"qty\": "   << it.id_qty      << ",\n";
        f << "      \"owner\": " << it.id_owner    << ",\n";
        f << "      \"rar\": "   << it.id_rar      << ",\n";
        f << "      \"mod1\": "  << it.id_mod_1    << ",\n";
        f << "      \"mod2\": "  << it.id_mod_2    << ",\n";
        f << "      \"mod3\": "  << it.id_mod_3    << ",\n";
        f << "      \"unk14\": " << (unsigned)it.unk_14
          << ", \"unk15\": " << (unsigned)it.unk_15
          << ", \"unk3\": "  << (unsigned)it.unk_3
          << ", \"unk4\": "  << (unsigned)it.unk_4
          << ", \"unk5\": "  << (unsigned)it.unk_5 << ",\n";

        std::vector<std::pair<std::string,uint32_t>> a;
        for(const auto& kv : it.attachments) a.push_back(std::make_pair(kv.first, kv.second));
        std::sort(a.begin(), a.end());
        f << "      \"attachments\": {";
        for(size_t k=0;k<a.size();++k){
            if(k) f << ", ";
            f << "\"" << Esc(a[k].first) << "\": " << a[k].second;
        }
        f << "}\n    }";
        if(i+1<items.size()) f << ",";
        f << "\n";
    }
    f << "  ]\n}\n";
    printf("[PROFILE] JSON saved: %zu items -> %s\n", items.size(), path.c_str());
    return true;
}

} // namespace pjson