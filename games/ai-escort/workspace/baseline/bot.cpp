// AI Escort v0.2 — Per-Seat Contestant Starter Bot Template (Monster-Hunter Slide-Bow 4v4v4).
//
// 1 Team = 4 Independent Models:
//   - Slot 0 (Captain): your `decide_self` controls BOTH your own archer AND the team's
//     Captain Drone (`a.drone_deploy`, `a.drone_mx`, `a.drone_my`).
//   - Slots 1, 2, 3 (Members): your `decide_self` controls ONLY your own archer
//     (the engine ignores `drone_*` fields for non-zero slots).
//
// What this starter already does:
//   - Navigates 60x60 fog-of-war mazes using BFS pathfinding (`NavGrid`).
//   - Fights with the bow (charges to Lv3 for a 1-shot; a full draw can be held while stamina lasts),
//     the stab finisher, and the wall-arcing Molotov (1 bottle, back molotov.regen_ticks after it is used).
//   - Dodges simple visible incoming arrows and fire pools.
//   - Handles basic cart batteries, public chargers and the captain drone.
//   - Still carries code for the coatings, Dragon Piercer, grenade, medkit and supply pads. Those items are
//     switched off in this version (RULES.md section 3), so that code never does anything.
//
// What is intentionally left for YOU to improve:
//   - Slide-step charge combos (`a.dash = true` while charging upgrades Lv1->Lv2->Lv3)
//   - Stamina budgeting & dodge-dash counter-snipes
//   - Predictive lead aiming against moving targets
//   - Hunting enemies in fog using footprints & sound ripples
//   - Role specialization aligned with teammates (without sharing large blocks of code)

#include "native/bots/starter.hpp"

namespace contestant {

using namespace escort;

// Entry point called every decision_ticks (4 ticks = 0.2s) for YOUR character (`my_pid`).
// Check `eng.players[my_pid].slot == 0` to see if you are the Captain (drone controller).
//
// `eng` is your team's fog-of-war VIEW, not the real engine: enemies, items, footprints and sounds your
// team cannot currently see/hear are already scrubbed (field-by-field table in RULES.md section 2).
// Use `eng.can_team_see_player(me.team, i)` to tell a real sighting from a scrubbed record.
//
// Optional 4-argument form (use INSTEAD of the one below) to get your team's messages:
//
//   inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid, TeamBoard& board) {
//       // Each of your 4 seats owns ONE message of board.bits() bits (rules: team_board.bits_per_seat = 24).
//       // You may read all 4 (board.get(slot)) but change only your own (board.set(value), false if too wide).
//       // All 0 at match start, kept until changed; seats run in slot order 0..3; other teams never see them.
//       // Agree on an encoding with your teammates, e.g. the captain publishes a focus target:
//       //   if (eng.players[my_pid].slot == 0) board.set(target_pid + 1);  // 0 = none
//       //   int focus = static_cast<int>(board.get(0)) - 1;
//       return decide_starter(eng, nav, my_pid);
//   }
inline Action decide_self(const Engine& eng, const NavGrid& nav, int my_pid) {
    return decide_starter(eng, nav, my_pid);
}

}  // namespace contestant
