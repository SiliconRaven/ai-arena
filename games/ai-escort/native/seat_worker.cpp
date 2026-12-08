// Isolated worker for exactly one player in one match. bot.cpp is provided by
// the seat's own compilation directory; only the referee owns the real Engine.
#include "include/seat_host.hpp"
#include "include/seat_wire.hpp"

namespace seat_self {
#include "bot.cpp"
}
ESCORT_SEAT_ENTRY(worker_decide, ::seat_self::contestant)

int main(int argc, char** argv) {
    if (argc != 3 || std::string(argv[1]) != "--map") return 2;
    try {
        std::ios::sync_with_stdio(false);
        std::cin.tie(nullptr);
        escort::Engine view;
        view.rules = escort::Rules::load("game/rules.json");
        view.map = escort::MapData::load("game/maps.json", argv[2]);
        escort::NavGrid nav;
        nav.init(&view.map, view.rules);
        int assigned_pid = -1;
        std::string line;
        while (std::getline(std::cin, line)) {
            std::array<uint32_t, 4> messages{};
            int pid = escort::wire::read_request(line, view, messages);
            if (assigned_pid >= 0 && pid != assigned_pid)
                throw std::runtime_error("seat identity changed during match");
            assigned_pid = pid;
            auto board = escort::TeamBoard::for_worker(view.rules.team_board_bits, pid % 4, messages);
            auto action = worker_decide(view, nav, pid, board);
            std::cout << escort::wire::response(action, board.mine()) << std::endl;
        }
    } catch (const std::exception& e) {
        std::cerr << "seat worker: " << e.what() << '\n';
        return 2;
    }
    return 0;
}
