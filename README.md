# Voidigo Online Co-op

Unofficial Windows mod project for native two-player online co-op in Voidigo. The goal is for two friends to run Voidigo on separate PCs, join through Steam, use their own keyboard and mouse, and each see a camera that follows their own character.

**Status · Developer preview.** This repository currently provides a Steam lobby and transport probe plus an experimental game-menu patch. A playable two-PC co-op session, independent player input, and per-player cameras are still in development.

## What works today

| Component | Evidence |
| --- | --- |
| Windows build detection | Validates the original x86 executable and game data for Steam build `12315348` by SHA-256. |
| Steam matchmaking | The x86 probe initialized Steam under Voidigo App ID `1304680`, created a private two-slot lobby, and verified the local member and lobby metadata. |
| Steam peer transport | The separate `host` and `join` commands implement the same-lobby P2P probe. An exchange across two accounts is pending. |
| Game entry point | The preview executable starts and Play reaches the otherwise unused multiplayer room. Its input setup currently raises `REAL argument is undefined` in `dp_button_pressed`. |
| Gameplay | World synchronization, local input routing, local camera ownership, and disconnect recovery require in-game implementation and testing. |

## Why the mod needs game changes

Voidigo lists shared-screen co-op and Remote Play Together on Steam. Remote Play shares one running copy of the game, so it uses one rendered view and the game's local input-device assignments. The goal here is for each player to render and control their own game instance. [Voidigo on Steam](https://store.steampowered.com/app/1304680/Voidigo/)

The shipping Windows build is a 32-bit GameMaker YYC executable. Its local assets contain a multiplayer room, and the executable has routines for lobbies, player slots, input frames, and desync handling. Some networking routines, including the Steam event handler, return immediately in the shipping build. The existence of the room therefore establishes an entry point. It does not establish an intact online mode. YellowAfterlife, who worked on Voidigo, describes the original online mode as scrapped. [YellowAfterlife's project notes](https://yal.cc/works/#voidigo)

Steam matchmaking finds the session and controls lobby membership. Game traffic will run between players through Steam P2P, with a player's PC hosting the run. The bundled legacy Steam API allows relay fallback. Steam can also choose a direct path with that API. A successful lobby request says nothing about whether two PCs can exchange packets or whether their games stay in sync. [Steam lobbies](https://partner.steamgames.com/doc/features/multiplayer/matchmaking) · [Steam P2P and relay behavior](https://partner.steamgames.com/doc/api/ISteamNetworking)

## Windows requirements

- The Steam release of Voidigo, installed and owned on each participating Steam account.
- A signed-in Steam client. The two-PC probe uses two Steam friends on different accounts.
- PowerShell 7.2+ for the in-game menu preview script and approximately 2 GB of free disk space for its game copy.
- CMake 3.20+ and the Visual Studio 2022 C++ x86 tools to build the probe from source.

## Verify Steam from the probe

Download and extract the developer preview from [GitHub Releases](https://github.com/KnowledgeMonkey/voidigo-online-coop/releases), or build in an **x86 Native Tools Command Prompt for VS 2022**, from the repository root.

```bat
cmake -S . -B build/win32 -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build/win32
```

Open Steam, close Voidigo, and open PowerShell at the repository root. Adjust the game path if your Steam library is elsewhere. The probe loads the Steam API DLL in its working directory.

```powershell
$probe = (Resolve-Path './voidigo-steam-check.exe').Path  # Extracted release
# For a source build, use './build/win32/voidigo-steam-check.exe' instead.
Set-Location 'C:/Program Files (x86)/Steam/steamapps/common/Voidigo'
& $probe check
```

Expected output includes `Steam App ID 1304680: created and verified a private two-slot lobby.` The probe leaves the lobby when it exits.

### Two-account packet test

Both players build or download the same probe and run it from their original Voidigo folder as shown above.

1. The host runs `& $probe host` and sends the printed lobby ID to their Steam friend.
2. The guest runs `& $probe join <lobby-id>`, replacing the placeholder with the printed number. The host waits up to 90 seconds.
3. A pass requires both consoles to show `Steam P2P probe exchange completed.` This tests a ping, reply, and acknowledgment between lobby members. The probe exits after the test.

The lobby is friends-only and limited to two members. The guest checks the probe's lobby metadata, and both processes accept and read traffic only from the other member. This command-line test is independent of the Voidigo menu.

## Inspect the experimental in-game menu

This step is optional for Steam probe testing. The preview uses Voidigo's usual user-data directory, `%LOCALAPPDATA%\Voidigo`. Back it up before testing gameplay.

```powershell
$game = 'C:/Program Files (x86)/Steam/steamapps/common/Voidigo'
pwsh -NoProfile -File ./Prepare-Preview.ps1 -GamePath $game -CheckOnly
pwsh -NoProfile -File ./Prepare-Preview.ps1 -GamePath $game
```

1. With Steam open, launch `.preview/Voidigo/voidigo.exe` with its own folder as the working directory.
2. Select **Play** on a profile that has finished the tutorial. The preview redirects the regular save-menu transition to the retired multiplayer room. This currently reproduces a game-side input error.
3. Close the preview after the **Code Error** appears. If the result differs, include the event and error message when reporting it.

The script stages a separate copy, verifies the original executable and expected bytes, and writes the changes only to the copy. To return to normal play, launch Voidigo from your Steam library. The preview directory can be removed once the game is closed.

## Implementation and acceptance criteria

The first playable milestone is a private two-player run on matching Windows builds.

1. **Steam session.** Wire a friends-only lobby into the game, with a build and protocol check, peer departure handling, and a lobby-to-game transition. First verify the existing transport with two real Steam accounts. Consider [Steam Networking Messages](https://partner.steamgames.com/doc/api/ISteamNetworkingMessages) for Steam Datagram Relay if a supported client interface is available for this build.
2. **Player ownership.** Find the player-slot mapping in a running session. Read keyboard and mouse actions and aim only for the slot owned by that PC. Apply received input to the remote slot. Test simultaneous movement, aim, fire, and dodge on both keyboards.
3. **Simulation.** Establish one shared run and synchronize its seed, inputs, room transitions, enemy outcomes, damage, and pickups. Validate the surviving input-frame and state-hash routines in two running instances before choosing between lockstep and host-authoritative state.
4. **Camera.** Select the locally owned player as the camera target on each PC. Test the local-co-op movement clamp and any simulation tied to onscreen entities. Both players must be able to reach opposite sides of a room without the camera pulling or blocking the other player. Their shared world and combat outcomes must remain consistent.
5. **End-to-end test.** Host and join on separate PCs, complete a combat room, change rooms, verify both views and controls, then exit the lobby from either side. A player release requires this test.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| `Unsupported voidigo.exe` or `Unsupported data.win` | The preview patch is for Windows Steam build `12315348`. Verify the original game files in Steam if the game was modified. |
| `SteamAPI_Init failed` | Confirm Steam is signed in and the probe's working directory contains the original `steam_api.dll` and shipped `steam_appid.txt`. |
| Lobby joins but packets time out | Confirm both probes use the same revision and the host command is still running. Report the exact command and error with lobby and account IDs removed. |
| Preview folder exists | Choose another `-PreviewPath`. The script preserves existing directories. |

Voidigo is developed by semiwork. The repository contains the mod project's source and documentation. A local Steam installation supplies the game and its assets.
