# FUTABA-style Genshin 7.2 client

External ring0 client under `C:\Project\unicore`. It reads the game through
`kmem.sys` (`GxKmd2`) because HoYoKProtect strips normal user-mode handles.

## Build

```powershell
cd C:\Project\unicore
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Output: `C:\Project\unicore\run\futaba.exe` with the signed driver copied to
`run\driver\kmem.sys`.

## Run

Launch elevated; `launch-futaba.ps1` does this and also reloads `futaba.log`:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\Project\unicore\tools\launch-futaba.ps1
```

The client will load `kmem.sys` itself if it is not already running, find the
game process, resolve `GenshinImpact.exe`, and poll `EntityManager` until you
enter the world.

## Controls

- `F1` — show / hide the menu (only while the game is on screen)
- `F2` — open / close the terminal
- `F12` — exit the cheat completely
- All other hotkeys are disabled; use the menu buttons instead (teleport,
  dump entities, etc.).

## Terminal — HoYoKProtect control

`F2` opens and closes the terminal. The file command channel is always live.
Commands:

- `status` — service Start type, loaded state, ImagePath, watchdog state
- `diag` — local player, id, entity count, type histogram, camera, projection state
- `protect off` (or `ac off`, `disable`) — disable the HoYoProtect /
  HoYoKProtect / mhyprot services, unload the loaded driver, kill any user-mode
  helper, and keep the services disabled while the cheat runs
- `protect on` (or `ac on`, `restore`) — put the saved Start values back so the
  next normal game launch loads the driver again
- `fly on|off`, `speed on|off`, `loot on|off`, `esp on|off`
- `move x y z` — write the local player position directly
- `tp x y z` — queue the same move through the feature tick
- `help`, `clear`, `quit`

Commands can also be written one-per-line to `futaba-commands.txt` next to
`futaba.exe`; the file is consumed every 250 ms. That path needs no keyboard
focus, so the game never loses foreground.

Original Start values are saved to `protect-backup.ini` next to `futaba.exe`.
The watchdog re-checks once a second, so a game-side re-load is caught. Run the
cheat elevated — `NtUnloadDriver` needs `SeLoadDriverPrivilege`.

To replace a running copy, run `tools/install-terminal.ps1`; it self-elevates,
stops the old process, installs `run\verify\futaba.exe`, and relaunches.

The **EN / VI** button in the top-left corner of the menu switches the whole UI
between English and Vietnamese.

## Game-gated overlay

The overlay is only shown while `GenshinImpact.exe` exists, is not minimized,
and its window overlaps the primary monitor. If the game exits, the menu is
closed and the overlay hides. ESP drawing follows that gate; auto-loot and
movement features run whenever the target process and module are live, even
while the game is minimized. `diag` prints `overlay=0/1`. Clicking the menu never steals focus from the
game (`WS_EX_NOACTIVATE`, no `SetForegroundWindow`), so Genshin cannot drop out
to the desktop when you click a checkbox or button.

## What is working

- Ring0 reads/writes, module discovery, process restart re-attach.
- Entity enumeration through `EntityManager+0x130` → `Dictionary<u32, BaseEntity>`
  (the old `+0x28` dictionary only holds avatars and is kept as a fallback).
- Entity type from `entity+0x490`, world position from `entity+0x4D0` with
  `entity+0x354` as fallback.
- Camera position from the camera entity at `EntityManager+0x118` (`+0x4D0`).
- The stored VP matrix at `EntityManager+0x270` is zeroed in 7.2, so W2S uses a
  third-person fallback projection with an adjustable FOV (default 60 degrees).
- ESP boxes/labels for monsters, chests, oculi, gadgets, drops, NPCs and players.
- Teleport, safe-position recall, auto-loot, speed multiplier and fly/free-move.

## Auto loot and fly status

- **Auto loot** was changed from "teleport the player to the item" to a
  **vacuum** approach, matching Akebi/FUTABA's `VacuumLoot`: selected loot
  entities near the player have their world-position fields rewritten to a
  point ~1.4 m in front of the player. The player no longer moves, so the
  physics tick does not rubber-band. Let Genshin's normal proximity pickup do
  the collection. Selectable loot types: drops, flowers/gather, oculi, animals
  and chests.
- The strongest implementation (used by Akebi/FUTABA) calls the game method
  `ItemModule.PickItem(runtimeId)` directly, or hooks
  `LCSelectPickup.IsInPosition` to extend pickup range. The 7.2 method name is
  obfuscated and this external client cannot call managed methods without a
  remote-call path, so vacuum is the closest safe approximation here.
- **Fly** moves with WASD relative to camera yaw. Hold Space to climb; release
  Space to descend at the same rate. Ctrl is no longer used.
  `Noclip` reuses this movement path; it is not a real collision bypass.
- A proper fly/speed fix needs the `VCHumanoidMove` instance or a verified
  transform world-position write.

## ESP loot filters

The Visuals tab has individual ESP toggles for Monster, Chest, Oculus,
Flower/Gather, Drop, Gadget, NPC, Animal, Statue, Viewpoint, Tree, Quest gadget
and Other. This matches the kind of per-type loot list used by FUTABA-style
menus.

The menu is bilingual (English / Vietnamese) and loads Segoe UI with Vietnamese
glyph ranges.

## Known limitations

- Speed / fly / noclip write both cached position fields and the transform's
  local position with the same delta (bounded to 200 m), so the physics tick
  no longer resets them outright. `diag` shows `nudge=ok/fail`.
- Damage multiplier is not wired (the damage pipeline has not been identified).
- Fullscreen-exclusive mode may hide the layered overlay; borderless/windowed
  works.
- The transform world-position path is not used because its local/world
  conversion is not verified; writing a guessed local position can send the
  camera far away.

## Live-inspection tools

- `tools/ginspect.exe` — ring0 inspector (`inspect.ps1` runs it elevated).
- `tools/ginspect.exe 0 12 dump` — dump EntityManager and camera fields.
- `tools/send-key.ps1 -vk 120` — send F9 to the overlay from an elevated shell.
- `tools/toggle-menu.ps1` — toggle the menu from an elevated shell.
