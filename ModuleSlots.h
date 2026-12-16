#pragma once
#include <string>
#include <vector>
#include <set>
#include <unordered_map>
#include <fstream>
#include <sstream>
#include <cstdint>

namespace mslots {
// moduleDict -> variant -> added slots
static std::unordered_map<uint16_t, std::unordered_map<std::string, std::set<std::string>>> g_adds;
// (moduleDict, slot) -> variant
static std::unordered_map<uint32_t, std::string> g_variant;
// weaponDict -> base slots (в порядке CSV)
static std::unordered_map<uint16_t, std::vector<std::string>> g_base;

static inline uint32_t VK(uint16_t m, const std::string& slot){
    return ((uint32_t)m << 16) ^ (uint32_t)std::hash<std::string>{}(slot);
}
static std::vector<std::string> Split(const std::string& l, char sep){
    std::vector<std::string> v; std::string c;
    for(char ch:l){ if(ch==sep){v.push_back(c);c.clear();} else c.push_back(ch); }
    v.push_back(c); return v;
}
static void Load(const std::string& dir){
    auto rd=[&](const char* fn, auto fnRow){
        std::ifstream f(dir+"/"+fn); if(!f.is_open()) return;
        std::string line; std::getline(f,line);
        auto hdr=Split(line,';');
        while(std::getline(f,line)){
            if(line.empty()) continue;
            auto c=Split(line,';');
            std::unordered_map<std::string,std::string> r;
            for(size_t i=0;i<hdr.size()&&i<c.size();i++) r[hdr[i]]=c[i];
            fnRow(r);
        }
    };
    rd("module_adds.csv",[&](auto& r){
        uint16_t d=(uint16_t)strtoul(r["dict_id"].c_str(),0,10);
        if(d) g_adds[d][r["variant"]].insert(r["added_slot"]);
    });
    rd("module_attach.csv",[&](auto& r){
        uint16_t d=(uint16_t)strtoul(r["dict_id"].c_str(),0,10);
        if(d) g_variant[VK(d,r["slot"])]=r["variant"];
    });
    rd("weapon_slots.csv",[&](auto& r){
        uint16_t d=(uint16_t)strtoul(r["dict_id"].c_str(),0,10);
        if(d) g_base[d].push_back(r["slot"]);
    });
    printf("[MSLOTS] base=%zu adds=%zu attach=%zu\n", g_base.size(), g_adds.size(), g_variant.size());
}

// полный набор слотов оружия с учётом установленных модулей (рекурсивно)
static std::set<std::string> Valid(uint16_t weaponDict,
                                   const std::vector<std::pair<std::string,uint16_t>>& installed)
{
    std::set<std::string> out;
    auto bi=g_base.find(weaponDict);
    if(bi!=g_base.end()) for(auto& s:bi->second) out.insert(s);
    bool changed=true;
    while(changed){
        changed=false;
        for(auto& pr:installed){
            auto ai=g_adds.find(pr.second);
            if(ai==g_adds.end()) continue;
            std::string var="attach_params";
            auto vi=g_variant.find(VK(pr.second,pr.first));
            if(vi!=g_variant.end()) var=vi->second;
            auto vi2=ai->second.find(var);
            if(vi2==ai->second.end()) vi2=ai->second.begin();
            for(auto& s:vi2->second)
                if(out.insert(s).second) changed=true;
        }
    }
    return out;
}
} // namespace mslots