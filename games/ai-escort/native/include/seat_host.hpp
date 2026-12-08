#pragma once
// The local bench invokes the seat function directly. The isolated referee uses the same
// fog and board rules and relays each seat's decision to its own container.
//
//  * Fog is enforced: once per team per decision tick a fog-scrubbed team view is built with
//    make_team_view(); a seat receives that view, never the real Engine (see engine.hpp / RULES.md).
//  * Seat isolation: each seat program is compiled inside its own outer namespace (`namespace seat_X {
//    #include "bot.cpp" }`) and called through ESCORT_SEAT_ENTRY, so function-local statics and
//    same-named helpers of different programs can never merge at link time.
//  * Team messages: one TeamBoard per team, i.e. one rules.team_board_bits-bit message per seat, all 0 when the
//    SeatHost is created (= match start). Each seat reads all 4 and may change only its own; seats are called in
//    slot order 0..3.
//
// Seat-program prelude: everything a seat program may #include is pulled in here at global scope FIRST,
// so the program's own #include lines become no-ops when it is included inside its namespace.
#include <bits/stdc++.h>

#include "json.hpp"
#include "engine.hpp"
#include "../bots/nav.hpp"
#include "../bots/starter.hpp"
#include "../bots/policies.hpp"

namespace escort {

using SeatFn = Action (*)(const Engine&, const NavGrid&, int, TeamBoard&);

class SeatHost {
public:
    explicit SeatHost(const Engine& real)
        : boards_{{TeamBoard(real.rules.team_board_bits), TeamBoard(real.rules.team_board_bits),
                   TeamBoard(real.rules.team_board_bits)}} {}
    SeatHost(const SeatHost&) = delete;
    SeatHost& operator=(const SeatHost&) = delete;

    // Call once per decision tick before the first seat; `real` must not change until end_decision().
    void begin_decision(const Engine& real) {
        real_ = &real;
        built_ = {{false, false, false}};
        changed_ = {{false, false, false}};
    }

    // Runs seat program `fn` for player `pid` on its team's view and board.
    Action call(int pid, SeatFn fn) {
        if (!real_ || pid < 0 || pid >= 12 || !fn) return Action{};
        int t = pid / 4;
        if (!built_[t]) {
            make_team_view(*real_, t, views_[t]);
            if (!nav_ready_[t]) { navs_[t].init(&views_[t].map, views_[t].rules); nav_ready_[t] = true; }
            built_[t] = true;
        }
        TeamBoard& b = boards_[t];
        const std::array<uint32_t, 4> before = b.messages();
        b.bind(real_->players[pid].slot);  // this seat may write only its own message
        Action a = fn(views_[t], navs_[t], pid, b);
        b.bind(-1);
        if (b.messages() != before) {
            board_writes_[pid]++;
            changed_[t] = true;
            if (real_->record_replay) signals_.push_back({real_->tick, pid, b.get(pid % 4)});
        }
        return a;
    }

    void end_decision() {
        for (int t = 0; t < 3; ++t) {
            if (changed_[t]) board_updates_[t]++;
        }
        real_ = nullptr;
    }

    const Engine& view(int team) const { return views_[team]; }
    TeamBoard& board(int team) { return boards_[team]; }
    const TeamBoard& board(int team) const { return boards_[team]; }
    // Host-side write of any seat's message (tests and scenario pre-fill); seat programs cannot do this.
    bool set_message(int team, int slot, uint32_t value) {
        return team >= 0 && team < 3 && boards_[team].put(slot, value);
    }
    int board_updates(int team) const { return board_updates_[team]; }  // decision ticks a team message changed
    int board_writes(int pid) const { return board_writes_[pid]; }      // decision ticks this seat changed its message
    const std::vector<BoardSignal>& signals() const { return signals_; }

private:
    const Engine* real_ = nullptr;
    std::array<Engine, 3> views_;
    std::array<NavGrid, 3> navs_;
    std::array<bool, 3> nav_ready_{{false, false, false}};
    std::array<bool, 3> built_{{false, false, false}};
    std::array<bool, 3> changed_{{false, false, false}};
    std::array<TeamBoard, 3> boards_;
    std::array<int, 3> board_updates_{{0, 0, 0}};
    std::array<int, 12> board_writes_{};
    std::vector<BoardSignal> signals_;  // referee-only; never part of a team view
};

}  // namespace escort

// ESCORT_SEAT_ENTRY(ENTRY, NS) defines `escort::Action ENTRY(const Engine&, const NavGrid&, int, TeamBoard&)`
// calling NS::decide_self. If the seat program defines the 4-argument form
//     decide_self(const escort::Engine&, const escort::NavGrid&, int my_pid, escort::TeamBoard& board)
// that one is used, otherwise the classic 3-argument form (detected at compile time).
#define ESCORT_SEAT_ENTRY(ENTRY, NS)                                                                         \
    namespace ENTRY##_adapter {                                                                              \
    template <class E, class N, class B>                                                                     \
    auto call(int, const E& e, const N& n, int pid, B& b) -> decltype(NS::decide_self(e, n, pid, b)) {       \
        return NS::decide_self(e, n, pid, b);                                                                \
    }                                                                                                        \
    template <class E, class N, class B>                                                                     \
    ::escort::Action call(long, const E& e, const N& n, int pid, B&) {                                       \
        return NS::decide_self(e, n, pid);                                                                   \
    }                                                                                                        \
    }                                                                                                        \
    ::escort::Action ENTRY(const ::escort::Engine& e, const ::escort::NavGrid& n, int pid,                   \
                           ::escort::TeamBoard& b) {                                                         \
        return ENTRY##_adapter::call(0, e, n, pid, b);                                                       \
    }
