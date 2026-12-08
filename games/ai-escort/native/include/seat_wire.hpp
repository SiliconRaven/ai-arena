#pragma once
// Line protocol between the trusted referee and a single seat. Only a fog-scrubbed
// Engine may be encoded. Static rules and map geometry come from the same match kit.
#include "engine.hpp"

#include <charconv>
#include <limits>
#include <string_view>

namespace escort::wire {

namespace detail {

template<class Archive, class T> void visit(Archive& io, T& value);

// All scalar fields have an explicit text representation. No object padding,
// pointers, STL internals, or process-dependent layouts cross this boundary.
struct Writer {
    std::string line;

    template<class... Ts> void operator()(const Ts&... fields) { (visit(*this, fields), ...); }

    template<class T> void number(T n) {
        char buf[64];
        auto res = std::to_chars(buf, buf + sizeof(buf), n);
        if (res.ec != std::errc{}) throw std::runtime_error("cannot encode seat number");
        line.push_back(' ');
        line.append(buf, res.ptr);
    }

    void string(const std::string& value) {
        static constexpr char hex[] = "0123456789abcdef";
        line += " s";
        for (unsigned char c : value) {
            line.push_back(hex[c >> 4]);
            line.push_back(hex[c & 15]);
        }
    }

    template<class T> void sequence(const std::vector<T>& values) {
        number(values.size());
        for (const auto& item : values) visit(*this, item);
    }
};

struct Reader {
    std::string_view remaining;

    std::string_view token() {
        if (remaining.empty()) throw std::runtime_error("incomplete seat frame");
        auto end = remaining.find(' ');
        if (end == std::string_view::npos) end = remaining.size();
        auto result = remaining.substr(0, end);
        if (result.empty()) throw std::runtime_error("empty seat field");
        remaining.remove_prefix(end < remaining.size() ? end + 1 : end);
        return result;
    }

    template<class... Ts> void operator()(Ts&... fields) { (visit(*this, fields), ...); }

    template<class T> void number(T& n) {
        auto word = token();
        auto end = word.data() + word.size();
        auto res = std::from_chars(word.data(), end, n);
        if (res.ec != std::errc{} || res.ptr != end) throw std::runtime_error("invalid seat number");
    }

    void string(std::string& value) {
        auto word = token();
        if (word.front() != 's' || word.size() % 2 == 0) throw std::runtime_error("invalid seat string");
        auto nibble = [](char c) -> unsigned {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            throw std::runtime_error("invalid seat string byte");
        };
        value.clear();
        value.reserve(word.size() / 2);
        for (size_t i = 1; i < word.size(); i += 2)
            value.push_back(static_cast<char>(nibble(word[i]) * 16 + nibble(word[i + 1])));
    }

    template<class T> void sequence(std::vector<T>& values) {
        size_t count = 0;
        number(count);
        if (count > remaining.size()) throw std::runtime_error("invalid seat list length");
        values.resize(count);
        for (auto& item : values) visit(*this, item);
    }

    void finish() const {
        if (!remaining.empty()) throw std::runtime_error("unexpected seat fields");
    }
};

template<class T> struct is_vector : std::false_type {};
template<class T> struct is_vector<std::vector<T>> : std::true_type {};
template<class T> struct is_array : std::false_type {};
template<class T, size_t N> struct is_array<std::array<T, N>> : std::true_type {};

// A single field list per type drives both directions. Keep in step with the
// public team-view contract in engine.hpp; intentionally omit all private data.
template<class Archive, class T>
void visit(Archive& io, T& value) {
    using U = std::remove_const_t<T>;
    if constexpr (std::is_same_v<U, bool>) {
        if constexpr (std::is_same_v<Archive, Writer>) io.number(static_cast<int>(value));
        else {
            auto word = io.token();
            if (word != "0" && word != "1") throw std::runtime_error("invalid seat boolean");
            value = (word == "1");
        }
    } else if constexpr (std::is_enum_v<U>) {
        using Int = std::underlying_type_t<U>;
        if constexpr (std::is_same_v<Archive, Writer>) io.number(static_cast<Int>(value));
        else {
            Int n;
            io.number(n);
            value = static_cast<U>(n);
        }
    } else if constexpr (std::is_arithmetic_v<U>) {
        io.number(value);
    } else if constexpr (std::is_same_v<U, std::string>) {
        io.string(value);
    } else if constexpr (is_vector<U>::value) {
        io.sequence(value);
    } else if constexpr (is_array<U>::value) {
        for (auto& element : value) visit(io, element);
    } else if constexpr (std::is_same_v<U, Engine>) {
        io(value.fog_team, value.fog_visible, value.tick, value.finished, value.winner_team,
           value.seat_map, value.loadouts, value.supply_cycle, value.match_random, value.spawn_jit_f,
           value.spawn_jit_r, value.players, value.drones, value.carts,
           value.batteries, value.chargers, value.supplies, value.arrows, value.molotovs, value.fire_pools,
           value.grenades, value.afterimages, value.bursts, value.footprints, value.sounds, value.kill_feed,
           value.recent_hits);
    } else if constexpr (std::is_same_v<U, Player>) {
        io(value.id, value.team, value.slot, value.x, value.y, value.aim_x, value.aim_y, value.hp,
           value.stamina, value.exhausted, value.alive, value.respawn_cd, value.fire_cd, value.bow_charge,
           value.active_coating, value.coat_base, value.coat_bonus, value.coat_ammo, value.coat_max,
           value.coat_regen_cd, value.dash_ticks_left, value.dash_cd, value.stamina_regen_delay,
           value.dash_vx, value.dash_vy, value.dp_cd, value.dp_windup_left, value.dp_aim_x, value.dp_aim_y,
           value.melee_cd, value.melee_windup_left, value.stun_ticks, value.has_medkit, value.medkit_cd,
           value.molotov_ammo, value.molotov_regen_cd, value.grenade_ammo, value.carrying_battery, value.bat_debounce_cd,
           value.pull_target_cart, value.pull_target_charger, value.pull_ticks, value.fp_cd, value.sound_cd,
           value.carry_pulse_cd, value.kills, value.assists, value.deaths, value.suicides, value.ff_kills,
           value.ff_paras, value.overcharges, value.dashes, value.dp_kills, value.dmg_dealt, value.ff_dmg,
           value.batteries_stolen);
    } else if constexpr (std::is_same_v<U, Action>) {
        io(value.move_x, value.move_y, value.aim_x, value.aim_y, value.charge, value.cancel_charge, value.dash,
           value.coating,
           value.dragon_piercer, value.melee, value.use_medkit, value.throw_molotov, value.molotov_tx,
           value.molotov_ty, value.throw_grenade, value.grenade_tx, value.grenade_ty,
           value.pick_battery, value.put_battery, value.swap_battery, value.drop_battery, value.throw_battery, value.give_medkit_to,
           value.give_molotov_to, value.give_grenade_to, value.give_coating_to, value.give_coating_kind,
           value.drone_deploy, value.drone_mx, value.drone_my);
    } else if constexpr (std::is_same_v<U, Drone>) {
        io(value.team, value.active, value.x, value.y, value.hp, value.cd, value.wall_hover_ticks, value.sound_cd);
    } else if constexpr (std::is_same_v<U, Cart>) {
        io(value.team, value.map_slot, value.progress, value.x, value.y, value.battery_id, value.moving, value.start_delay);
    } else if constexpr (std::is_same_v<U, Battery>) {
        io(value.id, value.loc, value.owner_id, value.x, value.y, value.charge);
    } else if constexpr (std::is_same_v<U, Charger>) {
        io(value.id, value.x, value.y, value.battery_id, value.last_team, value.protect_ticks);
    } else if constexpr (std::is_same_v<U, SupplyPad>) {
        io(value.id, value.x, value.y, value.available, value.kind, value.seq_idx, value.respawn_cd);
    } else if constexpr (std::is_same_v<U, Arrow>) {
        io(value.id, value.owner, value.team, value.coating, value.is_dragon, value.level, value.sx, value.sy,
           value.x, value.y, value.vx, value.vy, value.damage, value.dist_left, value.hit_mask);
    } else if constexpr (std::is_same_v<U, MolotovFlight>) {
        io(value.id, value.owner, value.team, value.sx, value.sy, value.tx, value.ty, value.elapsed, value.total_ticks);
    } else if constexpr (std::is_same_v<U, FirePool>) {
        io(value.id, value.owner, value.team, value.x, value.y, value.radius, value.ttl, value.max_ttl);
    } else if constexpr (std::is_same_v<U, GrenadeFlight>) {
        io(value.id, value.owner, value.team, value.sx, value.sy, value.tx, value.ty, value.elapsed,
           value.flight_ticks, value.fuse_left);
    } else if constexpr (std::is_same_v<U, Afterimage>) {
        io(value.team, value.x, value.y, value.ttl);
    } else if constexpr (std::is_same_v<U, BurstFx>) {
        io(value.team, value.kind, value.x, value.y, value.radius, value.ttl);
    } else if constexpr (std::is_same_v<U, Footprint>) {
        io(value.team, value.x, value.y, value.carrying, value.ttl);
    } else if constexpr (std::is_same_v<U, SoundRipple>) {
        io(value.team, value.x, value.y, value.radius, value.kind, value.ttl);
    } else if constexpr (std::is_same_v<U, TeamLoadout>) {
        io(value.name);
    } else if constexpr (std::is_same_v<U, KillEvent>) {
        io(value.tick, value.victim, value.killer, value.assist, value.cause);
    } else if constexpr (std::is_same_v<U, Engine::HitEntry>) {
        io(value.tick, value.attacker, value.dmg, value.is_cc_or_blast);
    } else {
        static_assert(!std::is_same_v<T,T>, "missing seat protocol schema");
    }
}

}  // namespace detail

inline std::string request(const Engine& team_view, int pid, const std::array<uint32_t, 4>& messages) {
    if (pid < 0 || pid >= 12 || team_view.fog_team != pid / 4)
        throw std::runtime_error("refusing to send a view for the wrong team");
    detail::Writer frame{"Q1"};
    frame.line.reserve(8192);
    frame(pid, messages, team_view);
    return std::move(frame.line);
}

// The worker initializes rules/map once. Hidden state is never serialized.
inline int read_request(const std::string& line, Engine& team_view, std::array<uint32_t, 4>& messages) {
    detail::Reader frame{line};
    if (frame.token() != "Q1") throw std::runtime_error("invalid seat request version");
    int pid;
    frame(pid, messages, team_view);
    frame.finish();
    if (pid < 0 || pid >= 12 || team_view.fog_team != pid / 4)
        throw std::runtime_error("invalid seat request identity");
    team_view.rng.state = 0;
    team_view.next_ent_id = 0;
    return pid;
}

inline std::string response(const Action& action, uint32_t message) {
    detail::Writer frame{"A1"};
    frame(action, message);
    return std::move(frame.line);
}

// This is the untrusted direction. Only commit the action and message after
// validating the entire fixed-size reply, before they can reach the simulation.
inline void read_response(const std::string& line, const Rules& rules, Action& action, uint32_t& message) {
    if (line.size() > 1024) throw std::runtime_error("seat response too long");
    detail::Reader frame{line};
    if (frame.token() != "A1") throw std::runtime_error("invalid seat response version");
    Action next;
    uint32_t word;
    frame(next, word);
    frame.finish();
    // Engine direction and range calculations square coordinates before normalizing.
    const double safe_component = std::sqrt(std::numeric_limits<double>::max()) / 4;
    for (double x : {next.move_x, next.move_y, next.aim_x, next.aim_y, next.molotov_tx, next.molotov_ty,
                     next.grenade_tx, next.grenade_ty, next.drone_mx, next.drone_my})
        if (!std::isfinite(x) || std::abs(x) > safe_component) throw std::runtime_error("invalid seat coordinate");
    for (auto c : {next.coating, next.give_coating_kind})
        if (c < Coating::None || c > Coating::Close) throw std::runtime_error("invalid seat coating");
    for (int id : {next.give_medkit_to, next.give_molotov_to, next.give_grenade_to, next.give_coating_to})
        if (id < -1 || id >= 12) throw std::runtime_error("invalid handoff target");
    // A battery id outside 0..3 takes nothing (as it does in a local bench run), rather than failing the seat.
    if (next.pick_battery < -1 || next.pick_battery >= kBatteryCount) next.pick_battery = -1;
    if (word > TeamBoard(rules.team_board_bits).max_value()) throw std::runtime_error("invalid team message");
    action = next;
    message = word;
}

}  // namespace escort::wire
