# Voidigo Online Co-op

Unofficial Windows mod project for native two-player online co-op in Voidigo. The goal is for two friends to run Voidigo on separate PCs, join through Steam, use their own keyboard and mouse, and each see a camera that follows their own character.

**Status · Developer preview.** A native bridge can open the old multiplayer menu and start a one-player run in an isolated profile. The current source also includes in-game Steam lobby and input transport tests and experimental two-player spawn and camera options. Playable two-PC co-op is still pending.

## What works today

| Component | Evidence |
| --- | --- |
| Windows build detection | Validates the original x86 executable and game data for Steam build `12315348` by SHA-256. |
| Steam matchmaking | The standalone probe and the in-game bridge each created and verified a private two-slot lobby under Voidigo App ID `1304680`. |
| Steam peer transport | The standalone and in-game tests support a same-lobby P2P exchange. The game test also sends fixed-size keyboard and aim snapshots. The codec and stale-input handling pass offline tests. A live two-account exchange is pending. |
| Game entry point | A local x86 bridge fixes the retired menu's input lookup. An earlier build of the isolated local test was verified to reach camp with one player. |
| Two player slots and cameras | The current source has opt-in tests for the game's native two-actor spawn path and for choosing camera target zero or one. Both need in-game verification. |
| Shared gameplay | Consuming Steam inputs in the two player slots and synchronizing world state, progression, and combat are open. |

## Why the mod needs game changes

Voidigo lists shared-screen co-op and Remote Play Together on Steam. Remote Play shares one running copy of the game, so it uses one rendered view and the game's local input-device assignments. The goal here is for each player to render and control their own game instance. [Voidigo on Steam](https://store.steampowered.com/app/1304680/Voidigo/)

The shipping Windows build is a 32-bit GameMaker YYC executable. Its local assets contain a multiplayer room, and the executable has routines for lobbies, player slots, input frames, and desync handling. Some networking routines, including the Steam event handler, return immediately in the shipping build. The existence of the room therefore establishes an entry point. It does not establish an intact online mode. YellowAfterlife, who worked on Voidigo, describes the original online mode as scrapped. [YellowAfterlife's project notes](https://yal.cc/works/#voidigo)

Steam matchmaking finds the session and controls lobby membership. Game traffic will run between players through Steam P2P, with a player's PC hosting the run. The bundled legacy Steam API allows relay fallback. Steam can also choose a direct path with that API. A successful lobby request says nothing about whether two PCs can exchange packets or whether their games stay in sync. [Steam lobbies](https://partner.steamgames.com/doc/features/multiplayer/matchmaking) · [Steam P2P and relay behavior](https://partner.steamgames.com/doc/api/ISteamNetworking)

## Windows requirements

- The Steam release of Voidigo, installed and owned on each participating Steam account.
- A signed-in Steam client. The two-PC probe uses two Steam friends on different accounts.
- PowerShell 7.2+ for the in-game preview script and approximately 2 GB of free disk space for its game copy.
- CMake 3.20+ and the Visual Studio 2022 C++ x86 tools to build the probe from source.

## Verify Steam from the probe

Download and extract the developer preview from [GitHub Releases](https://github.com/KnowledgeMonkey/voidigo-online-coop/releases), or build in an **x86 Native Tools Command Prompt for VS 2022**, from the repository root.

```bat
cmake -S . -B build/win32 -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build/win32
ctest --test-dir build/win32 --output-on-failure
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

## Build the isolated game preview

The first GitHub ZIP contains the standalone probe and an early menu patch. Build the native bridge from the current source for the following tests. The test copy uses a separate profile at `%LOCALAPPDATA%\vdgcdev`. These commands expect Steam and the installed Windows build listed above.

```powershell
$game = 'C:/Program Files (x86)/Steam/steamapps/common/Voidigo'
pwsh -NoProfile -File ./Prepare-Preview.ps1 -GamePath $game -CheckOnly
$bridge = (Resolve-Path './build/win32/GMonitor.dll').Path
pwsh -NoProfile -File ./Prepare-Preview.ps1 -GamePath $game -BridgePath $bridge -IsolatedProfile
$preview = (Resolve-Path './.preview/Voidigo').Path
```

The script checks the original executable and game data, stages a separate copy, and places the bridge and its patches in that copy. Launch regular Voidigo from the Steam library for your usual profile.

### Game-side Steam check

```powershell
Start-Process "$preview/voidigo.exe" -WorkingDirectory $preview -ArgumentList '--voidigo-coop-auto-menu','--voidigo-coop-steam-check'
```

Look in the newest `voidigo-coop-bridge-*.log` in the preview directory. The verified success line is `Voidigo in-game Steam test verified a private two-slot lobby.` The automatic title transition opens the test menu.

For a two-PC input transport test, close other copies of the preview and substitute `--voidigo-coop-host` for the Steam check on one PC. Use `--voidigo-coop-join=<lobby-id>` on the other PC. The host log reports the ID. Both processes must reach `Steam input transport test completed.` The input stream stays in the multiplayer menu and does not start or control an online run.

The guest can also join using the small Windows guest ZIP from the current prerelease. Extract it, run `Join-Steam-Test.cmd`, and enter the host's lobby ID. It asks for your game folder if Voidigo is installed in a different Steam library. Both players need Steam open, their own copy of Voidigo, and to be Steam friends. Once connected, press **W**, **A**, **S**, **D**, or **Space** to send a keyboard action. In the guest tool, arrow keys send aim samples. The test prints the result after 15 seconds.

### Two local actors and camera target

```powershell
Start-Process "$preview/voidigo.exe" -WorkingDirectory $preview -ArgumentList '--voidigo-coop-auto-menu','--voidigo-coop-local-test','--voidigo-coop-two-actors','--voidigo-coop-camera=0'
```

Use a separate test save when evaluating gameplay. The local test uses the normal world reset after loading the save. The optional two-actor flag enables the original game’s co-op setting. Run once with `--voidigo-coop-camera=0` and once with `--voidigo-coop-camera=1` to check the two candidate targets. A pass requires both player slots to spawn in camp and the view to follow the selected slot when the actors move apart.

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
