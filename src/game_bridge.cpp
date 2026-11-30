#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <limits>
#include <random>
#include <string_view>

#include "shared_run.hpp"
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
constexpr std::uintptr_t kNextInstance = 0x03527510;
constexpr std::uintptr_t kEndInstanceSearch = 0x03527100;
constexpr std::uintptr_t kWorldReset = 0x00B77990;
constexpr std::uintptr_t kTitleStepScript = 0x007E1F70;
constexpr std::uintptr_t kRoomGoto = 0x035437B0;
constexpr std::uintptr_t kCreateString = 0x03527600;
constexpr std::uintptr_t kViewFollow = 0x005062B0;
constexpr std::uintptr_t kPlayerSpawn = 0x0002F100;
constexpr std::uintptr_t kGenerateWorld = 0x00C92D90;
constexpr std::uintptr_t kUpdateNetcode = 0x02C7F120;
constexpr std::uintptr_t kPlayerReset = 0x023B4110;
constexpr std::uintptr_t kWorldGotoOrder = 0x00B75FB0;
constexpr std::uintptr_t kPortalOrderArguments = 0x038CB910;
constexpr std::uintptr_t kAreaGetSeed = 0x00D961E0;
constexpr std::uintptr_t kReadInstanceArray = 0x0353C9A0;
constexpr std::uintptr_t kGotoArea = 0x00D2A070;
constexpr std::uintptr_t kPassageMode = 0x03C0A4D0;
constexpr std::uintptr_t kRandomSetSeedIndex = 0x03C7D8D8;
constexpr std::uintptr_t kControlLogic = 0x00530730;
constexpr std::uintptr_t kControlAim = 0x00538E10;
constexpr std::uintptr_t kValueIsTrue = 0x03528190;
constexpr std::uintptr_t kPlayerOnDodge = 0x003F56A0;
constexpr std::uintptr_t kCoopRebound = 0x028ED6D0;
constexpr std::uintptr_t kWritableArrayItem = 0x03527E40;
constexpr std::uintptr_t kReadArrayItem = 0x00005E80;
constexpr std::uintptr_t kFindInstanceById = 0x03520CE0;
constexpr std::uintptr_t kReadBuiltinVariable = 0x0353BD90;
constexpr std::uintptr_t kBuiltinXIndex = 0x03C6A79C;
constexpr std::uintptr_t kGameGlobalObject = 0x03D36BB0;
constexpr std::size_t kCoopEnabled = 0x946;
constexpr std::size_t kPlayerInstances = 0x2CCF;
constexpr std::size_t kSpawnPlayerSlot = 0x2D54;
constexpr std::size_t kWorldRunSeed = 0x1AE3;
constexpr std::size_t kWorldIndex = 0x4367;
constexpr double kMultiplayerMenu = 1046;
std::uintptr_t imageBase = 0;
wchar_t logPath[MAX_PATH]{};
bool tracingLocalSave = false;
bool localWorldStarted = false;
bool combatWorldRequested = false;
bool firstCombatAreaGenerated = false;
double observedAreaSeed = 0;
double startingArea = -1;
double startingWorld = -1;
unsigned campFrames = 0;
bool steamMovementRun = false;
voidigo::InputState peerControls{};
std::uint32_t sharedSeed = 0;
int sharedLocalSlot = -1;
voidigo::RunInputs sharedInputs;
std::array<voidigo::InputState, 2> sharedFrame{};
std::array<voidigo::InputState, 2> previousSharedFrame{};
std::optional<voidigo::RunCheckpoint> peerCheckpoint;
const voidigo::InputState* currentAim = nullptr;
int currentAimSlot = -1;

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
    bool combatTest = false;
    bool movementTest = false;
    bool dodgeTest = false;
    bool aimTest = false;
    bool steamMenu = false;
    bool hostMovementTest = false;
    bool sharedRun = false;
    int replayPlayer = -1;
    std::uint32_t replaySeed = 0;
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
        constexpr std::wstring_view seedPrefix = L"--voidigo-coop-seed=";
        for (int i = 1; i < count; ++i) {
            const std::wstring_view arg(args[i]);
            SteamMode mode = SteamMode::None;
            if (arg == L"--voidigo-coop-local-test") {
                parsed.localTest = true;
            } else if (arg == L"--voidigo-coop-auto-menu") {
                parsed.autoMenu = true;
            } else if (arg == L"--voidigo-coop-two-actors") {
                parsed.twoActors = true;
            } else if (arg == L"--voidigo-coop-combat-test") {
                parsed.combatTest = true;
            } else if (arg == L"--voidigo-coop-movement-test") {
                parsed.movementTest = true;
            } else if (arg == L"--voidigo-coop-dodge-test") {
                parsed.movementTest = true;
                parsed.dodgeTest = true;
            } else if (arg == L"--voidigo-coop-aim-test") {
                parsed.aimTest = true;
            } else if (arg == L"--voidigo-coop-steam-menu") {
                parsed.steamMenu = true;
            } else if (arg == L"--voidigo-coop-host-movement-test") {
                parsed.hostMovementTest = true;
            } else if (arg == L"--voidigo-coop-shared-run") {
                parsed.sharedRun = true;
            } else if (arg == L"--voidigo-coop-replay-player=0") {
                parsed.replayPlayer = 0;
            } else if (arg == L"--voidigo-coop-replay-player=1") {
                parsed.replayPlayer = 1;
            } else if (arg.substr(0, seedPrefix.size()) == seedPrefix) {
                const auto seed = ReadLobbyId(arg.substr(seedPrefix.size()));
                if (seed == 0 || seed > std::numeric_limits<std::int32_t>::max()) {
                    Trace("Choose a replay seed from 1 through 2147483647.");
                } else {
                    parsed.replaySeed = static_cast<std::uint32_t>(seed);
                }
            } else if (arg == L"+connect_lobby" && i + 1 < count) {
                parsed.lobby = ReadLobbyId(args[++i]);
                parsed.steamMenu = true;
                mode = parsed.lobby ? SteamMode::Join : SteamMode::Invalid;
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
        if (parsed.replayPlayer >= 0) {
            if (parsed.replaySeed && !parsed.sharedRun && parsed.steam == SteamMode::None && !parsed.steamMenu) {
                parsed.localTest = true;
                parsed.autoMenu = true;
                parsed.twoActors = true;
                parsed.combatTest = true;
            } else {
                Trace("Run a local replay with a seed and without Steam session options.");
                parsed.replayPlayer = -1;
            }
        }
        if (parsed.hostMovementTest || parsed.sharedRun) {
            parsed.steamMenu = true;
            parsed.twoActors = true;
            parsed.combatTest = true;
            if (parsed.cameraSlot < 0) {
                parsed.cameraSlot = 0;
            }
        }
        if (parsed.localTest && parsed.steam != SteamMode::None) {
            parsed.steam = SteamMode::Invalid;
        }
        if (parsed.steamMenu && parsed.localTest) {
            parsed.steamMenu = false;
            parsed.steam = SteamMode::Invalid;
        }
        parsed.autoMenu = parsed.autoMenu || parsed.steamMenu;
        if (parsed.localTest || parsed.steam != SteamMode::None || parsed.steamMenu) {
            parsed.isolatedProfile = HasIsolatedProfile();
            if (!parsed.isolatedProfile) {
                Trace("Build a separate test profile with Prepare-Preview.ps1 -IsolatedProfile.");
            }
        }
        return parsed;
    }();
    return options;
}

std::atomic<voidigo::SteamId> acceptedLobby{0};
const char* inviteMenuText = "[I] INVITE FRIEND  |  ACCEPT INVITES IN STEAM";

// The shipped Win32 Steamworks library uses three CCallbackBase virtual methods,
// then a byte of flags and an integer callback ID. Keep the listener for the game process lifetime.
class LobbyJoinCallback {
public:
    virtual void Run(void* payload) {
        voidigo::SteamId lobby = 0;
        std::memcpy(&lobby, payload, sizeof(lobby));
        acceptedLobby.store(lobby);
    }
    virtual void Run(void* payload, bool failed, voidigo::ApiCall) {
        if (!failed) {
            Run(payload);
        }
    }
    virtual int GetCallbackSizeBytes() { return 16; }  // Lobby Steam ID followed by friend's Steam ID.

    std::uint8_t flags = 0;
    int callbackId = 0;
};
static_assert(sizeof(LobbyJoinCallback) == 12);

void ObserveSteamInvites() {
    static LobbyJoinCallback listener;
    static const bool registered = [] {
        try {
            const voidigo::SteamLibrary library(true);
            constexpr int gameLobbyJoinRequested = 333;
            library.Get<void (*)(LobbyJoinCallback*, int)>("SteamAPI_RegisterCallback")(&listener, gameLobbyJoinRequested);
            Trace("Listening for Steam lobby invites in the multiplayer menu.");
            return true;
        } catch (const std::exception& error) {
            Trace(error.what());
            return false;
        }
    }();
    (void)registered;
}

void MultiplayerMenuHint(Value* result, const char* original) {
    const auto& options = Options();
    using CreateString = void (*)(Value*, const char*);
    reinterpret_cast<CreateString>(imageBase + kCreateString)(result,
        options.isolatedProfile && options.steamMenu ? inviteMenuText : original);
}

Value* InstanceVariable(const void* instance, std::size_t index) {
    if (!instance) {
        return nullptr;
    }
    const auto* object = static_cast<const std::uintptr_t*>(instance);
    auto* fields = reinterpret_cast<Value*>(object[1]);
    if (fields) {
        return &fields[index];
    }
    // The native scripts use the variable accessor when the dense field array is absent.
    const auto* vtable = reinterpret_cast<const std::uintptr_t*>(object[0]);
    using AccessVariable = Value* (__thiscall *)(const void*, int);
    return vtable ? reinterpret_cast<AccessVariable>(vtable[1])(instance, static_cast<int>(index)) : nullptr;
}

Value* GlobalVariable(std::size_t index) {
    const auto* global = *reinterpret_cast<const void* const*>(imageBase + kGameGlobalObject);
    return InstanceVariable(global, index);
}

bool IsNumeric(const Value& value) {
    const auto kind = value.kind & kKindMask;
    return kind == 0 || kind == 13;
}

std::optional<double> ReadNumber(const Value* value) {
    if (!value) {
        return std::nullopt;
    }
    switch (value->kind & kKindMask) {
        case 0:
        case 13: return std::isfinite(value->real) ? std::optional<double>(value->real) : std::nullopt;
        case 7: return static_cast<std::int32_t>(value->integer);
        case 10: return static_cast<double>(value->integer);
        default: return std::nullopt;
    }
}

std::uint32_t ReplaySeed() {
    const auto& options = Options();
    if (sharedLocalSlot >= 0) {
        return sharedSeed;
    }
    return options.isolatedProfile && options.localTest ? options.replaySeed : 0;
}

Value* RandomizeWorldSeed(void* self, void* other, Value* result, int argc, int index, Value** args) {
    const auto builtin = reinterpret_cast<Builtin>(imageBase + kCallBuiltin);
    const auto seed = ReplaySeed();
    if (!seed) {
        return builtin(self, other, result, argc, index, args);
    }
    Value supplied{};
    supplied.real = seed;
    Value* seedArg[] = {&supplied};
    const auto setter = *reinterpret_cast<const int*>(imageBase + kRandomSetSeedIndex);
    builtin(self, other, result, 1, setter, seedArg);
    // scr_randomize_seed then copies this result into the same globals used by area generation.
    *result = supplied;
    char message[72]{};
    std::snprintf(message, sizeof(message), "Set Voidigo's run seed to %lu.", static_cast<unsigned long>(seed));
    Trace(message);
    return result;
}

Value* ObserveAreaSeed(void* self, void* other, Value* result, int argc, Value** args) {
    const auto value = reinterpret_cast<Script>(imageBase + kAreaGetSeed)(self, other, result, argc, args);
    const auto replaySeed = ReplaySeed();
    if (replaySeed && combatWorldRequested) {
        const auto seed = ReadNumber(value);
        const auto world = ReadNumber(GlobalVariable(kWorldIndex));
        const auto runSeed = ReadNumber(GlobalVariable(kWorldRunSeed));
        if (seed && world && runSeed) {
            // scr_gen_goto_area writes the destination to obj_areas before generating the tiles.
            using ReadInstanceArray = bool (*)(int, int, int, Value*);
            constexpr int areaController = 55;
            constexpr int areaIndex = 0xA88;
            Value roomId{};
            const auto read = reinterpret_cast<ReadInstanceArray>(imageBase + kReadInstanceArray);
            const auto area = read(areaController, areaIndex, std::numeric_limits<int>::min(), &roomId)
                ? ReadNumber(&roomId) : std::nullopt;
            double usedSeed = *seed;
            if (!firstCombatAreaGenerated) {
                startingArea = area.value_or(-1);
                startingWorld = *world;
                usedSeed = replaySeed;
                firstCombatAreaGenerated = true;
            } else if (area && *area >= 0 && *area <= 2147483647 && *world >= 0 && *world <= 2147483647) {
                usedSeed = *area == startingArea && *world == startingWorld ? replaySeed :
                    voidigo::SeedForArea(replaySeed, static_cast<std::uint32_t>(*world), static_cast<std::uint32_t>(*area));
            }
            *value = Value{};
            value->real = usedSeed;
            observedAreaSeed = usedSeed;
            char message[155]{};
            std::snprintf(message, sizeof(message), "Combat world %.0f generated with area seed %.0f (run seed %.0f, area %.0f).",
                          *world, usedSeed, *runSeed, area.value_or(-1));
            Trace(message);
        }
    }
    return value;
}

int PlayerSlot(const Value* value) {
    if (!value) {
        return -1;
    }
    const auto kind = value->kind & kKindMask;
    if (IsNumeric(*value) && (value->real == 0 || value->real == 1)) {
        return static_cast<int>(value->real);
    }
    if ((kind == 7 || kind == 10) && (value->integer == 0 || value->integer == 1)) {
        return static_cast<int>(value->integer);
    }
    return -1;
}

bool CoopIsEnabled() {
    const auto* coop = GlobalVariable(kCoopEnabled);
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
    auto* coop = GlobalVariable(kCoopEnabled);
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

void UpdateSteamTest();
bool AdvanceSharedFrame(void* self, void* other);

Value* UpdateLocalWorld(void* self, void* other, Value* result, int argc, Value** args) {
    const auto value = reinterpret_cast<Script>(imageBase + kUpdateNetcode)(self, other, result, argc, args);
    if (sharedLocalSlot >= 0 && localWorldStarted && !AdvanceSharedFrame(self, other)) {
        return value;
    }
    if (steamMovementRun && localWorldStarted) {
        UpdateSteamTest();
    }
    if (localWorldStarted && Options().twoActors && Options().combatTest && campFrames < 120 && ++campFrames == 120) {
        combatWorldRequested = true;
        firstCombatAreaGenerated = false;
        observedAreaSeed = 0;
        Trace("Entering a combat run through the native co-op portal transition.");
        RequestTwoActors();
        Value ignored{};
        ignored.kind = 5;
        reinterpret_cast<Script>(imageBase + kPlayerReset)(self, other, &ignored, 0, nullptr);
        auto* const* portal = reinterpret_cast<Value* const*>(imageBase + kPortalOrderArguments);
        Value* portalArgs[] = {portal[0], portal[1]};
        ignored = Value{};
        ignored.kind = 5;
        reinterpret_cast<Script>(imageBase + kWorldGotoOrder)(self, other, &ignored, 2, portalArgs);
        Trace("The native co-op portal transition returned.");
    }
    return value;
}

Value* ObservePlayerSpawn(void* self, void* other, Value* result, int argc, Value** args) {
    int slot = -1;
    if (Options().twoActors && localWorldStarted) {
        slot = PlayerSlot(GlobalVariable(kSpawnPlayerSlot));
    }
    const auto value = reinterpret_cast<Script>(imageBase + kPlayerSpawn)(self, other, result, argc, args);
    if (slot >= 0) {
        static bool seen[2][2]{};
        auto& first = seen[combatWorldRequested][slot];
        if (!first) {
            char message[90]{};
            std::snprintf(message, sizeof(message), "The native player spawner returned for slot %d in %s.",
                          slot, combatWorldRequested ? "the combat run" : "camp");
            Trace(message);
            first = true;
        }
    }
    return value;
}

bool ApplyControls(void* controls, int slot, const voidigo::InputState& input, const voidigo::InputState* previous = nullptr) {
    // Per-player fields populated by scr_ctrls_logic, with direction fields first for the movement-only test.
    constexpr struct {
        std::size_t variable;
        voidigo::Action action;
        bool pressed = false;
    } bindings[] = {
        {0x1922, voidigo::Action::Left},
        {0x357F, voidigo::Action::Right},
        {0x3DA3, voidigo::Action::Up},
        {0x0D3D, voidigo::Action::Down},
        {0x3770, voidigo::Action::Fire},
        {0x3784, voidigo::Action::Fire, true},
        {0x1B2F, voidigo::Action::Melee},
        {0x1B64, voidigo::Action::Melee, true},
        {0x34E3, voidigo::Action::Reload},
        {0x3523, voidigo::Action::Reload, true},
        {0x0D23, voidigo::Action::Dodge},
        {0x0D21, voidigo::Action::Dodge, true},
        {0x391B, voidigo::Action::Sprint},
        {0x391C, voidigo::Action::Sprint, true},
        {0x42D4, voidigo::Action::Ability, true},  // The shipped Q binding switches weapons.
        {0x3DDA, voidigo::Action::Interact},
        {0x3DD9, voidigo::Action::Interact, true},
        {0x07F8, voidigo::Action::Map, true},
    };
    using ArrayItem = Value* (*)(Value*, int);
    const auto arrayItem = reinterpret_cast<ArrayItem>(imageBase + kWritableArrayItem);
    const auto count = previous ? std::size(bindings) : 4;
    Value* items[std::size(bindings)]{};
    for (std::size_t i = 0; i < count; ++i) {
        auto* array = InstanceVariable(controls, bindings[i].variable);
        if (!array || (array->kind & kKindMask) != 2 || !array->pointer) {
            return false;
        }
        items[i] = arrayItem(array, slot);
        if (!items[i] || !IsNumeric(*items[i])) {
            return false;
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto mask = static_cast<std::uint16_t>(bindings[i].action);
        const bool held = (input.buttons & mask) != 0;
        const bool wasHeld = previous && (previous->buttons & mask) != 0;
        *items[i] = Value{};
        items[i]->real = held && (!bindings[i].pressed || !wasHeld);
    }
    return true;
}

struct ActorPosition {
    int id = 0;
    double x = 0;
    double y = 0;
    const void* instance = nullptr;
};

ActorPosition ReadActorPosition(int slot) {
    auto* players = GlobalVariable(kPlayerInstances);
    if (!players || (players->kind & kKindMask) != 2 || !players->pointer) {
        return {};
    }
    using ReadArrayItem = const Value* (__thiscall *)(Value*, int);
    const auto value = ReadNumber(reinterpret_cast<ReadArrayItem>(imageBase + kReadArrayItem)(players, slot));
    // GameMaker distinguishes instance IDs from object indices at 100000.
    if (!value || *value < 100000 || *value > std::numeric_limits<int>::max()) {
        return {};
    }
    const auto id = static_cast<int>(*value);
    using FindInstance = const void* (*)(int);
    const auto* actor = reinterpret_cast<FindInstance>(imageBase + kFindInstanceById)(id);
    if (!actor) {
        return {};
    }
    using ReadBuiltinVariable = bool (*)(const void*, int, int, Value*);
    const auto read = reinterpret_cast<ReadBuiltinVariable>(imageBase + kReadBuiltinVariable);
    constexpr std::uintptr_t kBuiltinYIndex = 0x03C6A7A4;
    constexpr int arrayIndex = std::numeric_limits<int>::min();
    const auto xIndex = *reinterpret_cast<const int*>(imageBase + kBuiltinXIndex);
    const auto yIndex = *reinterpret_cast<const int*>(imageBase + kBuiltinYIndex);
    Value x{};
    Value y{};
    if (!read(actor, xIndex, arrayIndex, &x) || !read(actor, yIndex, arrayIndex, &y) || !IsNumeric(x) ||
        !IsNumeric(y) || !std::isfinite(x.real) || !std::isfinite(y.real)) {
        return {};
    }
    return {id, x.real, y.real, actor};
}

Value* ObservePlayerDodge(void* self, void* other, Value* result, int argc, Value** args) {
    if (Options().dodgeTest && localWorldStarted && combatWorldRequested && self == ReadActorPosition(1).instance) {
        static const bool observed = [] {
            Trace("Slot 1 entered Voidigo's native dodge event.");
            return true;
        }();
        (void)observed;
    }
    return reinterpret_cast<Script>(imageBase + kPlayerOnDodge)(self, other, result, argc, args);
}

Value* UpdatePlayerAim(void* self, void* other, Value* result, int argc, Value** args) {
    const auto aim = reinterpret_cast<Script>(imageBase + kControlAim);
    const auto slot = argc == 1 && args ? PlayerSlot(args[0]) : -1;
    if (slot < 0 || !combatWorldRequested || !CoopIsEnabled() || (sharedLocalSlot < 0 && !Options().aimTest)) {
        return aim(self, other, result, argc, args);
    }
    constexpr voidigo::InputState testAim[]{{0, voidigo::kAimLimit, 0}, {0, 0, -voidigo::kAimLimit}};
    // The local controller link may be empty when the shared run supplies a slot instead of a device.
    constexpr std::size_t kControlActor = 0x12B6;
    auto* actorIds = InstanceVariable(self, kControlActor);
    const auto actor = ReadActorPosition(slot);
    Value* actorEntry = nullptr;
    Value previousActor{};
    if (actor.id && actorIds && (actorIds->kind & kKindMask) == 2 && actorIds->pointer) {
        using ArrayItem = Value* (*)(Value*, int);
        auto* entry = reinterpret_cast<ArrayItem>(imageBase + kWritableArrayItem)(actorIds, slot);
        if (entry && (ReadNumber(entry) || (entry->kind & kKindMask) == 5)) {
            actorEntry = entry;
            previousActor = *entry;
            *entry = Value{};
            entry->real = actor.id;
        }
    }
    if (!actorEntry) {
        return aim(self, other, result, argc, args);
    }
    currentAim = sharedLocalSlot >= 0 ? &sharedFrame[slot] : &testAim[slot];
    currentAimSlot = slot;
    const auto value = aim(self, other, result, argc, args);
    *actorEntry = previousActor;
    currentAim = nullptr;
    currentAimSlot = -1;
    return value;
}

template <bool useStick>
bool AimMode(Value* flag) {
    if (currentAim && IsNumeric(*flag)) {
        // The script reuses these booleans later, so route this slot consistently through the native stick aim path.
        *flag = Value{};
        flag->real = useStick;
        return useStick;
    }
    return reinterpret_cast<bool (*)(Value*)>(imageBase + kValueIsTrue)(flag);
}

template <bool horizontal>
Value* AimAxis(void* self, void* other, Value* result, int argc, int index, Value** args) {
    if (!currentAim) {
        return reinterpret_cast<Builtin>(imageBase + kCallBuiltin)(self, other, result, argc, index, args);
    }
    *result = Value{};
    result->real = static_cast<double>(horizontal ? currentAim->aimX : currentAim->aimY) / voidigo::kAimLimit;
    if (Options().aimTest && result->real != 0 && currentAimSlot == (horizontal ? 0 : 1)) {
        static const bool observed = [] {
            Trace(horizontal ? "Slot 0 read its test aim through Voidigo's native right-stick path."
                             : "Slot 1 read its test aim through Voidigo's native right-stick path.");
            return true;
        }();
        (void)observed;
    }
    return result;
}

Value* UpdatePlayerMovement(void* self, void* other, Value* result, int argc, Value** args) {
    const auto value = reinterpret_cast<Script>(imageBase + kControlLogic)(self, other, result, argc, args);
    const auto slot = argc == 1 && args ? PlayerSlot(args[0]) : -1;
    if (sharedLocalSlot >= 0 && localWorldStarted && slot >= 0) {
        if (!ApplyControls(self, slot, sharedFrame[slot], &previousSharedFrame[slot])) {
            // Some transitions construct the direction arrays before the action arrays.
            ApplyControls(self, slot, sharedFrame[slot]);
        }
        return value;
    }
    if (!combatWorldRequested || slot != 1 || !CoopIsEnabled()) {
        return value;
    }
    if (steamMovementRun) {
        constexpr auto movementButtons = static_cast<std::uint16_t>(voidigo::Action::Left) |
            static_cast<std::uint16_t>(voidigo::Action::Right) | static_cast<std::uint16_t>(voidigo::Action::Up) |
            static_cast<std::uint16_t>(voidigo::Action::Down);
        static bool loggedMovement = false;
        const bool applied = ApplyControls(self, 1, peerControls);
        if (!loggedMovement && (peerControls.buttons & movementButtons) != 0 && applied) {
            Trace("Applied Steam movement input to slot 1 in the combat run.");
            loggedMovement = true;
        }
        return value;
    }
    if (!Options().movementTest) {
        return value;
    }
    static unsigned frames = 0;
    static ActorPosition start[2]{};
    static voidigo::InputState previous{};
    if (frames >= 181) {
        return value;
    }
    ++frames;
    if (frames <= 120) {
        return value;
    }
    voidigo::InputState input;
    if (frames < 181) {
        input.buttons = static_cast<std::uint16_t>(voidigo::Action::Right);
    }
    const bool dodgeTest = Options().dodgeTest;
    if (dodgeTest && frames >= 140 && frames < 145) {
        input.buttons |= static_cast<std::uint16_t>(voidigo::Action::Dodge);
    }
    const bool applied = ApplyControls(self, 1, input, dodgeTest ? &previous : nullptr);
    previous = input;
    if (dodgeTest && frames == 140) {
        Trace(applied ? "Wrote slot 1's dodge press into the native action arrays."
                      : "Slot 1's native action arrays were unavailable for the dodge test.");
    }
    if (frames == 121) {
        start[0] = ReadActorPosition(0);
        start[1] = ReadActorPosition(1);
        if (ReplaySeed() && start[0].id && start[1].id) {
            char message[126]{};
            std::snprintf(message, sizeof(message), "Replay start positions: (%.3f, %.3f) and (%.3f, %.3f).",
                          start[0].x, start[0].y, start[1].x, start[1].y);
            Trace(message);
        }
        Trace(applied ? "Wrote test movement into slot one's native direction arrays."
                      : "Slot one's native direction arrays were unavailable for the movement test.");
    } else if (frames == 181) {
        const auto first = ReadActorPosition(0);
        const auto second = ReadActorPosition(1);
        if (start[0].id && start[1].id && first.id == start[0].id && second.id == start[1].id && first.id != second.id) {
            char message[110]{};
            std::snprintf(message, sizeof(message), "Test movement world X displacement: slot 0 %+.2f, slot 1 %+.2f.",
                          first.x - start[0].x, second.x - start[1].x);
            Trace(message);
            if (ReplaySeed()) {
                char positions[126]{};
                std::snprintf(positions, sizeof(positions), "Replay end positions: (%.3f, %.3f) and (%.3f, %.3f).",
                              first.x, first.y, second.x, second.y);
                Trace(positions);
            }
        } else {
            Trace("Could not sample both player positions throughout the movement test.");
        }
        Trace(applied ? "Cleared slot one's test movement." : "Could not clear slot one's test movement.");
    }
    return value;
}

Value* FollowLocalPlayer(void* self, void* other, Value* result, int argc, Value** args) {
    const auto follow = reinterpret_cast<Script>(imageBase + kViewFollow);
    const auto slot = sharedLocalSlot >= 0 ? sharedLocalSlot : Options().cameraSlot;
    if (slot < 0 || argc != 6 || !args || !localWorldStarted || !CoopIsEnabled()) {
        return follow(self, other, result, argc, args);
    }
    const auto actor = ReadActorPosition(slot);
    if (!actor.id) {
        return follow(self, other, result, argc, args);
    }
    // Keep the original viewport index. Replace the averaged co-op target coordinates.
    Value x{};
    Value y{};
    x.real = actor.x;
    y.real = actor.y;
    Value* localArgs[6]{args[0], &x, &y, args[3], args[4], args[5]};
    static bool traced[2]{};
    if (!traced[slot]) {
        char message[120]{};
        std::snprintf(message, sizeof(message), "Testing a player-local camera target in the co-op camera script for slot %d.", slot);
        Trace(message);
        traced[slot] = true;
    }
    return follow(self, other, result, argc, localArgs);
}

Value* ReboundPlayer(void* self, void* other, Value* result, int argc, Value** args) {
    if (sharedLocalSlot >= 0 && combatWorldRequested) {
        // The local co-op GUI pulls characters back inside its viewport. Each PC now has a different viewport.
        *result = Value{};
        return result;
    }
    return reinterpret_cast<Script>(imageBase + kCoopRebound)(self, other, result, argc, args);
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
        if (sharedLocalSlot >= 0) {
            const auto x = static_cast<double>(cursor.x) * 2 - client.right;
            const auto y = static_cast<double>(cursor.y) * 2 - client.bottom;
            const auto length = std::hypot(x, y);
            if (length >= 1) {
                state.aimX = static_cast<std::int16_t>(std::lround(x * voidigo::kAimLimit / length));
                state.aimY = static_cast<std::int16_t>(std::lround(y * voidigo::kAimLimit / length));
            }
        } else {
            state.aimX = RelativeAim(cursor.x, client.right);
            state.aimY = RelativeAim(cursor.y, client.bottom);
        }
    }
    return state;
}

struct SteamTest {
    // Ownership is kept out of DLL detach. Steam drops a disconnected client
    // if the player quits the game before the test's normal cleanup.
    SteamMode mode = SteamMode::None;
    voidigo::SteamId lobby = 0;
    voidigo::SteamSession* session = nullptr;
    bool exchanging = false;
    bool transferReady = false;
    bool receivedInput = false;
    bool receivedAction = false;
    bool openInvite = false;
    std::uint32_t pendingSeed = 0;
    voidigo::RemoteInput::Clock::time_point nextInput{};
    voidigo::RemoteInput::Clock::time_point inputDeadline{};
};

SteamTest steamTest;

void UpdateSharedStart(SteamTest& test) {
    const bool host = test.mode == SteamMode::Host;
    auto& session = *test.session;
    if (host && !test.pendingSeed) {
        const auto generated = static_cast<std::uint32_t>(std::random_device{}()) & 0x7FFFFFFFu;
        test.pendingSeed = generated ? generated : 1;
        session.SendRunPacket(voidigo::EncodeSeed({voidigo::SeedPhase::Offer, test.pendingSeed}));
        inviteMenuText = "PREPARING SHARED RUN...";
    }
    const auto packet = session.ReadRunPacket();
    if (!packet) {
        return;
    }
    const auto message = voidigo::DecodeSeed(*packet);
    if (!message) {
        throw std::runtime_error("Received an invalid shared run seed packet.");
    }
    if (!host && message->phase == voidigo::SeedPhase::Offer && !test.pendingSeed) {
        test.pendingSeed = message->seed;
        session.SendRunPacket(voidigo::EncodeSeed({voidigo::SeedPhase::Accept, test.pendingSeed}));
        inviteMenuText = "PREPARING SHARED RUN...";
        return;
    }
    const auto expected = host ? voidigo::SeedPhase::Accept : voidigo::SeedPhase::Begin;
    if (message->phase != expected || message->seed != test.pendingSeed) {
        throw std::runtime_error("The peer did not confirm the requested shared run seed.");
    }
    if (host) {
        session.SendRunPacket(voidigo::EncodeSeed({voidigo::SeedPhase::Begin, test.pendingSeed}));
    }
    sharedSeed = test.pendingSeed;
    sharedLocalSlot = host ? 0 : 1;
    Trace(host ? "Shared run agreed. This PC owns slot 0." : "Shared run agreed. This PC owns slot 1.");
}

std::uint32_t SharedStateDigest() {
    // Sample simulation coordinates rather than comparing local instance IDs or camera state.
    std::uint32_t digest = 2166136261u;
    const auto append = [&digest](std::uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8) {
            digest = (digest ^ ((value >> shift) & 0xFF)) * 16777619u;
        }
    };
    const auto quantize = [](double coordinate) {
        return static_cast<std::uint32_t>(std::llround(std::clamp(coordinate, -1000000.0, 1000000.0) * 1000));
    };
    append(quantize(ReadNumber(GlobalVariable(kWorldIndex)).value_or(-1)));
    append(firstCombatAreaGenerated);
    append(static_cast<std::uint32_t>(std::clamp(observedAreaSeed, 0.0, 4294967295.0)));
    for (int slot = 0; slot < 2; ++slot) {
        const auto actor = ReadActorPosition(slot);
        append(actor.id != 0);
        append(quantize(actor.x));
        append(quantize(actor.y));
    }
    return digest;
}

bool ApplySharedFrame() {
    const auto inputs = sharedInputs.Advance();
    if (!inputs) {
        return false;
    }
    previousSharedFrame = sharedFrame;
    sharedFrame = *inputs;
    return true;
}

void ReplayPassage(void* self, void* other) {
    constexpr int areaPassageObject = 47;
    constexpr std::size_t destinationVariable = 0x90C;
    using FindInstances = int (*)(void*, void**, void**, int);
    using NextInstance = bool (*)(void*, void**, void**);
    using EndSearch = void (*)(void*, void**, void**);
    const auto find = reinterpret_cast<FindInstances>(imageBase + kFindInstances);
    const auto next = reinterpret_cast<NextInstance>(imageBase + kNextInstance);
    const auto end = reinterpret_cast<EndSearch>(imageBase + kEndInstanceSearch);
    std::array<void*, 4> iterator{};
    void* instance = self;
    void* context = other;
    void* passage = nullptr;
    Value destination{};
    if (find(iterator.data(), &instance, &context, areaPassageObject) > 0) {
        do {
            const auto* entry = InstanceVariable(instance, destinationVariable);
            const auto target = ReadNumber(entry);
            if (target && *target >= 0) {
                passage = instance;
                destination = *entry;
                break;
            }
        } while (next(iterator.data(), &instance, &context));
    }
    end(iterator.data(), &instance, &context);
    if (!passage) {
        Trace("Shared replay found no connected passage in the starting area.");
        return;
    }
    Value ignored{};
    ignored.kind = 5;
    auto* mode = reinterpret_cast<Value*>(imageBase + kPassageMode);
    Value* args[]{&destination, mode};
    Trace("Shared replay is entering a connected area through the native passage routine.");
    reinterpret_cast<Script>(imageBase + kGotoArea)(passage, other, &ignored, 2, args);
    Trace("The native passage routine returned to the shared replay.");
}

bool AdvanceReplayFrame(void* self, void* other) {
    const auto frame = sharedInputs.NextFrame();
    std::array<voidigo::InputState, 2> inputs{};
    if (frame >= 250) {
        inputs[0].aimX = voidigo::kAimLimit;
        inputs[1].aimY = -voidigo::kAimLimit;
    }
    if (frame >= 250 && frame < 295) {
        inputs[0].buttons = static_cast<std::uint16_t>(voidigo::Action::Down);
    }
    if (frame >= 250 && frame < 310) {
        inputs[1].buttons = static_cast<std::uint16_t>(voidigo::Action::Right);
    }
    if (frame >= 275 && frame < 280) {
        inputs[1].buttons |= static_cast<std::uint16_t>(voidigo::Action::Dodge);
    }
    if (frame >= 330 && frame < 345) {
        inputs[0].buttons = inputs[1].buttons = static_cast<std::uint16_t>(voidigo::Action::Fire);
    }
    if (frame >= 610 && frame < 655) {
        inputs[0].buttons = static_cast<std::uint16_t>(voidigo::Action::Left);
        inputs[1].buttons = static_cast<std::uint16_t>(voidigo::Action::Up);
    }
    for (int slot = 0; slot < 2; ++slot) {
        sharedInputs.Queue(slot, {frame + voidigo::RunInputs::kDelay, inputs[slot]});
    }
    if (voidigo::IsCheckpointFrame(frame) && frame <= 720) {
        const auto first = ReadActorPosition(0);
        const auto second = ReadActorPosition(1);
        char message[160]{};
        std::snprintf(message, sizeof(message), "Shared replay frame %lu (%08lX): (%.3f, %.3f) and (%.3f, %.3f).",
                      static_cast<unsigned long>(frame), static_cast<unsigned long>(SharedStateDigest()),
                      first.x, first.y, second.x, second.y);
        Trace(message);
    }
    if (frame == 480) {
        ReplayPassage(self, other);
    }
    return ApplySharedFrame();
}

bool AdvanceSharedFrame(void* self, void* other) {
    if (Options().replayPlayer >= 0) {
        return AdvanceReplayFrame(self, other);
    }
    auto* const session = steamTest.session;
    try {
        if (!session || !session->PeerStillPresent()) {
            throw std::runtime_error("The peer left the shared run.");
        }
        const auto frame = sharedInputs.NextFrame();
        std::optional<voidigo::RunCheckpoint> localCheckpoint;
        if (voidigo::IsCheckpointFrame(frame)) {
            localCheckpoint = voidigo::RunCheckpoint{frame, SharedStateDigest()};
            session->SendRunPacket(voidigo::EncodeCheckpoint(*localCheckpoint));
        }
        const auto localInput = combatWorldRequested ? ReadFocusedControls() : voidigo::InputState{};
        const voidigo::InputFrame outgoing{frame + voidigo::RunInputs::kDelay, localInput};
        if (!sharedInputs.Queue(sharedLocalSlot, outgoing)) {
            throw std::runtime_error("Could not queue the local simulation frame.");
        }
        session->SendRunPacket(voidigo::EncodeInput(outgoing));

        const auto deadline = voidigo::RemoteInput::Clock::now() + std::chrono::seconds(3);
        do {
            for (int n = 0; n < 16; ++n) {
                const auto received = session->ReadRunPacket();
                if (!received) {
                    break;
                }
                if (const auto checkpoint = voidigo::DecodeCheckpoint(*received)) {
                    if (peerCheckpoint || !voidigo::IsCheckpointFrame(checkpoint->frame) ||
                        checkpoint->frame - frame > voidigo::RunInputs::kDelay) {
                        throw std::runtime_error("The peer sent an unexpected run checkpoint.");
                    }
                    peerCheckpoint = checkpoint;
                    continue;
                }
                const auto decoded = voidigo::DecodeInput(*received);
                if (!decoded || !sharedInputs.Queue(1 - sharedLocalSlot, *decoded)) {
                    throw std::runtime_error("The peer sent an unexpected simulation frame.");
                }
            }
            if (localCheckpoint && peerCheckpoint) {
                if (localCheckpoint->frame != peerCheckpoint->frame || localCheckpoint->digest != peerCheckpoint->digest) {
                    char message[120]{};
                    std::snprintf(message, sizeof(message), "Shared run diverged at simulation frame %lu (local %08lX, peer %08lX).",
                                  static_cast<unsigned long>(frame), static_cast<unsigned long>(localCheckpoint->digest),
                                  static_cast<unsigned long>(peerCheckpoint->digest));
                    throw std::runtime_error(message);
                }
                localCheckpoint.reset();
                peerCheckpoint.reset();
            }
            if (!localCheckpoint && ApplySharedFrame()) {
                return true;
            }
            session->PumpCallbacks();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while (voidigo::RemoteInput::Clock::now() < deadline);
        throw std::runtime_error("The shared run timed out waiting for the peer's simulation frame.");
    } catch (const std::exception& error) {
        Trace(error.what());
    }

    delete steamTest.session;
    steamTest = SteamTest{};
    sharedInputs = voidigo::RunInputs{};
    sharedFrame = {};
    previousSharedFrame = {};
    peerCheckpoint.reset();
    sharedSeed = 0;
    sharedLocalSlot = -1;
    localWorldStarted = false;
    combatWorldRequested = false;
    campFrames = 0;
    inviteMenuText = "SHARED RUN ENDED  |  [I] INVITE FRIEND";
    Value room{};
    room.real = kMultiplayerMenu;
    Value ignored{};
    reinterpret_cast<KeyboardBuiltin>(imageBase + kRoomGoto)(&ignored, self, other, 1, &room);
    return false;
}

void UpdateSteamTest() {
    auto& test = steamTest;
    if (test.mode == SteamMode::None) {
        return;
    }
    try {
        if (test.mode == SteamMode::Invalid) {
            throw std::invalid_argument("Choose exactly one Steam test mode and use a decimal lobby ID.");
        }
        if (!test.session) {
            const char* protocol = voidigo::kGameInputProtocolValue;
            if (test.mode == SteamMode::Check) {
                protocol = voidigo::kProtocolValue;
            } else if (Options().sharedRun) {
                protocol = voidigo::kSharedRunProtocolValue;
            }
            test.session = new voidigo::SteamSession(true, protocol);
            if (test.mode == SteamMode::Join) {
                test.session->BeginJoin(test.lobby);
            } else {
                test.session->BeginCreate(test.mode == SteamMode::Host ? voidigo::kFriendsOnly : voidigo::kPrivate);
            }
        }
        auto* const session = test.session;
        if (!session->PollLobby()) {
            return;
        }
        if (test.mode == SteamMode::Check) {
            session->VerifySingleMember();
            Trace("Voidigo in-game Steam test verified a private two-slot lobby.");
        } else {
            if (!test.exchanging) {
                session->BeginExchange(test.mode == SteamMode::Host);
                char message[112]{};
                std::snprintf(message, sizeof(message), "Steam lobby %llu. Waiting up to 90 seconds for the peer test.",
                              static_cast<unsigned long long>(session->LobbyId()));
                Trace(message);
                test.exchanging = true;
                inviteMenuText = test.mode == SteamMode::Host ? "WAITING FOR FRIEND  |  [I] INVITE FRIEND"
                                                            : "CONNECTING TO FRIEND...";
            }
            if (test.openInvite && !test.transferReady) {
                test.openInvite = false;
                if (session->OpenInviteDialog()) {
                    Trace("Requested the Steam Overlay invite dialog for this lobby.");
                    inviteMenuText = "WAITING FOR FRIEND  |  [I] INVITE FRIEND";
                } else {
                    Trace("Steam reports the in-game overlay is unavailable.");
                    inviteMenuText = "ENABLE STEAM OVERLAY  |  [I] RETRY";
                }
            }
            const auto now = voidigo::RemoteInput::Clock::now();
            if (!test.transferReady) {
                if (!session->PollExchange()) {
                    return;
                }
                Trace("Voidigo in-game Steam peer exchange completed.");
                const auto relayed = session->PeerIsRelayed();
                if (relayed.has_value()) {
                    Trace(*relayed ? "Steam reports a relay route." : "Steam reports a direct route.");
                }
                test.inputDeadline = now + std::chrono::seconds(15);
                test.transferReady = true;
                inviteMenuText = "CONNECTED  |  PRESS WASD TO TEST INPUT";
            }
            if (Options().sharedRun) {
                if (now >= test.inputDeadline || !session->PeerStillPresent()) {
                    throw std::runtime_error("The peer did not finish preparing the shared run.");
                }
                UpdateSharedStart(test);
                return;
            }
            if (now < test.inputDeadline && session->PeerStillPresent()) {
                if (now >= test.nextInput) {
                    test.nextInput = now + std::chrono::milliseconds(16);
                    if (session->PollInput(ReadFocusedControls()) && !test.receivedInput) {
                        Trace("Received a valid keyboard and aim frame from the other Steam player.");
                        test.receivedInput = true;
                    }
                    if (!test.receivedAction && session->PeerInput().buttons != 0) {
                        Trace("Received a keyboard action from the other Steam player.");
                        test.receivedAction = true;
                    }
                }
                if (steamMovementRun) {
                    peerControls = session->PeerInput();
                }
                return;
            }
            Trace(test.receivedInput ? "Steam input transport test completed." : "Steam input transport test received no frames.");
            inviteMenuText = test.receivedInput ? "TEST COMPLETE  |  [I] INVITE FRIEND" : "FRIEND DISCONNECTED  |  [I] RETRY";
        }
    } catch (const std::exception& error) {
        Trace(error.what());
        inviteMenuText = "STEAM CONNECTION FAILED  |  [I] RETRY";
    }
    delete test.session;
    test = SteamTest{};
    peerControls = {};
}

Value* CheckLocalTest(void* self, void* other, Value* result, int argc, int index, Value** args) {
    const auto& options = Options();
    if (options.isolatedProfile && (options.steam != SteamMode::None || options.steamMenu)) {
        static bool initialized = false;
        if (!initialized) {
            initialized = true;
            steamTest.mode = options.steam;
            steamTest.lobby = options.lobby;
            steamTest.openInvite = options.steamMenu && options.steam == SteamMode::Host;
            if (options.steamMenu) {
                ObserveSteamInvites();
            }
        }
        if (options.steamMenu) {
            const auto invitedLobby = acceptedLobby.exchange(0);
            if (invitedLobby && steamTest.mode == SteamMode::None) {
                steamTest.mode = SteamMode::Join;
                steamTest.lobby = invitedLobby;
                inviteMenuText = "JOINING STEAM LOBBY...";
                Trace("Accepted a Steam lobby invite in the multiplayer menu.");
            }
            Value key{};
            key.real = 'I';
            Value pressed{};
            const auto keyboard = reinterpret_cast<KeyboardBuiltin>(imageBase + kKeyboardPressed);
            keyboard(&pressed, self, other, 1, &key);
            if (pressed.real != 0 && steamTest.mode == SteamMode::None) {
                steamTest.mode = SteamMode::Host;
                inviteMenuText = "CREATING STEAM LOBBY...";
            }
            if (pressed.real != 0 && steamTest.mode == SteamMode::Host) {
                steamTest.openInvite = true;
            }
        }
        UpdateSteamTest();
        *result = Value{};
        if (options.hostMovementTest && steamTest.mode == SteamMode::Host && steamTest.receivedInput && !steamMovementRun) {
            steamMovementRun = true;
            result->real = 1;
            Trace("Starting the host combat movement test after the Steam handshake.");
        }
        if (sharedLocalSlot >= 0 && !localWorldStarted) {
            result->real = 1;
        }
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
    if (Options().isolatedProfile && (Options().localTest || steamMovementRun || sharedLocalSlot >= 0)) {
        Trace("Local Test is applying the ordinary save menu's world reset.");
        Value resetResult{};
        resetResult.kind = 5;
        localWorldStarted = true;
        if (Options().replayPlayer >= 0) {
            sharedSeed = Options().replaySeed;
            sharedLocalSlot = Options().replayPlayer;
        }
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
    RedirectCall(imageBase, 0x02D1CD65, kCreateString, reinterpret_cast<std::uintptr_t>(&MultiplayerMenuHint));
    RedirectCall(imageBase, 0x02D1C609, kLocalStart, reinterpret_cast<std::uintptr_t>(&StartLocalTest));
    RedirectCall(imageBase, 0x02D1C661, kLoadSave, reinterpret_cast<std::uintptr_t>(&LoadLocalTest));
    RedirectCall(imageBase, 0x00A3BAF4, kFindInstances, reinterpret_cast<std::uintptr_t>(&FindSaveInstances));
    RedirectCall(imageBase, 0x02EBEA8C, kTitleStepScript, reinterpret_cast<std::uintptr_t>(&UpdateTitle));
    RedirectCall(imageBase, 0x004F6185, kViewFollow, reinterpret_cast<std::uintptr_t>(&FollowLocalPlayer));
    RedirectCall(imageBase, 0x028E68E8, kCoopRebound, reinterpret_cast<std::uintptr_t>(&ReboundPlayer));
    RedirectCall(imageBase, 0x00C95913, kPlayerSpawn, reinterpret_cast<std::uintptr_t>(&ObservePlayerSpawn));
    RedirectCall(imageBase, 0x02D786E8, kGenerateWorld, reinterpret_cast<std::uintptr_t>(&GenerateLocalWorld));
    RedirectCall(imageBase, 0x02D3335D, kUpdateNetcode, reinterpret_cast<std::uintptr_t>(&UpdateLocalWorld));
    RedirectCall(imageBase, 0x0052DF37, kControlLogic, reinterpret_cast<std::uintptr_t>(&UpdatePlayerMovement));
    RedirectCall(imageBase, 0x0053030C, kControlAim, reinterpret_cast<std::uintptr_t>(&UpdatePlayerAim));
    RedirectCall(imageBase, 0x0053A3FF, kValueIsTrue, reinterpret_cast<std::uintptr_t>(&AimMode<false>));
    RedirectCall(imageBase, 0x0053ABE3, kValueIsTrue, reinterpret_cast<std::uintptr_t>(&AimMode<true>));
    RedirectCall(imageBase, 0x0053B0B6, kCallBuiltin, reinterpret_cast<std::uintptr_t>(&AimAxis<true>));
    RedirectCall(imageBase, 0x0053B15D, kCallBuiltin, reinterpret_cast<std::uintptr_t>(&AimAxis<false>));
    RedirectCall(imageBase, 0x026A512A, kPlayerOnDodge, reinterpret_cast<std::uintptr_t>(&ObservePlayerDodge));
    RedirectCall(imageBase, 0x026A53A7, kPlayerOnDodge, reinterpret_cast<std::uintptr_t>(&ObservePlayerDodge));
    RedirectCall(imageBase, 0x00B72267, kCallBuiltin, reinterpret_cast<std::uintptr_t>(&RandomizeWorldSeed));
    RedirectCall(imageBase, 0x00C93A14, kAreaGetSeed, reinterpret_cast<std::uintptr_t>(&ObserveAreaSeed));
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
