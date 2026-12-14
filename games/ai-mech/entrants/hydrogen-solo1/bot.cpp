#include "include/mech_tactics.hpp"
#include "include/step_worker.hpp"

int main() {
  static mech_ai::BotContext ctx;
  return me_step_worker::run([&](const mini_json::Json &obs, mini_json::Json &memory) {
    mech_ai::GameState st;
    st.parse(obs);
    return std::make_pair(mech_ai::decide_turn(st, ctx), memory);
  });
}
