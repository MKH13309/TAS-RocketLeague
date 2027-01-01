# Rocket League TAS Plugin

A BakkesMod plugin for making tool assisted shots (TAS) in Rocket League. It records the car, ball, and inputs every frame so you can edit and replay runs without messing up the physics.

**New in v2.3.4**

Fixed multi-car takes leaving stale frames at the end of a timeline (causing player and ball teleports) and improved replay-to-record takeover sync.

Use the **Timeline** tab to see which cars moved, who touched the ball and which players still need a take. Click a row to pick a player and starting frame.

Cut and paste shots between folders with **Ctrl+X** and **Ctrl+V**, and delete empty folders in **Files**.

Mark favourite shots, search by shot or folder name, and organise runs into folders in **Files**.

Disk-backed take history reduces RAM use. Set the history limit in Settings. Unsaved takes clear automatically when you unload the plugin or exit the game.

Record solo in supported offline modes, or control up to eight cars on individual tracks in an offline Exhibition.

![Controls preview with eight sample car tracks](controls-preview.png)

## Features

- Built-in GUI in BakkesMod (F2 -> Plugins -> TAS)
- Saves car position, ball, and inputs on every frame
- Branching: jump back to an earlier frame, take over, and record a new path
- Start frame slider to resume from any point
- Undo / redo system (Ctrl+Z / Ctrl+Y) with a take history slider
- Recording, replay and take history use memory-mapped temporary files on the Windows temp drive
- Separate speeds for replaying and recording (you can slow down the game when recording hard inputs)
- Saves everything as JSON files
- Records map and hitbox details and checks your steering and aerial sensitivities
- Works in freeplay, workshop maps, and offline matches
- Choose a car with **Record as** and see which tracks have recordings
- Browse saved runs in **Files** by player count. The tabs read existing files in place.
- GitHub release checks with optional automatic installation

## How to use

1. Go into freeplay, an offline match, or a workshop map.
2. Press F2, go to Plugins -> TAS -> Controls.
3. Click "New TAS" and enter a name.
4. Set your replay and record speed.
5. In Settings, choose the inputs that take over during replay. The defaults are jump, boost and handbrake.
6. Pick your start frame with the slider and click Start.
7. Click "Stop & Update" if you want to save the attempt as a new revision.
8. Click "Stop (Discard)" if you messed up and want to trash the attempt.
9. Use the take history slider or Ctrl+Z / Ctrl+Y to switch between takes.
10. Use **Save TAS** in Controls or Loaded TAS to write the run to disk.

Replays are saved in your BakkesMod folder under `data/TAS/`. If you had old files from BakkesTAS, it moves them over automatically.

## Timeline

![Eight-player Timeline example showing movement, inputs and ball touches with P3 selected at frame 445](timeline-preview.png)

Open **Timeline** to see a row for each car. Blue bars show movement or rotation. The selected car uses teal. Light underlines show controller input and amber ticks mark ball touches. Hover for exact frame details. **Moving** means the car is moving at the cursor, **Moved** means it moved earlier, and **Still** means it has not moved yet. **No take** means the player has no committed recording, even if a collision moved the car.

Click a player label to select the car. Click or drag across a row to set the same start frame used in Controls. Drag the full-width start frame slider or zoom to 600, 120 or 30 frames. Start the selected player from **Controls**. During playback or recording the cursor follows the live frame. Use **Stop & Update** to commit a take.

## Finding a saved run

Open **Files** and choose **1 Player TAS** through **8 Player TAS**. Narrow panels show **1P** through **8P**. Each tab remembers its selection. Click **Refresh** after adding files outside the plugin. Files with an unrecognized player count appear under **Other**.

- Search by shot or folder name in the current player tab. Choose **All folders** to search the whole tab.
- Click the box beside a shot to mark it with **[*]**. Tick **Favourites** to show only marked shots.
- Use **New folder** to create a folder inside the selected folder, or at the library root when viewing all folders. Select a shot and choose **Move to** to move it with its favourite.
- Select a shot and click **Cut** (Ctrl+X). Choose a destination folder and click **Paste here** (Ctrl+V). **All folders** pastes into the TAS root. **Cancel cut** leaves the shot in place.
- Choose an empty folder in the dropdown and click **Delete folder**. Move its shots out and remove any subfolders first. The library root is protected.
- New shots use the selected folder. Loaded shots save back to their own folder. Change **Save folder** under **Loaded TAS** to save a copy elsewhere. Moving files in Explorer can break favourites.

![Files grouped by player count](files-preview.png)

## Recording multiple cars

1. Start an offline Exhibition with bots. Pick 2v2 for four cars, 3v3 for six, or 4v4 for eight. The count includes your own car. The plugin uses existing bots and leaves any extras under game control.
2. Open **F2 > Plugins > TAS > Controls > New TAS**. Choose the total number of cars from 1 through 8.
3. Record P1 first, then press **Stop & Update**. This creates the reference timeline.
4. Choose any other track while stopped. Press **Start**, then use a takeover input at the desired frame. You drive that track while the others replay.
5. Press **Stop & Update** and repeat for each car. When a take changes the ball path or no other car has later inputs or ball touches, the timeline ends at the end of the take instead of keeping stale frames. Short setup takes that keep the ball on the replay path preserve later frames for other cars.
6. Save the run. Existing one- and two-car files still load. Use this build or newer for runs with more than two tracks.

If a selected bot disappears, the run stops. Keep a partial recording with **Stop & Update**, or discard it before restarting. Online and LAN matches are unsupported.

## Plugin updates

The plugin checks the latest stable [GitHub release](https://github.com/MKH13309/TAS-RocketLeague/releases/latest) in the background on load. Turn off checks in **Settings** for offline use. To install, use **Install update** or enable **Automatically install newer releases** and click **Save Settings**. Automatic installation is off by default.

Updates require a newer numeric tag such as `2.3` or `v2.3.0` and a release asset named `TAS.dll` with a SHA-256 digest. The plugin verifies the download against GitHub's release metadata before replacing the DLL. Restart Rocket League to use the new version. To roll back, close the game and restore `TAS.dll.bak` as `TAS.dll`.

## Console commands

You can also use these in the BakkesMod console (F6):

- `tas_start [frame]` - start replay/recording
- `tas_stop` - stop
- `tas_update` - update the current run
- `tas_stopandupdate` - stop and keep the take in this session
- `tas_changespeed` - change speed
- `tas_memory [mb]` - view or set the undo/redo disk budget in MB (default 512, range 1 to 65536)
- `tas_player 1` through `tas_player 8` - select an available track while stopped

### Keybinds

You can bind commands (like `tas_start` or `tas_stopandupdate`) to a keyboard key or controller button so you don't have to open the menu every time:
- **Through GUI**: Press F2 and go to the **Bindings** tab to add it.
- **Through F6 console**: Use the `bind` command:
  ```text
  bind XboxTypeS_DPad_Up "tas_start"
  bind T "tas_stopandupdate"
  ```

## Temporary storage

The active run, pending take and revisions share 4 MB temporary files. Two 64 KB windows handle reads and writes. Windows may cache file data in RAM. The plugin also keeps a small frame index in memory. Loading an existing JSON file still needs extra memory during parsing.

Change **History disk limit** in Settings and click **Save Settings**. The limit counts undo/redo ranges in 64 KB blocks. Shared blocks may count more than once. Older revisions are trimmed first, keeping the latest undo even if it exceeds the budget. The active run and pending take are separate from this budget. Controls shows the total file space reserved, including reusable blocks.

Recording stops if another file would leave less than 256 MB free. Use Update to keep a partial take. Only **Save TAS** writes a permanent shot to BakkesMod's `data/TAS/` folder. **Stop & Update** keeps the take in the current session only. Unloading the plugin or exiting Rocket League deletes temporary `%TEMP%/TAS-*.bin` files, including pending takes and undo/redo history. Unsaved changes to an existing shot are lost and the last saved JSON remains intact.

## Notes & Compatibility

- Use the original map and hitbox for consistent results. The plugin checks steering and aerial sensitivities before starting.
- Turn on notifications in BakkesMod (under Misc) so you can see if the plugin gives an error.

## Building from source

Requirements:
- Windows 10/11
- Visual Studio 2022 (with C++ workload)
- CMake 3.24+

All dependencies (BakkesMod SDK, ImGui, json, ninja) are in the `vendor` folder.

To build:
```powershell
.\build.ps1
```
The DLL will be in `dist/TAS.dll`. Run `ctest --test-dir build --output-on-failure` for the offline tests.

To build and copy directly to your BakkesMod folder:
```powershell
.\build.ps1 -Deploy
```
Then load it in the console with `plugin load TAS`.

---

This project was made in collaboration with Qwen3.8 27B, Qwen4 35B A3B and Muse Glimmer 1.5 30B, running locally.
