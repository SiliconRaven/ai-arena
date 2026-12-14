#include "include/step_worker.hpp"
#include "include/policies.hpp"

int main() {
  return me_step_worker::run_policy([](const mini_json::Json& obs) {
    return web_bot::decide("anchor", obs);
  });
}
