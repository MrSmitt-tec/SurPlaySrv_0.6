#pragma once
#include <vector>
#include <string>
#include <unordered_map>
#include <fstream>
#include <sstream>
#include <random>
#include <cstdint>
#include <cstdio>

namespace modgen {

struct Entry { uint32_t group; uint8_t grade, type; float weight; };
static std::vector<Entry> g_entries;
static std::unordered_map<uint16_t, std::vector<uint8_t>> g_mask;

static std::vector<std::string> Sp(const std::string& s, char sep){
    std::vector<std::string> v; std::string c;
    for(char ch:s){ if(ch==sep){v.push_back(c);c.clear();} else if(ch!='\r') c+=ch; }
    v.push_back(c); return v;
}

static void Load(const char* modPath, const char* maskPath){
    { std::ifstream f(modPath);
      if(f.is_open()){ std::string l; std::getline(f,l);
        while(std::getline(f,l)){
            auto c=Sp(l,';'); if(c.size()<4) continue;
            Entry e;
            e.group =(uint32_t)strtoul(c[0].c_str(),0,10);
            e.grade =(uint8_t)strtoul(c[1].c_str(),0,10);
            e.type  =(uint8_t)strtoul(c[2].c_str(),0,10);
            e.weight=(float)atof(c[3].c_str());
            if(e.group && e.weight>0) g_entries.push_back(e);
        }
      }
    }
    { std::ifstream f(maskPath);
      if(f.is_open()){ std::string l; std::getline(f,l);
        while(std::getline(f,l)){
            auto c=Sp(l,';'); if(c.size()<3) continue;
            uint16_t d=(uint16_t)strtoul(c[0].c_str(),0,10);
            if(!d) continue;
            std::vector<uint8_t> m;
            if(!c[2].empty()) for(auto& x : Sp(c[2],',')) m.push_back((uint8_t)atoi(x.c_str()));
            g_mask[d]=m;
        }
      }
    }
    printf("[MODGEN] entries=%zu masks=%zu\n", g_entries.size(), g_mask.size());
}

// N случайных модификаторов, id = (grade<<16)|group
static std::vector<uint32_t> Roll(uint16_t dict, int count){
    static std::mt19937 rng((unsigned)std::random_device{}());
    std::vector<uint8_t>* m = nullptr;
    auto it = g_mask.find(dict);
    if(it != g_mask.end() && !it->second.empty()) m = &it->second;

    std::vector<const Entry*> pool;
    for(const auto& e : g_entries){
        if(m){
            if(e.type >= m->size() || !(*m)[e.type]) continue;
        }
        pool.push_back(&e);
    }
    std::vector<uint32_t> out;
    if(pool.empty()) return out;

    std::vector<uint32_t> used;
    for(int n=0; n<count && !pool.empty(); ++n){
        float total=0; for(auto* e:pool) total+=e->weight;
        if(total<=0) break;
        std::uniform_real_distribution<float> d(0,total);
        float pick=d(rng); const Entry* sel=nullptr;
        for(auto* e:pool){ pick-=e->weight; if(pick<=0){ sel=e; break; } }
        if(!sel) sel=pool.back();
        uint32_t id=((uint32_t)sel->grade<<16)|sel->group;
        bool dup=false; for(auto u:used) if((u&0xFFFF)==sel->group) dup=true;
        if(!dup){ out.push_back(id); used.push_back(id); }
        pool.erase(std::remove_if(pool.begin(),pool.end(),
            [&](const Entry* e){ return e->group==sel->group; }), pool.end());
    }
    return out;
}

} // namespace modgen