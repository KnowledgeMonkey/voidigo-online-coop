#include "steam_session.hpp"

namespace {
using voidigo::SteamId;
using voidigo::SteamSession;
using voidigo::kPrivate;
using voidigo::kFriendsOnly;
}

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    const bool check = mode == "check" && argc == 2;
    const bool host = mode == "host" && argc == 2;
    const bool join = mode == "join" && argc == 3;
    if (!check && !host && !join) {
        std::cerr << "Usage: voidigo-steam-check check | host | join <lobby-id>\n";
        return 2;
    }

    try {
        SteamId lobby = 0;
        if (join) {
            const std::string id = argv[2];
            if (id.empty() || id.find_first_not_of("0123456789") != std::string::npos) {
                throw std::invalid_argument("Enter the decimal Steam lobby ID printed by the host.");
            }
            lobby = std::stoull(id);
            if (!lobby) {
                throw std::invalid_argument("The Steam lobby ID must be nonzero.");
            }
        }
        SteamSession session;
        if (check) {
            session.Create(kPrivate);
            session.VerifySingleMember();
            std::cout << "Steam App ID 1304680: created and verified a private two-slot lobby.\n";
            return 0;
        }
        if (host) {
            session.Create(kFriendsOnly);
        } else {
            session.Join(lobby);
        }
        session.Exchange(host);
        std::cout << "Steam P2P probe exchange completed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Steam probe failed. " << error.what() << '\n';
        return 1;
    }
}
