#include "steam_session.hpp"

#include <conio.h>

namespace {
using namespace std::chrono_literals;
using voidigo::Action;
using voidigo::InputState;
using voidigo::SteamId;
using voidigo::SteamSession;
using voidigo::kPrivate;
using voidigo::kFriendsOnly;

bool IsGameFolder(const std::filesystem::path& path) {
    return std::filesystem::is_regular_file(path / L"voidigo.exe") &&
           std::filesystem::is_regular_file(path / L"steam_api.dll") &&
           std::filesystem::is_regular_file(path / L"steam_appid.txt");
}

void FindGameFolder() {
    if (IsGameFolder(std::filesystem::current_path())) {
        return;
    }
    wchar_t steamRoot[MAX_PATH]{};
    DWORD bytes = sizeof(steamRoot);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ,
                     nullptr, steamRoot, &bytes) == ERROR_SUCCESS) {
        const auto candidate = std::filesystem::path(steamRoot) / L"steamapps/common/Voidigo";
        if (IsGameFolder(candidate)) {
            std::filesystem::current_path(candidate);
            return;
        }
    }
    std::cout << "Paste your Voidigo installation folder and press Enter.\n"
              << "In Steam, right-click Voidigo, then choose Manage > Browse local files.\n> " << std::flush;
    std::wstring name;
    std::getline(std::wcin, name);
    if (name.size() > 1 && name.front() == L'"' && name.back() == L'"') {
        name = name.substr(1, name.size() - 2);
    }
    if (name.empty() || !IsGameFolder(name)) {
        throw std::invalid_argument("Choose the folder containing Voidigo.exe and the game's Steamworks library.");
    }
    std::filesystem::current_path(name);
}

template <typename Char>
SteamId ParseLobbyId(const std::basic_string<Char>& id) {
    if (id.empty() || !std::all_of(id.begin(), id.end(), [](Char digit) { return digit >= '0' && digit <= '9'; })) {
        throw std::invalid_argument("Enter the decimal Steam lobby ID printed by the host.");
    }
    const auto lobby = std::stoull(id);
    if (!lobby) {
        throw std::invalid_argument("The Steam lobby ID must be nonzero.");
    }
    return lobby;
}

SteamId AskForLobby() {
    std::cout << "Paste the lobby ID from your friend and press Enter.\n> " << std::flush;
    std::wstring text;
    std::getline(std::wcin, text);
    return ParseLobbyId(text);
}

InputState ReadConsoleControls() {
    static InputState input{};
    static std::chrono::steady_clock::time_point release{};
    const auto now = std::chrono::steady_clock::now();
    if (now >= release) {
        input = {};
    }
    while (_kbhit()) {
        const int key = _getch();
        if (key == 0 || key == 224) {
            switch (_getch()) {
                case 72: input.aimY = -voidigo::kAimLimit; break;
                case 80: input.aimY = voidigo::kAimLimit; break;
                case 75: input.aimX = -voidigo::kAimLimit; break;
                case 77: input.aimX = voidigo::kAimLimit; break;
                default: continue;
            }
        } else {
            switch (key) {
                case 'w': case 'W': input.buttons |= static_cast<std::uint16_t>(Action::Up); break;
                case 's': case 'S': input.buttons |= static_cast<std::uint16_t>(Action::Down); break;
                case 'a': case 'A': input.buttons |= static_cast<std::uint16_t>(Action::Left); break;
                case 'd': case 'D': input.buttons |= static_cast<std::uint16_t>(Action::Right); break;
                case ' ': input.buttons |= static_cast<std::uint16_t>(Action::Dodge); break;
                default: continue;
            }
        }
        release = now + 140ms;
    }
    return input;
}

void TestInput(SteamSession& session) {
    std::cout << "Connected. Press W, A, S, D or Space to send a keyboard action.\n"
              << "Arrow keys send an aim sample. Keep this window focused during the 15-second test.\n" << std::flush;
    const auto deadline = std::chrono::steady_clock::now() + 15s;
    bool received = false;
    bool action = false;
    while (std::chrono::steady_clock::now() < deadline) {
        if (received && !session.PeerStillPresent()) {
            break;
        }
        session.PumpCallbacks();
        if (session.PollInput(ReadConsoleControls()) && !received) {
            received = true;
            std::cout << "Received a valid input frame from your friend.\n" << std::flush;
        }
        if (!action && session.PeerInput().buttons != 0) {
            action = true;
            std::cout << "Received a keyboard action from your friend.\n" << std::flush;
        }
        std::this_thread::sleep_for(25ms);
    }
    if (!received) {
        throw std::runtime_error("The peer handshake completed. No input frames arrived.");
    }
    std::cout << "Steam input transport test completed.\n";
}
}

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    const bool check = mode == "check" && argc == 2;
    const bool input = mode == "input-host" || mode == "input-join";
    const bool host = (mode == "host" || mode == "input-host") && argc == 2;
    const bool join = (mode == "join" && argc == 3) || (mode == "input-join" && (argc == 2 || argc == 3));
    if (!check && !host && !join) {
        std::cerr << "Usage: voidigo-steam-check check | host | join <lobby-id> | input-host | input-join [lobby-id]\n";
        return 2;
    }

    try {
        SteamId lobby = 0;
        if (input) {
            FindGameFolder();
        }
        if (join) {
            lobby = argc == 3 ? ParseLobbyId(std::string(argv[2])) : AskForLobby();
        }
        SteamSession session(false, input ? voidigo::kGameInputProtocolValue : voidigo::kProtocolValue);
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
        if (input) {
            TestInput(session);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Steam probe failed. " << error.what() << '\n';
        return 1;
    }
}
