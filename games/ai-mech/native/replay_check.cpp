// Replays a recorded match from its orders and compares every turn's state hash. Reads the replay JSON on stdin.
#include "include/engine.hpp"
#include <iostream>
#include <iterator>
using namespace mech;
int main() {
  try {
    std::string text((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
    J replay = J::parse(text);
    const J &h = replay.at("header");
    Engine game(h.at("submissions"), h.at("seed"), h.at("rules"));
    int checked = 0;
    for (const auto &record : replay.at("records").as_array()) {
      J orders = arr();
      for (const auto &seat : record.at("seats").as_array())
        orders.push_back(seat.is_object() && seat.contains("orders") ? seat.at("orders") : J(J::object{}));
      game.step(orders, record.at("faults"));
      ++checked;
      if (game.state_sha256() != record.at("state_sha256").as_string()) {
        std::cout << J{{"ok", false}, {"turn", game.turn}}.dump() << '\n';
        return 0;
      }
    }
    std::cout << J{{"ok", true}, {"turns", checked}}.dump() << '\n';
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
