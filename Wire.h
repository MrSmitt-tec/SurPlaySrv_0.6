#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <cstring>

struct W {
    std::vector<uint8_t> b;
    W& u8 (uint8_t v){ b.push_back(v); return *this; }
    W& u16(uint16_t v){ b.push_back(v&0xFF); b.push_back((v>>8)&0xFF); return *this; }
    W& u32(uint32_t v){ for(int i=0;i<4;i++) b.push_back((v>>(8*i))&0xFF); return *this; }
    W& u64(uint64_t v){ for(int i=0;i<8;i++) b.push_back((v>>(8*i))&0xFF); return *this; }
    W& f32(float f){ uint8_t t[4]; memcpy(t,&f,4); b.insert(b.end(),t,t+4); return *this; }
    W& bytes(const void* p, size_t n){ auto q=(const uint8_t*)p; b.insert(b.end(),q,q+n); return *this; }
    W& zeros(size_t n){ b.insert(b.end(),n,0); return *this; }
    W& str(const std::string& s){ u8((uint8_t)s.size()); return bytes(s.data(),s.size()); }
    W& pair(uint16_t g, uint16_t r){ return u16(g).u16(r); }
    W& mod(uint32_t m){ return u16(m&0xFFFF).u16((m>>16)&0xFFFF); }  // (group, grade)
};

struct R {
    const uint8_t* p; int n, i = 0;
    R(const uint8_t* buf, int len): p(buf), n(len) {}
    bool ok(int k) const { return i + k <= n; }
    uint8_t  u8 (){ return ok(1) ? p[i++] : 0; }
    uint16_t u16(){ if(!ok(2)){i=n;return 0;} uint16_t v=p[i]|(p[i+1]<<8); i+=2; return v; }
    uint32_t u32(){ if(!ok(4)){i=n;return 0;} uint32_t v=0; for(int k=0;k<4;k++) v|=(uint32_t)p[i+k]<<(8*k); i+=4; return v; }
    std::string str(){ uint32_t l=u8(); if(l==0xFF) l=u16(); if(!ok((int)l)){i=n;return {};}
                       std::string s((const char*)p+i,l); i+=l; return s; }
    int left() const { return n - i; }
};