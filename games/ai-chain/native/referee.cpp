#include <cstdint>
#include <exception>
#include <iostream>
#include <string>
#include <vector>

#include "engine.hpp"

using namespace chain;

static chain_json::Value build_obs_map(const Engine& eng) {
    chain_json::Value::Object obs_map;
    for (size_t i = 0; i < eng.players.size(); ++i) {
        obs_map[std::to_string(i)] = eng.make_observation(static_cast<int>(i));
    }
    return chain_json::Value::make_object(std::move(obs_map));
}

static chain_json::Value build_events_array(const std::vector<Event>& events) {
    chain_json::Value::Array arr;
    for (const auto& ev : events) {
        arr.push_back(ev.to_json());
    }
    return chain_json::Value::make_array(std::move(arr));
}

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    Engine engine;
    bool initialized = false;
    std::string line;

    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        chain_json::Value req;
        try {
            req = chain_json::parse(line);
        } catch (const std::exception& exc) {
            // The runner relays bot actions inside step requests. A line we cannot parse must not
            // end the match: once initialized, treat it as a step where every seat idles.
            if (!initialized) {
                std::cerr << "referee: cannot parse request before init: " << exc.what() << '\n';
                return 2;
            }
            std::cerr << "referee: unparsable step request, all seats idle this tick: " << exc.what() << '\n';
            chain_json::Value::Object fallback;
            fallback["t"] = chain_json::Value::make_string("step");
            req = chain_json::Value::make_object(std::move(fallback));
        }
        std::string t = req.get_string("t");

        if (t == "init") {
            uint64_t seed = static_cast<uint64_t>(req.get_int("seed", 1));
            Rules rules;
            if (const auto* rval = req.find("rules")) {
                if (rval->is_object() && !rval->obj_val.empty()) {
                    rules = Rules::from_json(*rval);
                }
            }
            std::vector<int> seat_teams;
            if (const auto* seats = req.find("seats")) {
                if (seats->is_array()) {
                    for (size_t i = 0; i < seats->arr_val.size(); ++i) {
                        const auto& s = seats->arr_val[i];
                        int team = s.is_object() ? static_cast<int>(s.get_int("team", static_cast<int64_t>(i)))
                                                 : static_cast<int>(i);
                        seat_teams.push_back(team);
                    }
                }
            }
            if (seat_teams.empty()) {
                for (int i = 0; i < rules.team_count; ++i) seat_teams.push_back(i);
            }

            engine.init(rules, seed, seat_teams);
            initialized = true;

            chain_json::Value::Object resp;
            resp["done"] = chain_json::Value::make_bool(false);
            resp["obsBySeat"] = build_obs_map(engine);
            resp["defaultAction"] = Action{}.to_json();
            resp["frame"] = engine.make_frame();
            resp["events"] = build_events_array(engine.last_events);
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(resp))) << '\n'
                      << std::flush;
        } else if (t == "step") {
            if (!initialized) {
                std::cerr << "referee: step received before init\n";
                return 2;
            }
            const int n = static_cast<int>(engine.players.size());
            std::vector<Action> raw_actions(n);
            const auto* acts_obj = req.find("actions");
            for (int i = 0; i < n; ++i) {
                if (acts_obj && acts_obj->is_object()) {
                    if (const auto* av = acts_obj->find(std::to_string(i))) {
                        try {
                            raw_actions[i] = Action::from_json(*av);
                        } catch (const std::exception&) {
                            raw_actions[i] = Action{};  // malformed action: this seat idles this tick
                        }
                    }
                }
            }

            std::vector<Action> eff = engine.step(raw_actions);
            chain_json::Value::Object eff_map;
            for (int i = 0; i < n; ++i) {
                eff_map[std::to_string(i)] = eff[i].to_json();
            }

            chain_json::Value::Object resp;
            resp["done"] = chain_json::Value::make_bool(engine.finished);
            resp["effectiveActions"] = chain_json::Value::make_object(std::move(eff_map));
            resp["frame"] = engine.make_frame();
            resp["events"] = build_events_array(engine.last_events);
            if (engine.finished) {
                resp["result"] = engine.make_result();
            } else {
                resp["obsBySeat"] = build_obs_map(engine);
            }
            std::cout << chain_json::dump(chain_json::Value::make_object(std::move(resp))) << '\n'
                      << std::flush;
        } else if (t == "end") {
            break;
        }
    }
    return 0;
}
