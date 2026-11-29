#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <limits>
#include <string_view>

#include "steam_session.hpp"

namespace {
// GameMaker YYC's value layout in Voidigo Steam build 12315348.
struct Value {
    union {
        double real;
        std::int64_t integer;
        const void* pointer;
    };
    std::uint32_t flags;
    std::uint32_t kind;
};
static_assert(sizeof(Value) == 16);

using KeyboardBuiltin = void (*)(Value*, void*, void*, int, Value*);
using Script = Value* (*)(void*, void*, Value*, int, Value**);
using Builtin = Value* (*)(void*, void*, Value*, int, int, Value**);
constexpr std::uint32_t kKindMask = 0x00FFFFFF;
constexpr std::uint32_t kString = 1;
constexpr std::uintptr_t kKeyboardHeld = 0x03567BF0;
constexpr std::uintptr_t kKeyboardPressed = 0x03567C30;
constexpr std::uintptr_t kKeyboardReleased = 0x03567CE0;
constexpr std::uintptr_t kCallBuiltin = 0x03526E80;
constexpr std::uintptr_t kLocalStart = 0x02C7D620;
constexpr std::uintptr_t kLoadSave = 0x00A3BA60;
constexpr std::uintptr_t kFindInstances = 0x035271D0;
constexpr std::uintptr_t kWorldReset = 0x00B77990;
constexpr std::uintptr_t kTitleStepScript = 0x007E1F70;
constexpr std::uintptr_t kRoomGoto = 0x035437B0;
constexpr std::uintptr_t kViewFollow = 0x005062B0;
constexpr std::uintptr_t kPlayerSpawn = 0x0002F100;
constexpr std::uintptr_t kGenerateWorld = 0x00C92D90;
constexpr std::uintptr_t kGameGlobalObject = 0x03D36BB0;
constexpr std::size_t kCoopEnabled = 0x946;
constexpr double kMultiplayerMenu = 1046;
std::uintptr_t imageBase = 0;
wchar_t logPath[MAX_PATH]{};
bool tracingLocalSave = false;
bool localWorldStarted = false;

void InitializeLogPath() {
    wchar_t path[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return;
    }
    wchar_t* lastSlash = std::wcsrchr(path, L'\\');
    if (lastSlash) {
        *lastSlash = L'\0';
        if (swprintf_s(logPath, L"%ls\\voidigo-coop-bridge-%lu.log", path, GetCurrentProcessId()) < 0) {
            logPath[0] = L'\0';
        }
    }
}

void Trace(const char* message) {
    static const bool initialized = [] {
        InitializeLogPath();
        return true;
    }();
    (void)initialized;
    if (!logPath[0]) {
        return;
    }
    FILE* file = nullptr;
    if (_wfopen_s(&file, logPath, L"ab") == 0) {
        std::fputs(message, file);
        std::fputc('\n', file);
        std::fclose(file);
    }
}

template <std::uintptr_t keyboardRva>
Value* MenuKeyboard(void* self, void* other, Value* result, int argc, Value** args) {
    *result = Value{};
    if (argc != 2 || !args || !args[1] || (args[1]->kind & kKindMask) != kString || !args[1]->pointer) {
        return result;
    }

    // A GameMaker string Value points to a reference whose first field is its UTF-8 buffer.
    const char* keyText = nullptr;
    char name[24]{};
    if (!ReadProcessMemory(GetCurrentProcess(), args[1]->pointer, &keyText, sizeof(keyText), nullptr) ||
        !keyText || !ReadProcessMemory(GetCurrentProcess(), keyText, name, sizeof(name) - 1, nullptr)) {
        return result;
    }
    struct Binding {
        std::string_view name;
        int keys[3];
    };
    constexpr Binding bindings[] = {
        {"select", {VK_RETURN, VK_SPACE, 'E'}},
        {"up", {VK_UP, 'W', 0}},
        {"down", {VK_DOWN, 'S', 0}},
        {"left", {VK_LEFT, 'A', 0}},
        {"right", {VK_RIGHT, 'D', 0}},
        {"pause", {VK_ESCAPE, 0, 0}},
    };
    for (const auto& binding : bindings) {
        if (binding.name != name) {
            continue;
        }
        static const bool traced = [] {
            Trace("The multiplayer menu is using Voidigo's local keyboard functions.");
            return true;
        }();
        (void)traced;
        const auto keyboard = reinterpret_cast<KeyboardBuiltin>(imageBase + keyboardRva);
        for (int key : binding.keys) {
            if (key != 0) {
                Value argument{};
                argument.real = key;
                keyboard(result, self, other, 1, &argument);
                if (result->real != 0) {
                    return result;
                }
            }
        }
        return result;
    }
    return result;
}

bool RedirectCall(std::uintptr_t image, std::uintptr_t callRva, std::uintptr_t originalRva, std::uintptr_t replacement) {
    auto* site = reinterpret_cast<unsigned char*>(image + callRva);
    MEMORY_BASIC_INFORMATION region{};
    if (VirtualQuery(site, &region, sizeof(region)) != sizeof(region) ||
        region.AllocationBase != reinterpret_cast<void*>(image) || region.State != MEM_COMMIT ||
        reinterpret_cast<std::uintptr_t>(site + 5) > reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize) {
        return false;
    }
    std::uint32_t displacement = 0;
    std::memcpy(&displacement, site + 1, sizeof(displacement));
    if (site[0] != 0xE8 || displacement != originalRva - (callRva + 5)) {
        return false;
    }
    const auto redirect = static_cast<std::uint32_t>(replacement - (image + callRva + 5));
    DWORD previous = 0;
    if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &previous)) {
        return false;
    }
    std::memcpy(site + 1, &redirect, sizeof(redirect));
    const BOOL flushed = FlushInstructionCache(GetCurrentProcess(), site, 5);
    DWORD unused = 0;
    const BOOL restored = VirtualProtect(site, 5, previous, &unused);
    return flushed && restored;
}

enum class SteamMode { None, Check, Host, Join, Invalid };

struct LaunchOptions {
    bool localTest = false;
    bool autoMenu = false;
    bool twoActors = false;
    int cameraSlot = -1;
    SteamMode steam = SteamMode::None;
    voidigo::SteamId lobby = 0;
    bool isolatedProfile = false;
};

bool HasIsolatedProfile() {
    wchar_t filename[MAX_PATH]{};
    const auto length = GetModuleFileNameW(nullptr, filename, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }
    auto* slash = std::wcsrchr(filename, L'\\');
    if (!slash) {
        return false;
    }
    const auto remaining = static_cast<std::size_t>(filename + MAX_PATH - (slash + 1));
    if (wcscpy_s(slash + 1, remaining, L"data.win") != 0) {
        return false;
    }
    const auto data = CreateFileW(filename, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (data == INVALID_HANDLE_VALUE) {
        return false;
    }
    const auto matches = [data](long offset, const char* expected) {
        LARGE_INTEGER seek{};
        seek.QuadPart = offset;
        char actual[7]{};
        DWORD read = 0;
        return SetFilePointerEx(data, seek, nullptr, FILE_BEGIN) &&
               ReadFile(data, actual, sizeof(actual), &read, nullptr) && read == sizeof(actual) &&
               std::memcmp(actual, expected, sizeof(actual)) == 0;
    };
    const bool isolated = matches(0x01A7C954, "vdgcdev") && matches(0x01A7C96C, "VdgcDev");
    CloseHandle(data);
    return isolated;
}

voidigo::SteamId ReadLobbyId(std::wstring_view value) {
    voidigo::SteamId id = 0;
    for (wchar_t digit : value) {
        if (digit < L'0' || digit > L'9') {
            return 0;
        }
        const auto number = static_cast<unsigned>(digit - L'0');
        if (id > ((std::numeric_limits<voidigo::SteamId>::max)() - number) / 10) {
            return 0;
        }
        id = id * 10 + number;
    }
    return id;
}

const LaunchOptions& Options() {
    static const LaunchOptions options = [] {
        LaunchOptions parsed;
        int count = 0;
        auto* args = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!args) {
            return parsed;
        }
        constexpr std::wstring_view joinPrefix = L"--voidigo-coop-join=";
        for (int i = 1; i < count; ++i) {
            const std::wstring_view arg(args[i]);
            SteamMode mode = SteamMode::None;
            if (arg == L"--voidigo-coop-local-test") {
                parsed.localTest = true;
            } else if (arg == L"--voidigo-coop-auto-menu") {
                parsed.autoMenu = true;
            } else if (arg == L"--voidigo-coop-two-actors") {
                parsed.twoActors = true;
            } else if (arg == L"--voidigo-coop-camera=0") {
                parsed.cameraSlot = 0;
            } else if (arg == L"--voidigo-coop-camera=1") {
                parsed.cameraSlot = 1;
            } else if (arg == L"--voidigo-coop-steam-check") {
                mode = SteamMode::Check;
            } else if (arg == L"--voidigo-coop-host") {
                mode = SteamMode::Host;
            } else if (arg.substr(0, joinPrefix.size()) == joinPrefix) {
                parsed.lobby = ReadLobbyId(arg.substr(joinPrefix.size()));
                mode = parsed.lobby ? SteamMode::Join : SteamMode::Invalid;
            }
            if (mode != SteamMode::None) {
                parsed.steam = parsed.steam == SteamMode::None ? mode : SteamMode::Invalid;
            }
        }
        LocalFree(args);
        if (parsed.localTest && parsed.steam != SteamMode::None) {
            parsed.steam = SteamMode::Invalid;
        }
        if (parsed.localTest || parsed.steam != SteamMode::None) {
            parsed.isolatedProfile = HasIsolatedProfile();
            if (!parsed.isolatedProfile) {
                Trace("Build a separate test profile with Prepare-Preview.ps1 -IsolatedProfile.");
            }
        }
        return parsed;
    }();
    return options;
}

Value* GameCoopFlag() {
    const auto* global = *reinterpret_cast<const std::uintptr_t* const*>(imageBase + kGameGlobalObject);
    if (!global) {
        return nullptr;
    }
    auto* fields = reinterpret_cast<Value*>(global[1]);
    if (fields) {
        return &fields[kCoopEnabled];
    }
    // The native scripts use the variable accessor when the dense field array is absent.
    const auto* vtable = reinterpret_cast<const std::uintptr_t*>(global[0]);
    using AccessVariable = Value* (__thiscall *)(const void*, int);
    return vtable ? reinterpret_cast<AccessVariable>(vtable[1])(global, static_cast<int>(kCoopEnabled)) : nullptr;
}

bool IsNumeric(const Value& value) {
    const auto kind = value.kind & kKindMask;
    return kind == 0 || kind == 13;
}

bool CoopIsEnabled() {
    const auto* coop = GameCoopFlag();
    if (!coop) {
        return false;
    }
    switch (coop->kind & kKindMask) {
        case 7: return static_cast<std::int32_t>(coop->integer) != 0;
        case 10: return coop->integer != 0;
        default: return IsNumeric(*coop) && coop->real > 0.5;
    }
}

void RequestTwoActors() {
    if (!Options().twoActors) {
        return;
    }
    auto* coop = GameCoopFlag();
    if (!coop) {
        Trace("Two-actor test could not resolve the original co-op setting.");
        return;
    }
    const auto kind = coop->kind & kKindMask;
    if (!IsNumeric(*coop) && kind != 5 && kind != 7 && kind != 10) {
        Trace("Two-actor test found an unexpected type for the original co-op setting.");
        return;
    }
    if (CoopIsEnabled()) {
        return;
    }
    // The original local co-op menu sets this flag and the native spawner reads it.
    *coop = Value{};
    coop->real = 1;
    Trace("Two-actor test enabled the native co-op spawn path.");
}

Value* GenerateLocalWorld(void* self, void* other, Value* result, int argc, Value** args) {
    if (localWorldStarted) {
        RequestTwoActors();
    }
    return reinterpret_cast<Script>(imageBase + kGenerateWorld)(self, other, result, argc, args);
}

Value* ObservePlayerSpawn(void* self, void* other, Value* result, int argc, Value** args) {
    const auto value = reinterpret_cast<Script>(imageBase + kPlayerSpawn)(self, other, result, argc, args);
    if (Options().twoActors && localWorldStarted && argc == 4 && args && args[2] && IsNumeric(*args[2])) {
        static bool seenZero = false;
        static bool seenOne = false;
        if (!seenZero && args[2]->real == 0) {
            Trace("The native player spawner returned for slot zero.");
            seenZero = true;
        } else if (!seenOne && args[2]->real == 1) {
            Trace("The native player spawner returned for slot one.");
            seenOne = true;
        }
    }
    return value;
}

Value* FollowLocalPlayer(void* self, void* other, Value* result, int argc, Value** args) {
    const auto follow = reinterpret_cast<Script>(imageBase + kViewFollow);
    const auto slot = Options().cameraSlot;
    if (slot < 0 || argc != 6 || !args || !localWorldStarted || !CoopIsEnabled()) {
        return follow(self, other, result, argc, args);
    }
    // The original function resolves and validates this index against its player instance array.
    Value selected{};
    selected.real = slot;
    Value* localArgs[6]{&selected, args[1], args[2], args[3], args[4], args[5]};
    static const bool traced = [] {
        Trace("Testing a player-local camera target in the co-op camera script.");
        return true;
    }();
    (void)traced;
    return follow(self, other, result, argc, localArgs);
}

Value* UpdateTitle(void* self, void* other, Value* result, int argc, Value** args) {
    const auto value = reinterpret_cast<Script>(imageBase + kTitleStepScript)(self, other, result, argc, args);
    const auto& options = Options();
    // Skip the UI only when explicitly requested as part of a diagnostic launch.
    static unsigned frames = 0;
    if (options.autoMenu && options.isolatedProfile && frames < 60 && ++frames == 60) {
        Trace("Opening the multiplayer test menu from the title screen.");
        Value room{};
        room.real = kMultiplayerMenu;
        Value ignored{};
        reinterpret_cast<KeyboardBuiltin>(imageBase + kRoomGoto)(&ignored, self, other, 1, &room);
    }
    return value;
}

std::int16_t RelativeAim(long cursor, long extent) {
    if (extent <= 0) {
        return 0;
    }
    const auto centered = static_cast<std::int64_t>(cursor) * 2 - extent;
    const auto scaled = centered * voidigo::kAimLimit / extent;
    return static_cast<std::int16_t>(std::clamp<std::int64_t>(scaled, -voidigo::kAimLimit, voidigo::kAimLimit));
}

voidigo::InputState ReadFocusedControls() {
    const HWND window = GetForegroundWindow();
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner != GetCurrentProcessId() || GetWindow(window, GW_OWNER)) {
        return {};
    }
    struct Binding {
        voidigo::Action action;
        int primary;
        int alternate = 0;
    };
    constexpr Binding bindings[] = {
        {voidigo::Action::Up, 'W', VK_UP},
        {voidigo::Action::Down, 'S', VK_DOWN},
        {voidigo::Action::Left, 'A', VK_LEFT},
        {voidigo::Action::Right, 'D', VK_RIGHT},
        {voidigo::Action::Fire, VK_LBUTTON},
        {voidigo::Action::Melee, VK_RBUTTON},
        {voidigo::Action::Dodge, VK_SPACE},
        {voidigo::Action::Sprint, VK_SHIFT},
        {voidigo::Action::Interact, 'E'},
        {voidigo::Action::Reload, 'R'},
        {voidigo::Action::Ability, 'Q'},
        {voidigo::Action::Map, VK_TAB},
    };
    voidigo::InputState state;
    const auto held = [](int key) { return key != 0 && (GetAsyncKeyState(key) & 0x8000) != 0; };
    for (const auto& binding : bindings) {
        if (held(binding.primary) || held(binding.alternate)) {
            state.buttons |= static_cast<std::uint16_t>(binding.action);
        }
    }
    RECT client{};
    POINT cursor{};
    if (GetClientRect(window, &client) && GetCursorPos(&cursor) && ScreenToClient(window, &cursor)) {
        state.aimX = RelativeAim(cursor.x, client.right);
        state.aimY = RelativeAim(cursor.y, client.bottom);
    }
    return state;
}

void UpdateSteamTest(const LaunchOptions& options) {
    // Ownership is kept out of DLL detach. Steam drops a disconnected client
    // if the player quits the game before the test's normal cleanup.
    static voidigo::SteamSession* session = nullptr;
    static bool finished = false;
    static bool exchanging = false;
    static bool transferReady = false;
    static bool receivedInput = false;
    static bool receivedAction = false;
    static voidigo::RemoteInput::Clock::time_point nextInput{};
    static voidigo::RemoteInput::Clock::time_point inputDeadline{};
    if (finished) {
        return;
    }
    try {
        if (options.steam == SteamMode::Invalid) {
            throw std::invalid_argument("Choose exactly one Steam test mode and use a decimal lobby ID.");
        }
        if (!session) {
            const char* protocol = options.steam == SteamMode::Check ? voidigo::kProtocolValue : voidigo::kGameInputProtocolValue;
            session = new voidigo::SteamSession(true, protocol);
            if (options.steam == SteamMode::Join) {
                session->BeginJoin(options.lobby);
            } else {
                session->BeginCreate(options.steam == SteamMode::Host ? voidigo::kFriendsOnly : voidigo::kPrivate);
            }
        }
        if (!session->PollLobby()) {
            return;
        }
        if (options.steam == SteamMode::Check) {
            session->VerifySingleMember();
            Trace("Voidigo in-game Steam test verified a private two-slot lobby.");
        } else {
            if (!exchanging) {
                session->BeginExchange(options.steam == SteamMode::Host);
                char message[112]{};
                std::snprintf(message, sizeof(message), "Steam lobby %llu. Waiting up to 90 seconds for the peer test.",
                              static_cast<unsigned long long>(session->LobbyId()));
                Trace(message);
                exchanging = true;
            }
            const auto now = voidigo::RemoteInput::Clock::now();
            if (!transferReady) {
                if (!session->PollExchange()) {
                    return;
                }
                Trace("Voidigo in-game Steam peer exchange completed.");
                const auto relayed = session->PeerIsRelayed();
                if (relayed.has_value()) {
                    Trace(*relayed ? "Steam reports a relay route." : "Steam reports a direct route.");
                }
                inputDeadline = now + std::chrono::seconds(15);
                transferReady = true;
            }
            if (now < inputDeadline && (!receivedInput || session->PeerStillPresent())) {
                if (now >= nextInput) {
                    nextInput = now + std::chrono::milliseconds(16);
                    if (session->PollInput(ReadFocusedControls()) && !receivedInput) {
                        Trace("Received a valid keyboard and aim frame from the other Steam player.");
                        receivedInput = true;
                    }
                    if (!receivedAction && session->PeerInput().buttons != 0) {
                        Trace("Received a keyboard action from the other Steam player.");
                        receivedAction = true;
                    }
                }
                return;
            }
            Trace(receivedInput ? "Steam input transport test completed." : "Steam input transport test received no frames.");
        }
    } catch (const std::exception& error) {
        Trace(error.what());
    }
    delete session;
    session = nullptr;
    finished = true;
}

Value* CheckLocalTest(void* self, void* other, Value* result, int argc, int index, Value** args) {
    const auto& options = Options();
    if (options.isolatedProfile && options.steam != SteamMode::None) {
        UpdateSteamTest(options);
        *result = Value{};
        return result;
    }
    static unsigned frames = 0;
    if (options.isolatedProfile && options.localTest && frames < 30 && ++frames == 30) {
        Trace("Requesting Local Test through the game's Space shortcut.");
        *result = Value{};
        result->real = 1;
        return result;
    }
    return reinterpret_cast<Builtin>(imageBase + kCallBuiltin)(self, other, result, argc, index, args);
}

Value* StartLocalTest(void* self, void* other, Value* result, int argc, Value** args) {
    Trace("Local Test entered dp_start.");
    const auto value = reinterpret_cast<Script>(imageBase + kLocalStart)(self, other, result, argc, args);
    Trace("Local Test returned from dp_start.");
    return value;
}

Value* LoadLocalTest(void* self, void* other, Value* result, int argc, Value** args) {
    Trace("Local Test entered scr_save_file_load.");
    tracingLocalSave = true;
    const auto value = reinterpret_cast<Script>(imageBase + kLoadSave)(self, other, result, argc, args);
    tracingLocalSave = false;
    Trace("Local Test returned from scr_save_file_load.");
    if (Options().isolatedProfile && Options().localTest) {
        Trace("Local Test is applying the ordinary save menu's world reset.");
        Value resetResult{};
        resetResult.kind = 5;
        localWorldStarted = true;
        RequestTwoActors();
        reinterpret_cast<Script>(imageBase + kWorldReset)(self, other, &resetResult, 0, nullptr);
        Trace("Local Test returned from scr_world_reset.");
    }
    return value;
}

int FindSaveInstances(void* iterator, void** self, void** other, int object) {
    using FindInstances = int (*)(void*, void**, void**, int);
    const int count = reinterpret_cast<FindInstances>(imageBase + kFindInstances)(iterator, self, other, object);
    if (tracingLocalSave) {
        char message[96]{};
        std::snprintf(message, sizeof(message), "Local Test save loader found %d obj_save_file instances.", count);
        Trace(message);
    }
    return count;
}

void InstallMenuInput() {
    imageBase = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    RedirectCall(imageBase, 0x0063A161, 0x02C7FE00, reinterpret_cast<std::uintptr_t>(&MenuKeyboard<kKeyboardHeld>));
    RedirectCall(imageBase, 0x0063A1FE, 0x02C800D0, reinterpret_cast<std::uintptr_t>(&MenuKeyboard<kKeyboardPressed>));
    RedirectCall(imageBase, 0x0063A2B8, 0x02C804A0, reinterpret_cast<std::uintptr_t>(&MenuKeyboard<kKeyboardReleased>));
    RedirectCall(imageBase, 0x02D1C501, kCallBuiltin, reinterpret_cast<std::uintptr_t>(&CheckLocalTest));
    RedirectCall(imageBase, 0x02D1C609, kLocalStart, reinterpret_cast<std::uintptr_t>(&StartLocalTest));
    RedirectCall(imageBase, 0x02D1C661, kLoadSave, reinterpret_cast<std::uintptr_t>(&LoadLocalTest));
    RedirectCall(imageBase, 0x00A3BAF4, kFindInstances, reinterpret_cast<std::uintptr_t>(&FindSaveInstances));
    RedirectCall(imageBase, 0x02EBEA8C, kTitleStepScript, reinterpret_cast<std::uintptr_t>(&UpdateTitle));
    RedirectCall(imageBase, 0x004F6185, kViewFollow, reinterpret_cast<std::uintptr_t>(&FollowLocalPlayer));
    RedirectCall(imageBase, 0x00C95913, kPlayerSpawn, reinterpret_cast<std::uintptr_t>(&ObservePlayerSpawn));
    RedirectCall(imageBase, 0x02D786E8, kGenerateWorld, reinterpret_cast<std::uintptr_t>(&GenerateLocalWorld));
}
}  // namespace

extern "C" double __cdecl gmonitor_stub() {
    return 0.0;
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        // The retail game loads GMonitor without calling its stub.
        InstallMenuInput();
    }
    return TRUE;
}
