// Trusted referee for isolated matches. No contestant code is linked into this process.
#include "include/seat_host.hpp"
#include "include/seat_wire.hpp"

static std::vector<std::string> split_csv(const std::string& s) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) out.push_back(item);
    return out;
}

static escort::Action remote_action(const escort::Engine& view, const escort::NavGrid&, int pid,
                                    escort::TeamBoard& board) {
    std::cout << "Q " << pid << ' ' << escort::wire::request(view, pid, board.messages()) << '\n' << std::flush;
    escort::Action action{};
    try {
        std::array<char, 1026> line{};
        if (!std::cin.getline(line.data(), line.size()) || std::cin.eof())
            throw std::runtime_error("missing or oversized seat response");
        // gcount includes the newline. Preserve all payload bytes for wire validation.
        std::string reply(line.data(), static_cast<size_t>(std::cin.gcount() - 1));
        uint32_t message = 0;
        escort::wire::read_response(reply, view.rules, action, message);
        if (!board.set(message)) throw std::runtime_error("invalid team board message");
    } catch (const std::exception&) {
        std::cout << "E " << pid << " invalid_response\n" << std::flush;
        throw;
    }
    return action;
}

static int run(int argc, char** argv) {
    std::string map_id = "vortex", seats_arg = "0,1,2", replay_path;
    std::string progs_arg, styles_arg, names_arg = "Red,Blue,Green";
    uint64_t seed = 42;
    for (int i = 1; i + 1 < argc; i += 2) {
        std::string k = argv[i], v = argv[i + 1];
        if (k == "--map") map_id = v;
        else if (k == "--seats") seats_arg = v;
        else if (k == "--seed") seed = std::stoull(v);
        else if (k == "--replay") replay_path = v;
        else if (k == "--progs") progs_arg = v;
        else if (k == "--styles") styles_arg = v;
        else if (k == "--names") names_arg = v;
    }
    auto p_toks = split_csv(progs_arg);
    auto s_toks = split_csv(styles_arg);
    auto n_toks = split_csv(names_arg);
    auto sv = split_csv(seats_arg);
    if (p_toks.size() != 12 || s_toks.size() != 12 || sv.size() != 3 || n_toks.size() != 3) return 2;
    std::array<int, 12> prog_ids;
    std::array<escort::PolicyStyle, 12> styles;
    for (int i = 0; i < 12; ++i) {
        if (p_toks[i] != "0" && p_toks[i] != "-1") throw std::invalid_argument("invalid seat selector");
        prog_ids[i] = std::stoi(p_toks[i]);
        styles[i] = escort::parse_style(s_toks[i]);
    }
    std::array<int, 3> seats = {std::stoi(sv[0]), std::stoi(sv[1]), std::stoi(sv[2])};
    const std::array<int, 3> all_seats{0, 1, 2};
    if (!std::is_permutation(seats.begin(), seats.end(), all_seats.begin())) throw std::invalid_argument("invalid spawn seats");
    std::array<escort::TeamLoadout, 3> loadouts;
    for (int t = 0; t < 3; ++t) loadouts[t] = escort::default_loadout(n_toks[t]);

    auto rules = escort::Rules::load("game/rules.json");
    auto map = escort::MapData::load("game/maps.json", map_id);
    escort::Engine eng;
    eng.init(rules, map, seed, seats, loadouts, !replay_path.empty());
    escort::NavGrid nav; nav.init(&eng.map, eng.rules);  // official bots only; seat programs get per-team navigators
    escort::SeatHost host(eng);
    std::array<escort::TeamMemory, 3> mems;
    std::array<escort::Action, 12> cur;
    while (!eng.finished) {
        if (eng.tick % eng.rules.decision_ticks == 0) {
            for (int t = 0; t < 3; ++t) mems[t].update(eng, t);
            host.begin_decision(eng);
            for (int pid = 0; pid < 12; ++pid) {
                cur[pid] = (prog_ids[pid] >= 0)
                    ? host.call(pid, remote_action)
                    : escort::decide_player(eng, nav, mems[pid / 4], pid, styles[pid]);
            }
            host.end_decision();
        }
        eng.step_tick(cur);
    }
    if (!replay_path.empty()) {
        std::ofstream out(replay_path, std::ios::binary);
        out << eng.export_replay_json(seed, host.signals());
        out.close();
        if (!out) throw std::runtime_error("failed to write match replay");
    }
    auto sc = eng.team_scores();
    auto ord = eng.rankings();
    auto pl = eng.places();
    int total_kills = 0, total_assists = 0, total_ff = 0, total_steals = 0;
    for (const auto& p : eng.players) {
        total_kills += p.kills;
        total_assists += p.assists;
        total_ff += p.ff_kills;
        total_steals += p.batteries_stolen;
    }
    std::cout << "R {\"map\":" << json::escape_str(map_id)
              << ",\"seed\":" << seed
              << ",\"ticks\":" << eng.tick
              << ",\"winner\":" << eng.winner_team
              << ",\"rankings\":[" << ord[0] << "," << ord[1] << "," << ord[2] << "]"
              << ",\"places\":[" << pl[0] << "," << pl[1] << "," << pl[2] << "]"
              << ",\"progress\":[" << json::fmt_num(eng.carts[0].progress) << ","
              << json::fmt_num(eng.carts[1].progress) << "," << json::fmt_num(eng.carts[2].progress) << "]"
              << ",\"scores\":[" << json::fmt_num(sc[0]) << "," << json::fmt_num(sc[1]) << "," << json::fmt_num(sc[2]) << "]"
              << ",\"kills\":" << total_kills
              << ",\"assists\":" << total_assists
              << ",\"ff_kills\":" << total_ff
              << ",\"steals\":" << total_steals
              << ",\"board_updates\":[" << host.board_updates(0) << "," << host.board_updates(1) << "," << host.board_updates(2) << "]"
              << ",\"player_stats\":[";
    for (int i = 0; i < 12; ++i) {
        if (i) std::cout << ',';
        const auto& p = eng.players[i];
        std::cout << "{\"id\":" << i << ",\"team\":" << p.team << ",\"slot\":" << p.slot
                  << ",\"kills\":" << p.kills << ",\"assists\":" << p.assists
                  << ",\"deaths\":" << p.deaths << ",\"suicides\":" << p.suicides
                  << ",\"ff_kills\":" << p.ff_kills << ",\"ff_paras\":" << p.ff_paras
                  << ",\"dp_kills\":" << p.dp_kills << ",\"overcharges\":" << p.overcharges
                  << ",\"dashes\":" << p.dashes << ",\"dmg\":" << json::fmt_num(p.dmg_dealt)
                  << ",\"steals\":" << p.batteries_stolen << ",\"board_writes\":" << host.board_writes(i) << "}";
    }
    std::cout << "],\"invariant_violations\":" << eng.invariant_violations_json() << "}\n";
    return 0;
}

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& ex) {
        std::cerr << "referee: " << ex.what() << '\n';
        return 2;
    }
}
