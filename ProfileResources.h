#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include "ProfileJson.h"

class ProfileResources {
public:
    enum { SILVER=0, GOLD=1, UNK2=2, PARTS=3, UNK4=4, UNK5=5, TOKENS=6, COUNT=7 };
private:
    std::string path;
    uint32_t v[COUNT];
public:
    explicit ProfileResources(const std::string& player){
        path = "base/accounts/" + player + "/" + player + "_profile_resources.json";
        for(int i=0;i<COUNT;i++) v[i]=0;
        v[SILVER]=250000; 
        v[GOLD]=5000; 
        v[PARTS]=1000; 
        v[TOKENS]=500;
    }
    uint32_t get(int i) const { return (i>=0&&i<COUNT)?v[i]:0; }
    void add(int i, uint32_t x){ if(i>=0&&i<COUNT) v[i]+=x; }
    bool spend(int i, uint32_t x){
        if(i<0||i>=COUNT||v[i]<x) return false;
        v[i]-=x; return true;
    }
    bool Load(){
        std::ifstream f(path, std::ios::binary);
        if(!f.is_open()){ printf("[RES] no %s -> defaults\n", path.c_str()); return false; }
        std::stringstream ss; ss<<f.rdbuf(); std::string t=ss.str();
        if(t.size()>=3 && (unsigned char)t[0]==0xEF) t=t.substr(3);
        pjson::Parser p(t); auto r=p.parse();
        if(!p.good()||r.t!=pjson::Val::OBJ){ printf("[RES] bad json\n"); return false; }
        v[SILVER]=r.u("silver",v[SILVER]); v[GOLD]=r.u("gold",v[GOLD]);
        v[UNK2]=r.u("unknown2",0);         v[PARTS]=r.u("parts",v[PARTS]);
        v[UNK4]=r.u("unknown4",0);         v[UNK5]=r.u("unknown5",0);
        v[TOKENS]=r.u("tokens",v[TOKENS]);
        printf("[RES] silver=%u gold=%u parts=%u tokens=%u\n",v[SILVER],v[GOLD],v[PARTS],v[TOKENS]);
        return true;
    }
    bool Save() const {
        std::ofstream f(path, std::ios::binary|std::ios::trunc);
        if(!f.is_open()){ printf("[RES] cannot write %s\n", path.c_str()); return false; }
        f << "{\n  \"silver\": "   << v[SILVER]
          << ",\n  \"gold\": "     << v[GOLD]
          << ",\n  \"unknown2\": " << v[UNK2]
          << ",\n  \"parts\": "    << v[PARTS]
          << ",\n  \"unknown4\": " << v[UNK4]
          << ",\n  \"unknown5\": " << v[UNK5]
          << ",\n  \"tokens\": "   << v[TOKENS] << "\n}\n";
        return true;
    }
    std::vector<uint8_t> Body8B() const {
        std::vector<uint8_t> p;
        for(int i=0;i<COUNT;i++)
            for(int k=0;k<4;k++) p.push_back((v[i]>>(8*k))&0xFF);
        return p;
    }
};