#pragma once
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

class PlayerLobby {
public:
    uint8_t faction = 0;                       // 0 = не выбрана

    explicit PlayerLobby(std::string p = "base/accounts/profile_player_lobby.csv")
        : path(std::move(p)) {}

    void Load() {
        std::ifstream f(path);
        if (!f.is_open()) { printf("[LOBBY] %s not found -> faction=0\n", path.c_str()); return; }
        std::string line;
        if (!std::getline(f, line)) return;
        line = StripBom(line);
        sep = DetectSep(line);
        header = Split(line, sep);
        fracCol = -1;
        for (size_t i = 0; i < header.size(); ++i) {
            std::string h = Lower(Trim(header[i]));
            if (h == "fraction" || h == "faction") { fracCol = (int)i; break; }
        }
        rows.clear();
        while (std::getline(f, line)) {
            if (Trim(line).empty()) continue;
            rows.push_back(Split(line, sep));
        }
        if (fracCol >= 0 && !rows.empty() && fracCol < (int)rows[0].size())
            faction = (uint8_t)Num(Trim(rows[0][fracCol]));
        printf("[LOBBY] sep='%c' cols=%zu fracCol=%d faction=%d\n",
               sep, header.size(), fracCol, faction);
    }

    void SetFaction(uint8_t f) { faction = f; Save(); }

    void Save() {
        if (header.empty()) { header = {"fraction"}; sep = ';'; fracCol = 0; }
        if (fracCol < 0) { header.push_back("fraction"); fracCol = (int)header.size() - 1; }
        if (rows.empty()) rows.push_back({});
        auto& r = rows[0];
        if ((int)r.size() < (int)header.size()) r.resize(header.size(), "0");
        r[fracCol] = std::to_string((int)faction);

        std::ofstream o(path, std::ios::trunc);
        if (!o.is_open()) { printf("[LOBBY] cannot write %s\n", path.c_str()); return; }
        o << Join(header, sep) << "\n";
        for (auto& row : rows) o << Join(row, sep) << "\n";
        printf("[LOBBY] saved faction=%d -> %s\n", faction, path.c_str());
    }

private:
    std::string path;
    char sep = ';';
    std::vector<std::string> header;
    std::vector<std::vector<std::string>> rows;
    int fracCol = -1;

    static std::string Trim(const std::string& s) {
        size_t b = s.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) return "";
        size_t e = s.find_last_not_of(" \t\r\n");
        return s.substr(b, e - b + 1);
    }
    static std::string Lower(std::string s) {
        for (auto& c : s) c = (char)tolower((unsigned char)c);
        return s;
    }
    static std::string StripBom(const std::string& s) {
        if (s.size() >= 3 && (unsigned char)s[0]==0xEF &&
            (unsigned char)s[1]==0xBB && (unsigned char)s[2]==0xBF) return s.substr(3);
        return s;
    }
    static char DetectSep(const std::string& h) {
        if (h.find(';') != std::string::npos) return ';';
        if (h.find('\t') != std::string::npos) return '\t';
        return ',';
    }
    static std::vector<std::string> Split(const std::string& line, char sp) {
        std::vector<std::string> v; std::string cur;
        for (char c : line) { if (c == sp) { v.push_back(cur); cur.clear(); } else cur.push_back(c); }
        v.push_back(cur); return v;
    }
    static std::string Join(const std::vector<std::string>& v, char sp) {
        std::string s;
        for (size_t i = 0; i < v.size(); ++i) { if (i) s += sp; s += v[i]; }
        return s;
    }
    static unsigned long Num(const std::string& s) {
        if (s.empty() || s == "-") return 0;
        int base = (s.size() > 2 && s[0]=='0' && (s[1]=='x'||s[1]=='X')) ? 16 : 10;
        return strtoul(s.c_str(), nullptr, base);
    }
};