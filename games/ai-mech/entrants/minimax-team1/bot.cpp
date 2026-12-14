// 炽刃 / Blazing Edge - the skirmisher half of the team.
// The policy lives in include/policy.hpp; this file only wires it to the step protocol.
#include "include/policy.hpp"
#include "include/step_worker.hpp"

int main() { return me_step_worker::run_policy(mech_policy::step); }
