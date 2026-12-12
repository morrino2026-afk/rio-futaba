# FUTABA — Genshin Impact 7.2 external client

External ring0 client in `C:\Project\FUTABA`. It reads the game through
`kmem.sys` (`GxKmd2`) because HoYoKProtect strips normal user-mode handles.
Nothing is injected into the game.

## Build

```powershell
cd C:\Project\FUTABA
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Output: `C:\Project\FUTABA\run\futaba.exe`. The post-build step copies the
signed driver to `run\driver\kmem.sys` and item names to `run\shika\VI.txt`.

## Run

Launch elevated:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\Project\FUTABA\launch-futaba.ps1
```

or run `run\futaba.exe` as administrator. The client loads `kmem.sys` if needed,
finds `GenshinImpact.exe`, resolves the module, and waits for `EntityManager`
until you enter the world.

## Controls

- `F1` — show / hide the menu while the game is on screen
- `F2` — open / close the terminal
- `F12` — exit FUTABA completely
- Closing the game also exits FUTABA completely; no overlay or process stays
  behind. HoYoProtect service Start values are restored on exit.
- Menu is bilingual (English / Vietnamese).

## 7.2 read path

- `statics = [GenshinImpact.exe + 0x586B480]`
- `EntityManager = [statics + 0xA2E0]`
- Entity dictionary: `[em + 0x130]` → entries at `+0x30`, count at `+0x18`,
  data at `+0x20`, stride `0x18`
- Entity type `+0x490`, config id `+0x48C`, runtime id `+0x34C`
- World position `+0x4D0`, fallbacks `+0x354` and `+0x49C`
- Camera entity `[em + 0x118]`; position `+0x4D0`, forward `+0x3C8`, up `+0x3D8`
- The VP matrix at `em + 0x270` is zero in 7.2, so W2S uses the camera vectors
  with FOV 60.

## ESP

The Visuals tab has per-type toggles for monster, chest, oculus, flower/gather,
drop, gadget, NPC, animal, statue, viewpoint, tree, quest gadget and other.
Boxes are anchored between cached feet and head positions; labels use
`shika\VI.txt` names when the config id matches. Default draw range is 200 m.

## Auto loot

Auto loot calls the game's own `ItemModule.PickItem(runtimeId)` for nearby
wanted entities. It does not teleport the player. The item module address and
pick offset are configurable from the terminal.

## Health / god mode

God mode scans the local avatar's `CombatProperty` SafeFloat pairs and rewrites
current HP to max. It is a best-effort write and may need a re-scan after a
character switch.

## Known limitations

- Fullscreen-exclusive mode can hide the layered overlay; use borderless or
  windowed.
- Damage multiplier is not wired.
- Transform writes are best-effort; movement features can rubber-band because
  the physics tick owns the authoritative position.
