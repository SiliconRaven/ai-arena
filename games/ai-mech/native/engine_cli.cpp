// Test driver: reads one JSON line {rules, seed, n, submissions?, patch?, reload_at?, script: [[order per seat] per turn]}.
// reload_at: after that many turns the state is saved and play continues in a new engine that loaded it.
#include "include/engine.hpp"
#include <iostream>
#include <memory>
using namespace mech;
int main() {
  try {
    std::string line;
    std::getline(std::cin, line);
    J q = J::parse(line), subs = arr();
    if (q.contains("submissions")) subs = q.at("submissions");
    else for (int i = 0; i < q.at("n").get<int>(); ++i) subs.push_back(J{{"program", "test"}});
    auto game = std::make_unique<Engine>(subs, q.at("seed"), q.at("rules"));
    if (q.contains("patch")) {
      J s = game->state();
      for (const auto &[seat, fields] : q.at("patch").as_object())
        for (const auto &[k, v] : fields.as_object()) s["fighters"].as_array().at(std::stoul(seat))[k] = v;
      game->load(s);
    }
    int reload_at = q.contains("reload_at") ? q.at("reload_at").get<int>() : -1;
    J frames = arr(), hashes = arr(), reloaded = nullptr;
    for (const auto &turn : q.at("script").as_array()) {
      if (game->done) break;
      J orders = arr();
      for (const auto &o : turn.as_array()) orders.push_back(Engine::checked_order(o));
      frames.push_back(game->step(orders, arr()));
      hashes.push_back(game->state_sha256());
      if (game->turn == reload_at) {
        reloaded = game->state();
        auto fresh = std::make_unique<Engine>(subs, q.at("seed"), q.at("rules"));
        fresh->load(reloaded);
        game = std::move(fresh);
      }
    }
    std::cout << J{{"header", game->header()}, {"frames", frames}, {"hashes", hashes}, {"state", game->state()},
                   {"reloaded", reloaded}, {"result", game->result()}}.dump() << '\n';
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
