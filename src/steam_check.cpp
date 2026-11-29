#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

namespace {
using SteamId = std::uint64_t;
using ApiCall = std::uint64_t;
using namespace std::chrono_literals;

constexpr int kVoidigoAppId = 1304680;
constexpr int kPrivate = 0;
constexpr int kFriendsOnly = 1;
constexpr int kLobbyEnter = 504;
constexpr int kLobbyCreated = 513;
constexpr int kReliable = 2;
constexpr int kChannel = 130;
constexpr char kProtocolKey[] = "voidigo_online_coop_probe";
constexpr char kProtocolValue[] = "1";

// These are the Windows layouts for the two Steamworks call results.
#pragma pack(push, 8)
struct LobbyCreated {
    int result;
    SteamId id;
};

struct LobbyEnter {
    SteamId id;
    std::uint32_t chatPermissions;
    bool locked;
    std::uint32_t response;
};
#pragma pack(pop)
static_assert(sizeof(LobbyCreated) == 16 && offsetof(LobbyCreated, id) == 8);
static_assert(sizeof(LobbyEnter) == 24 && offsetof(LobbyEnter, response) == 16);

class SteamLibrary {
public:
    SteamLibrary() {
        const auto path = std::filesystem::current_path() / L"steam_api.dll";
        module_ = LoadLibraryExW(path.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module_) {
            throw std::runtime_error("Run from the original Voidigo installation directory with Steam open.");
        }
        try {
            shutdown_ = Get<void (*)()>("SteamAPI_Shutdown");
            if (!Get<bool (*)()>("SteamAPI_Init")()) {
                throw std::runtime_error("SteamAPI_Init failed. Check Steam and the game's app ID file.");
            }
        } catch (...) {
            FreeLibrary(module_);
            throw;
        }
    }

    ~SteamLibrary() {
        shutdown_();
        FreeLibrary(module_);
    }

    SteamLibrary(const SteamLibrary&) = delete;
    SteamLibrary& operator=(const SteamLibrary&) = delete;

    template <typename Function>
    Function Get(const char* name) const {
        const auto address = GetProcAddress(module_, name);
        if (!address) {
            throw std::runtime_error(std::string("Missing Steamworks export ") + name);
        }
        // Win32 returns a generic function pointer. Each caller supplies the Steam flat C ABI.
#if defined(_MSC_VER)
#pragma warning(suppress : 4191)
#endif
        return reinterpret_cast<Function>(address);
    }

private:
    HMODULE module_ = nullptr;
    void (*shutdown_)() = nullptr;
};

class SteamSession {
public:
    SteamSession() {
        const auto client = library_.Get<void* (*)()>("SteamClient")();
        const auto user = library_.Get<int (*)()>("SteamAPI_GetHSteamUser")();
        const auto pipe = library_.Get<int (*)()>("SteamAPI_GetHSteamPipe")();
        if (!client || user == 0 || pipe == 0) {
            throw std::runtime_error("The Steam client did not provide a user and pipe.");
        }

        utils_ = library_.Get<void* (*)(void*, int, const char*)>(
            "SteamAPI_ISteamClient_GetISteamUtils")(client, pipe, "SteamUtils009");
        if (!utils_ || library_.Get<unsigned (*)(void*)>("SteamAPI_ISteamUtils_GetAppID")(utils_) != kVoidigoAppId) {
            throw std::runtime_error("Expected Steam App ID 1304680.");
        }
        matchmaking_ = GetUserInterface(client, user, pipe, "SteamAPI_ISteamClient_GetISteamMatchmaking", "SteamMatchMaking009");
        networking_ = GetUserInterface(client, user, pipe, "SteamAPI_ISteamClient_GetISteamNetworking", "SteamNetworking005");
        leaveLobby_ = library_.Get<decltype(leaveLobby_)>("SteamAPI_ISteamMatchmaking_LeaveLobby");
        closeChannel_ = library_.Get<decltype(closeChannel_)>("SteamAPI_ISteamNetworking_CloseP2PChannelWithUser");
        const auto steamUser = GetUserInterface(client, user, pipe, "SteamAPI_ISteamClient_GetISteamUser", "SteamUser019");
        localUser_ = library_.Get<SteamId (*)(void*)>("SteamAPI_ISteamUser_GetSteamID")(steamUser);
        if (!localUser_) {
            throw std::runtime_error("Steam did not provide a local account ID.");
        }
        if (!library_.Get<bool (*)(void*, bool)>("SteamAPI_ISteamNetworking_AllowP2PPacketRelay")(networking_, true)) {
            throw std::runtime_error("Steam declined to enable P2P relay fallback.");
        }
    }

    ~SteamSession() {
        if (peer_) {
            closeChannel_(networking_, peer_, kChannel);
        }
        if (lobby_) {
            leaveLobby_(matchmaking_, lobby_);
        }
    }

    void Create(int visibility) {
        const auto call = library_.Get<ApiCall (*)(void*, int, int)>(
            "SteamAPI_ISteamMatchmaking_CreateLobby")(matchmaking_, visibility, 2);
        const auto result = WaitFor<LobbyCreated>(call, kLobbyCreated);
        if (result.result != 1 || !result.id) {
            throw std::runtime_error("Steam failed to create the lobby. EResult " + std::to_string(result.result));
        }
        lobby_ = result.id;
        if (!library_.Get<bool (*)(void*, SteamId, const char*, const char*)>(
                "SteamAPI_ISteamMatchmaking_SetLobbyData")(matchmaking_, lobby_, kProtocolKey, kProtocolValue)) {
            throw std::runtime_error("Steam declined the probe's lobby metadata.");
        }
        VerifyProtocol();
    }

    void Join(SteamId id) {
        const auto call = library_.Get<ApiCall (*)(void*, SteamId)>(
            "SteamAPI_ISteamMatchmaking_JoinLobby")(matchmaking_, id);
        const auto result = WaitFor<LobbyEnter>(call, kLobbyEnter);
        if (result.response != 1 || result.id != id) {
            throw std::runtime_error("Steam failed to join the lobby. Response " + std::to_string(result.response));
        }
        lobby_ = id;
        VerifyProtocol();
    }

    void VerifySingleMember() const {
        if (MemberCount() != 1 || Member(0) != localUser_) {
            throw std::runtime_error("The private lobby did not contain the expected account.");
        }
    }

    void Exchange(bool host) {
        if (host) {
            std::cout << "Friends-only Steam lobby " << lobby_ << '\n'
                      << "Waiting up to 90 seconds for the guest probe.\n" << std::flush;
        }

        const auto available = library_.Get<bool (*)(void*, std::uint32_t*, int)>(
            "SteamAPI_ISteamNetworking_IsP2PPacketAvailable");
        const auto read = library_.Get<bool (*)(void*, void*, std::uint32_t, std::uint32_t*, SteamId*, int)>(
            "SteamAPI_ISteamNetworking_ReadP2PPacket");
        const auto send = library_.Get<bool (*)(void*, SteamId, const void*, std::uint32_t, int, int)>(
            "SteamAPI_ISteamNetworking_SendP2PPacket");
        const std::string ready = "voidigo-coop:ready:" + std::to_string(lobby_);
        const std::string ping = "voidigo-coop:ping:" + std::to_string(lobby_);
        const std::string pong = "voidigo-coop:pong:" + std::to_string(lobby_);
        const std::string done = "voidigo-coop:done:" + std::to_string(lobby_);
        const auto transmit = [&](std::string_view payload) {
            if (!send(networking_, peer_, payload.data(), static_cast<std::uint32_t>(payload.size()), kReliable, kChannel)) {
                throw std::runtime_error("Steam declined the test packet.");
            }
        };
        bool sentReply = false;
        bool sawHost = false;
        bool sawReply = false;
        const auto deadline = std::chrono::steady_clock::now() + 90s;
        while (std::chrono::steady_clock::now() < deadline) {
            Pump();
            const auto other = OtherMember();
            if (peer_ && other != peer_) {
                throw std::runtime_error("The peer left the lobby during the exchange.");
            }
            if (other && !peer_) {
                peer_ = other;
                // Steam opens the session when both validated lobby members send to each other.
                transmit(host ? ready : ping);
            }
            if (peer_) {
                for (int n = 0; n < 16; ++n) {
                    std::uint32_t size = 0;
                    if (!available(networking_, &size, kChannel)) {
                        break;
                    }
                    char buffer[1200]{};
                    SteamId sender = 0;
                    if (!read(networking_, buffer, sizeof(buffer), &size, &sender, kChannel) ||
                        sender != peer_ || size > sizeof(buffer)) {
                        continue;
                    }
                    const std::string_view message(buffer, size);
                    if (host && message == ping) {
                        transmit(pong);
                        sentReply = true;
                    } else if (host && sentReply && message == done) {
                        return;
                    } else if (!host) {
                        sawHost = sawHost || message == ready;
                        sawReply = sawReply || message == pong;
                    }
                }
                if (!host && sawHost && sawReply) {
                    transmit(done);
                    // Keep processing callbacks while Steam flushes the reliable acknowledgement.
                    for (int tick = 0; tick < 40; ++tick) {
                        Pump();
                    }
                    return;
                }
            }
        }
        throw std::runtime_error("Timed out waiting for a same-lobby peer to complete the Steam P2P exchange.");
    }

private:
    void* GetUserInterface(void* client, int user, int pipe, const char* exportName, const char* version) const {
        auto interfacePtr = library_.Get<void* (*)(void*, int, int, const char*)>(exportName)(client, user, pipe, version);
        if (!interfacePtr) {
            throw std::runtime_error(std::string("Steam did not expose ") + version);
        }
        return interfacePtr;
    }

    void Pump() const {
        library_.Get<void (*)()>("SteamAPI_RunCallbacks")();
        std::this_thread::sleep_for(25ms);
    }

    template <typename Result>
    Result WaitFor(ApiCall call, int callbackId) const {
        if (!call) {
            throw std::runtime_error("Steam rejected the lobby request.");
        }
        const auto completed = library_.Get<bool (*)(void*, ApiCall, bool*)>("SteamAPI_ISteamUtils_IsAPICallCompleted");
        const auto get = library_.Get<bool (*)(void*, ApiCall, void*, int, int, bool*)>("SteamAPI_ISteamUtils_GetAPICallResult");
        const auto deadline = std::chrono::steady_clock::now() + 15s;
        while (std::chrono::steady_clock::now() < deadline) {
            Pump();
            bool failed = false;
            if (completed(utils_, call, &failed)) {
                Result result{};
                if (failed || !get(utils_, call, &result, sizeof(result), callbackId, &failed) || failed) {
                    throw std::runtime_error("Steam returned a failed or incompatible lobby result.");
                }
                return result;
            }
        }
        throw std::runtime_error("Timed out waiting for Steam's lobby service.");
    }

    void VerifyProtocol() const {
        const auto data = library_.Get<const char* (*)(void*, SteamId, const char*)>(
            "SteamAPI_ISteamMatchmaking_GetLobbyData")(matchmaking_, lobby_, kProtocolKey);
        if (!data || std::string_view(data) != kProtocolValue) {
            throw std::runtime_error("This lobby is for a different program or probe version.");
        }
    }

    int MemberCount() const {
        return library_.Get<int (*)(void*, SteamId)>("SteamAPI_ISteamMatchmaking_GetNumLobbyMembers")(matchmaking_, lobby_);
    }

    SteamId Member(int index) const {
        return library_.Get<SteamId (*)(void*, SteamId, int)>("SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex")(
            matchmaking_, lobby_, index);
    }

    SteamId OtherMember() const {
        if (MemberCount() != 2) {
            return 0;
        }
        const auto first = Member(0);
        const auto second = Member(1);
        if (first == localUser_) {
            return second;
        }
        return second == localUser_ ? first : 0;
    }

    SteamLibrary library_;
    void* utils_ = nullptr;
    void* matchmaking_ = nullptr;
    void* networking_ = nullptr;
    void (*leaveLobby_)(void*, SteamId) = nullptr;
    bool (*closeChannel_)(void*, SteamId, int) = nullptr;
    SteamId localUser_ = 0;
    SteamId lobby_ = 0;
    SteamId peer_ = 0;
};
}  // namespace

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
