#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <sstream>
#include <cstdint>
#include <cstdio>

namespace wscsv {

inline std::vector<std::string> Split(const std::string& l, char sep){
    std::vector<std::string> v; std::string c;
    for(char ch : l){ if(ch==sep){ v.push_back(c); c.clear(); } else c.push_back(ch); }
    v.push_back(c); return v;
}

// name -> dict_id из items.csv (для weapon_defaults.csv)
inline std::unordered_map<std::string,uint16_t> LoadItemNames(const char* path){
    std::unordered_map<std::string,uint16_t> m;
    std::ifstream f(path); if(!f.is_open()) return m;
    std::string line; std::getline(f,line);
    auto hdr = Split(line,';');
    int iName=-1, iDict=-1;
    for(int i=0;i<(int)hdr.size();++i){
        if(hdr[i]=="name") iName=i;
        if(hdr[i]=="dict_id") iDict=i;
    }
    if(iName<0||iDict<0) return m;
    while(std::getline(f,line)){
        if(line.empty()) continue;
        auto c = Split(line,';');
        if((int)c.size()<=max(iName,iDict)) continue;
        uint16_t d = (uint16_t)strtoul(c[iDict].c_str(),0,10);
        if(d) m[c[iName]] = d;
    }
    printf("[WSCSV] item names: %zu\n", m.size());
    return m;
}

// weapon_slots.csv: weapon;dict_id;slot;accept_module;is_critical;locator
template<class CfgMap>
inline size_t LoadSlots(const char* path, CfgMap& configs){
    std::ifstream f(path);
    if(!f.is_open()){ printf("[WSCSV] no %s\n", path); return 0; }
    std::string line; std::getline(f,line);
    auto hdr = Split(line,';');
    int iDict=-1, iSlot=-1;
    for(int i=0;i<(int)hdr.size();++i){
        if(hdr[i]=="dict_id") iDict=i;
        if(hdr[i]=="slot")    iSlot=i;
    }
    if(iDict<0||iSlot<0){ printf("[WSCSV] bad header\n"); return 0; }

    size_t n=0;
    while(std::getline(f,line)){
        if(line.empty()) continue;
        auto c = Split(line,';');
        if((int)c.size()<=max(iDict,iSlot)) continue;
        uint16_t d = (uint16_t)strtoul(c[iDict].c_str(),0,10);
        if(!d || c[iSlot].empty()) continue;
        auto& cfg = configs[d];
        // не дублируем, если конфиг уже был из items_default_weapon.csv
        bool dup=false;
        for(const auto& s : cfg.slots) if(s==c[iSlot]){ dup=true; break; }
        if(!dup){ cfg.slots.push_back(c[iSlot]); ++n; }
    }
    printf("[WSCSV] weapon slots: %zu rows, weapons=%zu\n", n, configs.size());
    return n;
}

} // namespace wscsv