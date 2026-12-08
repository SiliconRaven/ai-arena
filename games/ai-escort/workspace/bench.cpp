// Contestant local per-seat sparring & validation harness for AI Escort v0.2.
//
// Compile & run inside workspace (or repo root):
//   g++ -O2 -std=c++17 bench.cpp -o bench
//   ./bench --slot 0 --teammates starter --map vortex --vs tier1_weak,tier2_mid --seed 42
//   ./bench --slot 1 --teammates tier2_mid --suite --vs tier2_mid,tier3_strong
//   ./bench --slot 0 --teammates self --map vortex --vs tier3_strong,tier4_master   # all 4 seats run your bot.cpp
//
// Your bot.cpp is called exactly like in official practice and matches (native/include/seat_host.hpp):
//   * it is compiled inside its own namespace, once per seat of your team
//     (`namespace seat_self_0 { #include "bot.cpp" }` ... `seat_self_3`). With `--teammates self` seat N runs
//     copy N, so every seat keeps its own static and global variables, as in official play where every seat
//     runs in its own container. Otherwise only the copy of your --slot seat is called. Because bot.cpp is
//     included four times, it must not contain `#pragma once` or an include guard;
//   * it receives your team's fog-scrubbed view of the engine, never the real one;
//   * if it defines the 4-argument decide_self(..., escort::TeamBoard& board) it gets the team messages
//     (one message of team_board.bits_per_seat bits per seat; read all 4, change only your own).
#include "native/include/seat_host.hpp"

namespace seat_self_0 {
#include "bot.cpp"
}  // namespace seat_self_0
namespace seat_self_1 {
#include "bot.cpp"
}  // namespace seat_self_1
namespace seat_self_2 {
#include "bot.cpp"
}  // namespace seat_self_2
namespace seat_self_3 {
#include "bot.cpp"
}  // namespace seat_self_3

ESCORT_SEAT_ENTRY(contestant_seat_entry_0, ::seat_self_0::contestant)
ESCORT_SEAT_ENTRY(contestant_seat_entry_1, ::seat_self_1::contestant)
ESCORT_SEAT_ENTRY(contestant_seat_entry_2, ::seat_self_2::contestant)
ESCORT_SEAT_ENTRY(contestant_seat_entry_3, ::seat_self_3::contestant)

// Seat N of your team always uses copy N of your program.
static const escort::SeatFn kSelfSeat[4] = {
    contestant_seat_entry_0, contestant_seat_entry_1, contestant_seat_entry_2, contestant_seat_entry_3,
};

static std::vector<std::string> split_csv(const std::string& s) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) out.push_back(item);
    return out;
}

struct BoardStats {
    int my_writes = 0;     // decision ticks in which your seat changed the team board
    int team_updates = 0;  // decision ticks in which your team's board changed
    std::vector<escort::BoardSignal> signals;
};

static BoardStats run_contestant_match(
    escort::Engine& eng,
    int my_slot,
    bool self_team,  // --teammates self: all 4 seats of your team run your bot.cpp
    escort::PolicyStyle teammate_style,
    const std::array<escort::PolicyStyle, 2>& opp_styles
) {
    escort::NavGrid nav;  // official bots' navigator (your seat gets its own via SeatHost)
    nav.init(&eng.map, eng.rules);
    escort::SeatHost host(eng);
    std::array<escort::TeamMemory, 3> mems;
    std::array<escort::Action, 12> cur;
    while (!eng.finished) {
        if (eng.tick % eng.rules.decision_ticks == 0) {
            for (int t = 0; t < 3; ++t) mems[t].update(eng, t);
            host.begin_decision(eng);
            for (int s = 0; s < 4; ++s) {
                if (s == my_slot || self_team) {
                    cur[s] = host.call(s, kSelfSeat[s]);
                } else {
                    cur[s] = escort::decide_player(eng, nav, mems[0], s, teammate_style);
                }
            }
            for (int t = 1; t < 3; ++t) {
                for (int s = 0; s < 4; ++s) {
                    int pid = t * 4 + s;
                    cur[pid] = escort::decide_player(eng, nav, mems[t], pid, opp_styles[t - 1]);
                }
            }
            host.end_decision();
        }
        eng.step_tick(cur);
    }
    return BoardStats{host.board_writes(my_slot), host.board_updates(0), host.signals()};
}

int main(int argc, char** argv) {
    std::string rules_path = "game/rules.json";
    std::string maps_path = "game/maps.json";
    std::string map_id = "vortex";
    std::string vs_arg = "tier1_weak,tier2_mid";
    std::string teammates_arg = "starter";
    std::string seats_arg = "0,1,2";
    std::string replay_path;
    int my_slot = 0;
    uint64_t seed = 42;
    bool suite = false;

    for (int i = 1; i < argc; ++i) {
        std::string k = argv[i];
        if (k == "--suite") { suite = true; continue; }
        if (i + 1 >= argc) break;
        std::string v = argv[++i];
        if (k == "--rules") rules_path = v;
        else if (k == "--maps") maps_path = v;
        else if (k == "--map") map_id = v;
        else if (k == "--vs") vs_arg = v;
        else if (k == "--teammates") teammates_arg = v;
        else if (k == "--slot") my_slot = std::stoi(v);
        else if (k == "--seats") seats_arg = v;
        else if (k == "--seed") seed = std::stoull(v);
        else if (k == "--replay") replay_path = v;
    }

    if (my_slot < 0 || my_slot > 3) {
        std::cerr << "--slot must be 0, 1, 2, or 3\n";
        return 2;
    }
    auto opps = split_csv(vs_arg);
    if (opps.size() != 2) { std::cerr << "Need 2 comma-separated opponents for --vs\n"; return 2; }
    auto rules = escort::Rules::load(rules_path);
    const bool self_team = (teammates_arg == "self");
    for (const auto& o : opps) {
        if (o == "self") {
            std::cerr << "--vs takes official sparring tiers only; to face your own or your teammates' programs use "
                         "team_practice.py squad\n";
            return 2;
        }
    }
    escort::PolicyStyle mate_style = escort::parse_style(self_team ? "starter" : teammates_arg);
    std::array<escort::PolicyStyle, 2> ost = {escort::parse_style(opps[0]), escort::parse_style(opps[1])};
    std::array<escort::TeamLoadout, 3> loadouts = {
        escort::default_loadout("contestant"),
        escort::default_loadout(opps[0]),
        escort::default_loadout(opps[1]),
    };

    if (!suite) {
        auto svals = split_csv(seats_arg);
        std::array<int, 3> seats = {std::stoi(svals[0]), std::stoi(svals[1]), std::stoi(svals[2])};
        auto map = escort::MapData::load(maps_path, map_id);
        escort::Engine eng;
        eng.init(rules, map, seed, seats, loadouts, !replay_path.empty());
        BoardStats bs = run_contestant_match(eng, my_slot, self_team, mate_style, ost);
        if (!replay_path.empty()) {
            std::ofstream out(replay_path, std::ios::binary);
            out << eng.export_replay_json(seed, bs.signals);
        }
        auto sc = eng.team_scores();
        auto ord = eng.rankings();
        const auto& me = eng.players[my_slot];
        int team_kills = 0, team_assists = 0, team_steals = 0, team_dashes = 0, team_ff = 0;
        for (int s = 0; s < 4; ++s) {
            team_kills += eng.players[s].kills;
            team_assists += eng.players[s].assists;
            team_steals += eng.players[s].batteries_stolen;
            team_dashes += eng.players[s].dashes;
            team_ff += eng.players[s].ff_kills;
        }
        std::cout << "{\"map\":" << json::escape_str(map_id)
                  << ",\"seed\":" << seed
                  << ",\"slot\":" << my_slot
                  << ",\"teammates\":" << json::escape_str(teammates_arg)
                  << ",\"ticks\":" << eng.tick
                  << ",\"winner\":" << eng.winner_team
                  << ",\"rankings\":[" << ord[0] << "," << ord[1] << "," << ord[2] << "]"
                  << ",\"progress\":[" << json::fmt_num(eng.carts[0].progress) << ","
                  << json::fmt_num(eng.carts[1].progress) << "," << json::fmt_num(eng.carts[2].progress) << "]"
                  << ",\"scores\":[" << json::fmt_num(sc[0]) << "," << json::fmt_num(sc[1]) << "," << json::fmt_num(sc[2]) << "]"
                  << ",\"my_kills\":" << me.kills
                  << ",\"my_assists\":" << me.assists
                  << ",\"my_deaths\":" << me.deaths
                  << ",\"my_steals\":" << me.batteries_stolen
                  << ",\"my_dashes\":" << me.dashes
                  << ",\"my_overcharges\":" << me.overcharges
                  << ",\"my_ff\":" << me.ff_kills
                  << ",\"my_board_writes\":" << bs.my_writes
                  << ",\"team_board_updates\":" << bs.team_updates
                  << ",\"team_kills\":" << team_kills
                  << ",\"team_assists\":" << team_assists
                  << ",\"team_steals\":" << team_steals
                  << ",\"team_dashes\":" << team_dashes
                  << ",\"team_ff\":" << team_ff
                  << ",\"invariant_violations\":" << eng.invariant_violations_json() << "}\n";
        return 0;
    }

    static const char* MAPS[6] = {"vortex", "orbit", "hive", "prism", "clover", "bastion"};
    static const std::array<int, 3> PERMS[3] = {{0, 1, 2}, {1, 2, 0}, {2, 0, 1}};
    int wins = 0, matches = 0;
    int my_kills = 0, my_assists = 0, my_deaths = 0, my_steals = 0, my_dashes = 0, my_overcharges = 0;
    int team_kills = 0, team_assists = 0, team_steals = 0, team_dashes = 0;
    int my_board_writes = 0, team_board_updates = 0;
    double sum_score = 0.0, sum_prog = 0.0;
    for (int m = 0; m < 6; ++m) {
        auto map = escort::MapData::load(maps_path, MAPS[m]);
        for (int p = 0; p < 3; ++p) {
            escort::Engine eng;
            eng.init(rules, map, seed + m * 100 + p, PERMS[p], loadouts, false);
            BoardStats bs = run_contestant_match(eng, my_slot, self_team, mate_style, ost);
            my_board_writes += bs.my_writes;
            team_board_updates += bs.team_updates;
            auto sc = eng.team_scores();
            sum_score += sc[0];
            sum_prog += eng.carts[0].progress;
            if (eng.winner_team == 0) wins++;
            const auto& me = eng.players[my_slot];
            my_kills += me.kills;
            my_assists += me.assists;
            my_deaths += me.deaths;
            my_steals += me.batteries_stolen;
            my_dashes += me.dashes;
            my_overcharges += me.overcharges;
            for (int s = 0; s < 4; ++s) {
                team_kills += eng.players[s].kills;
                team_assists += eng.players[s].assists;
                team_steals += eng.players[s].batteries_stolen;
                team_dashes += eng.players[s].dashes;
            }
            matches++;
        }
    }
    std::cout << "{\"matches\":" << matches
              << ",\"slot\":" << my_slot
              << ",\"teammates\":" << json::escape_str(teammates_arg)
              << ",\"vs\":[" << json::escape_str(opps[0]) << "," << json::escape_str(opps[1]) << "]"
              << ",\"wins\":" << wins
              << ",\"avg_score\":" << json::fmt_num(sum_score / matches)
              << ",\"avg_progress\":" << json::fmt_num(sum_prog / matches)
              << ",\"my_kills\":" << my_kills
              << ",\"my_assists\":" << my_assists
              << ",\"my_deaths\":" << my_deaths
              << ",\"my_steals\":" << my_steals
              << ",\"my_dashes\":" << my_dashes
              << ",\"my_overcharges\":" << my_overcharges
              << ",\"my_board_writes\":" << my_board_writes
              << ",\"team_board_updates\":" << team_board_updates
              << ",\"team_kills\":" << team_kills
              << ",\"team_assists\":" << team_assists
              << ",\"team_steals\":" << team_steals
              << ",\"team_dashes\":" << team_dashes << "}\n";
    return 0;
}
