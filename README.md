# Voidigo Online Co-op

Unofficial Windows mod project for native two-player online co-op in Voidigo. The goal is for two friends to run Voidigo on separate PCs, join through Steam, use their own keyboard and mouse, and each see a camera that follows their own character.

**Status · Developer preview.** The in-game Steam invite menu can start an experimental shared run. Each PC gets a player slot, agrees on a seed, and uses the same numbered input frames. End-to-end online play and a full campaign are still being verified.

## What works today

| Component | Evidence |
| --- | --- |
| Windows build detection | Validates the original x86 executable and game data for Steam build `12315348` by SHA-256. |
| Steam matchmaking | The standalone probe and the in-game bridge each created and verified a private two-slot lobby under Voidigo App ID `1304680`. |
| Steam invites | The host preview registered the Steam lobby-join listener, created a friends-only lobby, and requested the enabled Steam overlay’s lobby invite dialog. Accepting an invite on a second PC is pending. |
| Steam peer transport | A live two-account test completed the handshake between the in-game host and the Windows guest tool. The host decoded an input frame and recorded a keyboard action from the guest. Steam reported a direct route for the test. |
| Two player slots | The original co-op portal transition spawned both slots in combat. Injecting a rightward test input moved slot 1 by 145 to 166 game units in two runs while slot 0 moved by less than one unit. |
| Cameras | The shared run passes the locally owned character’s coordinates to the game camera. Short deterministic replays completed with each of the two camera targets. Visual verification on separate PCs remains open. |
| Gameplay inputs | The isolated run verified movement, a native dodge event for slot 1, and separate aim inputs read by the native aim routine. Other actions and combat outcomes need runtime coverage. |
| Shared gameplay | Two local replays agreed on sampled area seeds and actor positions before and after a native passage transition. The two-PC shared run and campaign progression remain open. |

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

## Prepare the isolated game preview

Extract `voidigo-shared-run-preview-win32.zip` from GitHub Releases and open PowerShell in the extracted folder. The ZIP includes the compiled mod bridge and the preview setup script. The test copy uses a separate profile at `%LOCALAPPDATA%\vdgcdev`. [GitHub Releases](https://github.com/KnowledgeMonkey/voidigo-online-coop/releases)

```powershell
$game = 'C:/Program Files (x86)/Steam/steamapps/common/Voidigo'
pwsh -NoProfile -File ./Prepare-Preview.ps1 -GamePath $game -CheckOnly
$bridge = (Resolve-Path './GMonitor.dll').Path
# For a source build, use './build/win32/GMonitor.dll' instead.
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

The guest can also run `Join-Steam-Test.cmd` from the extracted download and enter the host's lobby ID. The script asks for your game folder if Voidigo is installed in a different Steam library. Both players need Steam open, their own copy of Voidigo, and to be Steam friends. Once connected, press **W**, **A**, **S**, **D**, or **Space** to send a keyboard action. In the guest tool, arrow keys send aim samples. The test prints the result after 15 seconds.

### In-game Steam invites

Both players need the isolated preview, Steam open, and the Steam Overlay enabled for Voidigo. Open `Launch-Steam-Invite.cmd` in the extracted folder on each PC. If you used a custom preview path, start the preview with the following command after setting `$preview` to that path.

```powershell
Start-Process "$preview/voidigo.exe" -WorkingDirectory $preview -ArgumentList '--voidigo-coop-steam-menu'
```

1. The host presses **I** on **Invite Friend**. The preview creates a two-person, friends-only Steam lobby and opens the invite picker.
2. The host selects their friend in the Steam Overlay. The guest accepts the invitation in Steam while their preview is open.
3. Both previews should display **Connected**. Press **W**, **A**, **S**, or **D** during the 15-second packet test. The next test can be started from the menu after it finishes.

The preview calls Steam’s lobby invite dialog and reads the accepted lobby from Steam’s join callback. There is no lobby code to enter in this flow. Steam can also supply `+connect_lobby` when it starts a game, which the preview recognizes if it is the executable being launched. Opening stock Voidigo through Steam normally uses the regular installation, so open the preview first. [Steamworks ISteamFriends](https://partner.steamgames.com/doc/api/ISteamFriends)

### Isolated combat save

The combat tests below require a save that has finished the tutorial and reached camp. Close Voidigo before copying anything. From your regular profile at `%LOCALAPPDATA%\Voidigo`, copy `tutorial.dat` and the `Saves` folder into `%LOCALAPPDATA%\vdgcdev`. Use a test save and preserve any existing files in `vdgcdev` that you want to keep. The invite and input transport tests can run from the multiplayer menu without a combat save.

### Two local actors, movement, and camera target

```powershell
Start-Process "$preview/voidigo.exe" -WorkingDirectory $preview -ArgumentList '--voidigo-coop-auto-menu','--voidigo-coop-local-test','--voidigo-coop-two-actors','--voidigo-coop-combat-test','--voidigo-coop-movement-test','--voidigo-coop-camera=1'
```

The test enters camp, then starts combat through the original co-op portal transition. Look for both combat spawn lines and `Test movement world X displacement` in the bridge log. Slot 0 should stay approximately still while slot 1 moves right. Change `--voidigo-coop-camera=1` to `--voidigo-coop-camera=0` to try the other camera target. A camera pass requires observing the view follow the selected player as the two players move apart.

### Two-PC host movement test

The guest starts the in-game Steam invite preview. The host uses an isolated combat save and starts with the movement test flag.

```powershell
Start-Process "$preview/voidigo.exe" -WorkingDirectory $preview -ArgumentList '--voidigo-coop-host-movement-test'
```

Invite the guest with **I**. After the first valid frame arrives, the host preview starts the two-actor combat test. The guest holds a movement key in their preview once **Connected** appears. The host should see the second character move and `Applied Steam movement input to slot 1 in the combat run.` in the log. This test renders combat on the host’s PC. The guest preview stays in the test menu and sends input during the connection window.

### Experimental shared run

Both players need matching copies of an isolated camp save, the same mod build, and the Steam Overlay enabled. On each PC, open `Launch-Shared-Run.cmd`. Press **I** to invite your friend from the preview menu. For a custom preview path, use the following command.

```powershell
Start-Process "$preview/voidigo.exe" -WorkingDirectory $preview -ArgumentList '--voidigo-coop-shared-run'
```

Both clients enter the native two-player combat path after they exchange a run seed. The host controls slot 0 and the guest controls slot 1. Each PC reads its own keyboard and mouse and follows its assigned character. Mouse direction is relative to the window center and feeds Voidigo’s native stick-aim routine. The prototype uses **WASD**, **Shift**, **Space**, **E**, **Q**, **R**, **Tab**, and the two main mouse buttons.

The simulation waits for both inputs for each numbered frame. The first four frames use neutral input. During the run the bridge compares samples of the area and player positions. A frame timeout or divergence ends the session and returns to the preview menu. Full combat synchronization, automatic save matching, and completing a campaign together remain open.

To reproduce the local simulation check, run this command once per player index, closing the preview between runs. Keep the same seed and isolated save. The replay drives both characters, calls the game's native passage routine at frame 480, and moves both characters again in the connected area. Compare the `Shared replay frame` lines for frames 240 through 720.

```powershell
Start-Process "$preview/voidigo.exe" -WorkingDirectory $preview -ArgumentList '--voidigo-coop-seed=83491','--voidigo-coop-replay-player=0'
# Run again with --voidigo-coop-replay-player=1.
```

## Implementation and acceptance criteria

The first playable milestone is a private two-player run on matching Windows builds.

1. **Steam session.** Verify that an invite accepted on the guest PC joins the host lobby automatically. Then verify game compatibility, peer departure, and the lobby-to-game transition on both PCs. A supported newer Steam Networking Messages interface would allow Steam Datagram Relay. [Steam Networking Messages](https://partner.steamgames.com/doc/api/ISteamNetworkingMessages)
2. **Player ownership.** Verify Steam movement on slot 1 and wire the rest of the input actions. Test simultaneous movement, aim, fire, and dodge on both keyboards.
3. **Simulation.** Establish one shared run and synchronize its seed, inputs, room transitions, enemy outcomes, damage, and pickups. Validate the surviving input-frame and state-hash routines in two running instances before choosing between lockstep and host-authoritative state.
4. **Camera.** Select the locally owned player as the camera target on each PC. Test the local-co-op movement clamp and any simulation tied to onscreen entities. Both players must be able to reach opposite sides of a room without the camera pulling or blocking the other player. Their shared world and combat outcomes must remain consistent.
5. **End-to-end test.** Host and join on separate PCs, complete a combat room, change rooms, verify both views and controls, then exit the lobby from either side. A player release requires this test.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| `Unsupported voidigo.exe` or `Unsupported data.win` | The preview patch is for Windows Steam build `12315348`. Verify the original game files in Steam if the game was modified. |
| `SteamAPI_Init failed` | Confirm Steam is signed in and the probe's working directory contains the original `steam_api.dll` and shipped `steam_appid.txt`. |
| Invite picker does not open | Enable the Steam Overlay for Voidigo, restart the preview, and press **I** again. The bridge log records whether Steam reported that the overlay was available. |
| Lobby joins but packets time out | Confirm both probes use the same revision and the host command is still running. Report the exact command and error with lobby and account IDs removed. |
| Preview folder exists | Choose another `-PreviewPath`. The script preserves existing directories. |

Voidigo is developed by semiwork. The repository contains the mod project's source and documentation. A local Steam installation supplies the game and its assets.
