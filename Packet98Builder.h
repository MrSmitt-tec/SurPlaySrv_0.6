#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <cstring>

class Packet98Builder {
public:
    struct MatchMember {
        std::string player_name;
        uint64_t    account_id = 0;
        uint32_t    clan_id = 0;
        uint8_t     tokens_gold = 0;
        uint8_t     tokens_silver = 0;
        uint8_t     role = 0;
        bool        is_commander = false;
        bool        ready = false;
        bool        is_premium = false;
    };

    struct MatchParams {
        uint32_t    room_id = 1;
        uint32_t    clan_a = 0;
        uint32_t    clan_b = 0;
        std::string clan_a_name;
        std::string clan_b_name;
        std::string map_name = "shooting_range";
        uint8_t     custom_match_type = 1;
        uint8_t     map_id = 29;          // ← shooting_range
        uint8_t     game_mode_id = 29;    // ← training mode
        uint8_t     weather_id = 0;
        uint8_t     game_region_id = 0xFF;
        uint8_t     full_voice_chat = 0;
        uint8_t     ai_ignore_players = 1;
        uint8_t     ai_slots_team_a = 0;
        uint8_t     ai_slots_team_b = 5;
        uint8_t     player_slots_team_a = 1;
        uint8_t     player_slots_team_b = 0;
        uint8_t     tokens_allocated = 0;
        uint8_t     tokens_required = 0;
        uint32_t    token_cost_gold = 0;
        uint32_t    token_cost_silver = 0;
        uint8_t     min_ai_count = 0;
        uint8_t     max_ai_count = 10;
        uint8_t     min_player_count = 1;
        uint8_t     max_player_count = 10;
    };

    static void Push32(std::vector<uint8_t>& p, uint32_t v) {
        for (int i = 0; i < 4; i++) p.push_back((v >> (i*8)) & 0xFF);
    }
    static void Push64(std::vector<uint8_t>& p, uint64_t v) {
        for (int i = 0; i < 8; i++) p.push_back((v >> (i*8)) & 0xFF);
    }
    static void PushFixed(std::vector<uint8_t>& p, const std::string& s, size_t len) {
        for (size_t i = 0; i < len; i++)
            p.push_back(i < s.size() ? (uint8_t)s[i] : 0);
    }

        static std::vector<uint8_t> Build(const std::vector<MatchMember>& members, const MatchParams& mp) {
        std::vector<uint8_t> p;
        p.reserve(1024);

        // 1. count
        p.push_back((uint8_t)members.size());

        // 2. Участники (192 байта каждый)
        for (const auto& m : members) {
            PushFixed(p, m.player_name, 128);
            for (int i = 0; i < 32; i++) p.push_back(0);
            Push64(p, m.account_id);
            Push32(p, m.clan_id);
            p.push_back(0); p.push_back(0);
            p.push_back(0); p.push_back(0);
            Push32(p, m.clan_id);
            p.push_back(m.tokens_gold);
            p.push_back(m.tokens_silver);
            p.push_back(m.role);
            p.push_back(m.is_commander ? 1 : 0);
            p.push_back(m.ready ? 1 : 0);
            p.push_back(m.is_premium ? 1 : 0);
        }

        // 3. room_id, clan_a, clan_b
        Push32(p, mp.room_id);
        Push32(p, mp.clan_a);
        Push32(p, mp.clan_b);

        // 4. Имена (fixed)
        PushFixed(p, mp.clan_a_name, 100);
        PushFixed(p, mp.clan_b_name, 100);
        PushFixed(p, mp.map_name, 256);   // ← map_name здесь

        // 5. ← ИСПРАВЛЕНО: token_cost идёт СРАЗУ ПОСЛЕ map_name!
        Push32(p, mp.token_cost_gold);
        Push32(p, mp.token_cost_silver);

        // 6. 13 байт параметров (в правильном порядке)
        p.push_back(mp.custom_match_type);
        p.push_back(mp.map_id);
        p.push_back(mp.game_mode_id);
        p.push_back(mp.weather_id);
        p.push_back(mp.game_region_id);
        p.push_back(mp.full_voice_chat);
        p.push_back(mp.ai_ignore_players);
        p.push_back(mp.tokens_allocated);
        p.push_back(mp.tokens_required);
        p.push_back(mp.ai_slots_team_a);
        p.push_back(mp.ai_slots_team_b);
        p.push_back(mp.player_slots_team_a);
        p.push_back(mp.player_slots_team_b);

        // 7. Финальные 6 байт
        p.push_back(mp.min_ai_count);
        p.push_back(mp.max_ai_count);
        p.push_back(mp.min_player_count);
        p.push_back(mp.max_player_count);
        p.push_back(0);
        p.push_back(0);

        return p;
    }

    static std::vector<uint8_t> BuildShootingRange(uint64_t accountId, const std::string& playerName) {
        MatchMember player;
        player.player_name = playerName;
        player.account_id = accountId;
        player.clan_id = 0;
        player.is_commander = true;
        player.ready = true;

        MatchParams params;
        params.map_name = "shooting_range";
        params.game_mode_id = 29;  // перебирай от 0 до 50
        params.map_id = 29;        // перебирай от 0 до 50

        return Build({player}, params);
    }
};