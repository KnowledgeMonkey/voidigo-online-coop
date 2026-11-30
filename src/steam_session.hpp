#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#include "peer_input.hpp"

namespace voidigo {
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
constexpr int kInputChannel = 131;
constexpr int kRunChannel = 132;
constexpr int kUnreliableNoDelay = 1;
constexpr char kProtocolKey[] = "voidigo_online_coop_probe";
constexpr char kProtocolValue[] = "1";
constexpr char kGameInputProtocolValue[] = "2-input";
constexpr char kSharedRunProtocolValue[] = "3-run";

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

struct PeerSessionState {
    std::uint8_t active;
    std::uint8_t connecting;
    std::uint8_t error;
    std::uint8_t relayed;
    std::int32_t queuedBytes;
    std::int32_t queuedPackets;
    std::uint32_t remoteAddress;
    std::uint16_t remotePort;
};
#pragma pack(pop)
static_assert(sizeof(LobbyCreated) == 16 && offsetof(LobbyCreated, id) == 8);
static_assert(sizeof(LobbyEnter) == 24 && offsetof(LobbyEnter, response) == 16);
static_assert(sizeof(PeerSessionState) == 20 && offsetof(PeerSessionState, relayed) == 3);

class SteamLibrary {
public:
    explicit SteamLibrary(bool attach) {
        if (attach) {
            if (!GetModuleHandleExW(0, L"steam_api.dll", &module_)) {
                throw std::runtime_error("Voidigo has not loaded its Steamworks library.");
            }
            return;
        }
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
        if (shutdown_) {
            shutdown_();
        }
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
    explicit SteamSession(bool attach = false, const char* protocol = kProtocolValue)
        : library_(attach), protocol_(protocol) {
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
            if (inputStarted_) {
                closeChannel_(networking_, peer_, kInputChannel);
            }
            if (runStarted_) {
                closeChannel_(networking_, peer_, kRunChannel);
            }
        }
        if (lobby_) {
            leaveLobby_(matchmaking_, lobby_);
        }
    }

    void Create(int visibility) {
        BeginCreate(visibility);
        WaitForLobby();
    }

    void Join(SteamId id) {
        BeginJoin(id);
        WaitForLobby();
    }

    void BeginCreate(int visibility) {
        EnsureLobbyIdle();
        BeginLobbyRequest(library_.Get<ApiCall (*)(void*, int, int)>(
            "SteamAPI_ISteamMatchmaking_CreateLobby")(matchmaking_, visibility, 2), 0);
    }

    void BeginJoin(SteamId id) {
        EnsureLobbyIdle();
        if (!id) {
            throw std::invalid_argument("The Steam lobby ID must be nonzero.");
        }
        BeginLobbyRequest(library_.Get<ApiCall (*)(void*, SteamId)>(
            "SteamAPI_ISteamMatchmaking_JoinLobby")(matchmaking_, id), id);
    }

    bool PollLobby() {
        if (lobby_) {
            return true;
        }
        if (!lobbyRequest_) {
            return false;
        }
        if (std::chrono::steady_clock::now() >= lobbyDeadline_) {
            throw std::runtime_error("Timed out waiting for Steam's lobby service.");
        }

        if (requestedLobby_) {
            const auto entered = ReadResult<LobbyEnter>(kLobbyEnter);
            if (!entered) {
                return false;
            }
            if (entered->response != 1 || entered->id != requestedLobby_) {
                throw std::runtime_error("Steam failed to join the lobby. Response " + std::to_string(entered->response));
            }
            lobby_ = entered->id;
        } else {
            const auto created = ReadResult<LobbyCreated>(kLobbyCreated);
            if (!created) {
                return false;
            }
            if (created->result != 1 || !created->id) {
                throw std::runtime_error("Steam failed to create the lobby. EResult " + std::to_string(created->result));
            }
            lobby_ = created->id;
            if (!library_.Get<bool (*)(void*, SteamId, const char*, const char*)>(
                    "SteamAPI_ISteamMatchmaking_SetLobbyData")(matchmaking_, lobby_, kProtocolKey, protocol_.c_str())) {
                throw std::runtime_error("Steam declined the probe's lobby metadata.");
            }
        }
        lobbyRequest_ = 0;
        VerifyProtocol();
        return true;
    }

    SteamId LobbyId() const { return lobby_; }

    bool OpenInviteDialog() const {
        if (!lobby_ || !library_.Get<bool (*)(void*)>("SteamAPI_ISteamUtils_IsOverlayEnabled")(utils_)) {
            return false;
        }
        const auto client = library_.Get<void* (*)()>("SteamClient")();
        const auto user = library_.Get<int (*)()>("SteamAPI_GetHSteamUser")();
        const auto pipe = library_.Get<int (*)()>("SteamAPI_GetHSteamPipe")();
        const auto friends = GetUserInterface(client, user, pipe, "SteamAPI_ISteamClient_GetISteamFriends", "SteamFriends015");
        library_.Get<void (*)(void*, SteamId)>("SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog")(friends, lobby_);
        return true;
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
        BeginExchange(host);
        while (!PollExchange()) {
            Pump();
        }
    }

    void BeginExchange(bool host) {
        EnsureExchangeReady();
        exchangeHost_ = host;
        const auto suffix = std::to_string(lobby_);
        ready_ = "voidigo-coop:ready:" + suffix;
        ping_ = "voidigo-coop:ping:" + suffix;
        pong_ = "voidigo-coop:pong:" + suffix;
        done_ = "voidigo-coop:done:" + suffix;
        available_ = library_.Get<decltype(available_)>(
            "SteamAPI_ISteamNetworking_IsP2PPacketAvailable");
        read_ = library_.Get<decltype(read_)>(
            "SteamAPI_ISteamNetworking_ReadP2PPacket");
        send_ = library_.Get<decltype(send_)>(
            "SteamAPI_ISteamNetworking_SendP2PPacket");
        exchangeDeadline_ = std::chrono::steady_clock::now() + 90s;
    }

    bool PollExchange() {
        const auto now = std::chrono::steady_clock::now();
        if (finished_ || (sentAcknowledgement_ && now >= acknowledgementDeadline_)) {
            return true;
        }
        if (sentAcknowledgement_) {
            return false;
        }
        if (now >= exchangeDeadline_) {
            throw std::runtime_error("Timed out waiting for a same-lobby peer to complete the Steam P2P exchange.");
        }
        const auto other = OtherMember();
        if (peer_ && other != peer_) {
            throw std::runtime_error("The peer left the lobby during the exchange.");
        }
        if (!other) {
            return false;
        }
        if (!peer_) {
            peer_ = other;
            // The legacy API opens the session when both lobby members send to each other.
            Transmit(exchangeHost_ ? ready_ : ping_);
        }
        for (int n = 0; n < 16; ++n) {
            std::uint32_t size = 0;
            if (!available_(networking_, &size, kChannel)) {
                break;
            }
            char buffer[1200]{};
            SteamId sender = 0;
            if (!read_(networking_, buffer, sizeof(buffer), &size, &sender, kChannel) ||
                sender != peer_ || size > sizeof(buffer)) {
                continue;
            }
            const std::string_view message(buffer, size);
            if (exchangeHost_ && message == ping_) {
                Transmit(pong_);
                sentReply_ = true;
            } else if (exchangeHost_ && sentReply_ && message == done_) {
                finished_ = true;
                return true;
            } else if (!exchangeHost_) {
                sawHost_ = sawHost_ || message == ready_;
                sawReply_ = sawReply_ || message == pong_;
            }
        }
        if (!exchangeHost_ && sawHost_ && sawReply_) {
            Transmit(done_);
            sentAcknowledgement_ = true;
            acknowledgementDeadline_ = now + 1s;
        }
        return false;
    }

    bool PollInput(InputState local) {
        if (!peer_ || OtherMember() != peer_) {
            throw std::runtime_error("The peer left the Steam input session.");
        }
        inputStarted_ = true;
        const auto packet = EncodeInput({nextSequence_++, local});
        // An unreliable packet may be dropped. Each subsequent frame carries the complete input state.
        send_(networking_, peer_, packet.data(), static_cast<std::uint32_t>(packet.size()), kUnreliableNoDelay, kInputChannel);

        bool received = false;
        for (int n = 0; n < 16; ++n) {
            std::uint32_t size = 0;
            if (!available_(networking_, &size, kInputChannel)) {
                break;
            }
            std::array<std::uint8_t, 1200> buffer{};
            SteamId sender = 0;
            if (!read_(networking_, buffer.data(), static_cast<std::uint32_t>(buffer.size()), &size, &sender, kInputChannel) ||
                sender != peer_ || size != InputPacket{}.size()) {
                continue;
            }
            InputPacket incoming{};
            std::copy_n(buffer.begin(), incoming.size(), incoming.begin());
            const auto now = RemoteInput::Clock::now();
            received = remoteInput_.Receive(incoming, now) || received;
        }
        return received;
    }

    bool PeerStillPresent() const {
        return peer_ && OtherMember() == peer_;
    }

    void SendRunPacket(const InputPacket& packet) {
        runStarted_ = true;
        if (!peer_ || !send_(networking_, peer_, packet.data(), static_cast<std::uint32_t>(packet.size()), kReliable, kRunChannel)) {
            throw std::runtime_error("Steam could not send the shared run packet.");
        }
    }

    std::optional<InputPacket> ReadRunPacket() {
        for (int attempt = 0; attempt < 16; ++attempt) {
            std::uint32_t size = 0;
            if (!available_(networking_, &size, kRunChannel)) {
                return std::nullopt;
            }
            std::array<std::uint8_t, 1200> buffer{};
            if (size > buffer.size()) {
                throw std::runtime_error("Steam received an oversized shared run packet.");
            }
            SteamId sender = 0;
            if (!read_(networking_, buffer.data(), static_cast<std::uint32_t>(buffer.size()), &size, &sender, kRunChannel) ||
                sender != peer_ || size != InputPacket{}.size()) {
                continue;
            }
            InputPacket packet{};
            std::copy_n(buffer.begin(), packet.size(), packet.begin());
            runStarted_ = true;
            return packet;
        }
        return std::nullopt;
    }

    InputState PeerInput() const {
        return remoteInput_.Current(RemoteInput::Clock::now());
    }

    std::optional<bool> PeerIsRelayed() const {
        PeerSessionState state{};
        const auto readState = library_.Get<bool (*)(void*, SteamId, PeerSessionState*)>(
            "SteamAPI_ISteamNetworking_GetP2PSessionState");
        if (!peer_ || !readState(networking_, peer_, &state) || !state.active) {
            return std::nullopt;
        }
        return state.relayed != 0;
    }

    void PumpCallbacks() const {
        library_.Get<void (*)()>("SteamAPI_RunCallbacks")();
    }

private:
    void EnsureExchangeReady() const {
        if (!lobby_ || exchangeDeadline_ != std::chrono::steady_clock::time_point{}) {
            throw std::runtime_error("A fresh lobby is required for the Steam P2P test.");
        }
    }

    void Transmit(std::string_view payload) const {
        if (!send_(networking_, peer_, payload.data(), static_cast<std::uint32_t>(payload.size()), kReliable, kChannel)) {
            throw std::runtime_error("Steam declined the test packet.");
        }
    }

    void* GetUserInterface(void* client, int user, int pipe, const char* exportName, const char* version) const {
        auto interfacePtr = library_.Get<void* (*)(void*, int, int, const char*)>(exportName)(client, user, pipe, version);
        if (!interfacePtr) {
            throw std::runtime_error(std::string("Steam did not expose ") + version);
        }
        return interfacePtr;
    }

    void Pump() const {
        PumpCallbacks();
        std::this_thread::sleep_for(25ms);
    }

    void EnsureLobbyIdle() const {
        if (lobbyRequest_ || lobby_) {
            throw std::runtime_error("A Steam lobby session is already open or pending.");
        }
    }

    void BeginLobbyRequest(ApiCall call, SteamId expected) {
        if (!call) {
            throw std::runtime_error("Steam rejected the lobby request.");
        }
        lobbyRequest_ = call;
        requestedLobby_ = expected;
        lobbyDeadline_ = std::chrono::steady_clock::now() + 15s;
    }

    void WaitForLobby() {
        while (!PollLobby()) {
            Pump();
        }
    }

    template <typename Result>
    std::optional<Result> ReadResult(int callbackId) const {
        const auto completed = library_.Get<bool (*)(void*, ApiCall, bool*)>("SteamAPI_ISteamUtils_IsAPICallCompleted");
        const auto get = library_.Get<bool (*)(void*, ApiCall, void*, int, int, bool*)>("SteamAPI_ISteamUtils_GetAPICallResult");
        bool failed = false;
        if (!completed(utils_, lobbyRequest_, &failed)) {
            return std::nullopt;
        }
        Result result{};
        if (failed || !get(utils_, lobbyRequest_, &result, sizeof(result), callbackId, &failed) || failed) {
            throw std::runtime_error("Steam returned a failed or incompatible lobby result.");
        }
        return result;
    }

    void VerifyProtocol() const {
        const auto data = library_.Get<const char* (*)(void*, SteamId, const char*)>(
            "SteamAPI_ISteamMatchmaking_GetLobbyData")(matchmaking_, lobby_, kProtocolKey);
        if (!data || std::string_view(data) != protocol_) {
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
    std::string protocol_;
    void* utils_ = nullptr;
    void* matchmaking_ = nullptr;
    void* networking_ = nullptr;
    void (*leaveLobby_)(void*, SteamId) = nullptr;
    bool (*closeChannel_)(void*, SteamId, int) = nullptr;
    SteamId localUser_ = 0;
    SteamId lobby_ = 0;
    SteamId peer_ = 0;
    ApiCall lobbyRequest_ = 0;
    SteamId requestedLobby_ = 0;
    std::chrono::steady_clock::time_point lobbyDeadline_{};
    bool (*available_)(void*, std::uint32_t*, int) = nullptr;
    bool (*read_)(void*, void*, std::uint32_t, std::uint32_t*, SteamId*, int) = nullptr;
    bool (*send_)(void*, SteamId, const void*, std::uint32_t, int, int) = nullptr;
    std::string ready_, ping_, pong_, done_;
    bool exchangeHost_ = false;
    bool sentReply_ = false;
    bool sawHost_ = false;
    bool sawReply_ = false;
    bool sentAcknowledgement_ = false;
    bool finished_ = false;
    std::chrono::steady_clock::time_point exchangeDeadline_{};
    std::chrono::steady_clock::time_point acknowledgementDeadline_{};
    bool inputStarted_ = false;
    bool runStarted_ = false;
    std::uint32_t nextSequence_ = 0;
    RemoteInput remoteInput_;
};
}  // namespace voidigo
