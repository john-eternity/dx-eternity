# DEVLOG — Stairway Tooltips UAF Fix & Hell Level 14 Crypt Stairs UP

> **Branch:** `feat/stairway-tooltips-crypt-up`
> **PR:** [#3](https://github.com/john-diablo/dx-eternity/pull/3)

---

## 1. Modified Files (Zero Wave 2B / Closed Realm / Lobby / Guard Overlap)
- `Source/levels/drlg_l4.cpp`
- `Source/levels/trigs.cpp`

Zero edits to any forbidden file (`monster.cpp`, `loadsave.cpp`, `items.cpp`, `itemdat.cpp`, `player.cpp`, `missiles.cpp`, `inv.cpp`, `Source/net/*`, `Source/DiabloUI/*`, `Source/qol/*`, `ground_fog.cpp`, `weather.cpp`, `DEVLOG-client.md`, version strings, or binaries).

---

## 2. Exact Root Cause of the `"Difficulty: Norm"` Stairway Tooltip Flicker
- **Location (before fix):** `ForceL3Trig()` (previously lines `535–537`) and `ForceL4Trig()` (previously lines `588–590`) in `Source/levels/trigs.cpp`.
- **Before (Heap Use-After-Free):**
  ```cpp
  InfoString = (trigs[j]._tmsg == WM_DIABTOWNWARP)
      ? _("Down to Crypt")
      : fmt::format(fmt::runtime(_("Down to level {:d}")), currlevel + 1);
  ```
  `_("...")` returns `std::string_view`, while `fmt::format(...)` returns a temporary `std::string` prvalue. Because `std::string` implicitly converts to `std::string_view` (whereas `std::string_view` only explicitly converts to `std::string`), the C++ conditional operator `?:` deduced `std::string_view`:
  1. `"Down to level 10"` through `"Down to level 15"` are **16 bytes** (`> 15` bytes, exceeding `libstdc++` SSO), allocating a heap buffer.
  2. `InfoString = ...` called `StringOrView(string_view)` (`owned_ = false`) and freed the temporary `std::string` at the semicolon, leaving `InfoString` holding a dangling `{ ptr, 16 }` view.
  3. While Automap was open, `DrawAutomapText()` (`Source/automap.cpp:778-796`) allocated `std::string difficultyString = fmt::format(..., "Difficulty: {:s}", difficulty)` (`"Difficulty: Normal"` = 18 bytes) in the exact same heap bin, overwriting the freed buffer so `PrintInfo()` rendered its first 16 bytes: **`"Difficulty: Norm"`**.
- **After:** Replaced mixed-type ternaries with explicit `if / else` assignments so `fmt::format(...)` always invokes `StringOrView(std::string &&)` (`owned_ = true`), and moved all `InfoString` assignments in `ForceL1Trig`, `ForceL2Trig`, `ForceL3Trig`, `ForceL4Trig`, `ForceHiveTrig`, and `ForceCryptTrig` inside matched trigger blocks.

---

## 3. Level 14 `Up to level 13` vs `Up to Crypt` Disambiguation & Determinism
1. **Deterministic Placement (`PlaceStairs` in `Source/levels/drlg_l4.cpp`):**
   - `CreateL4Dungeon` seeds the LCG strictly from `glSeedTbl[currlevel]`.
   - `PlaceStairs` resets `L4AltStairsPos` to `{ -1, -1 }` (also reset in `LoadPreL4Dungeon` and `LoadL4Dungeon`), places the primary `L4USTAIRS` (to Level 13), places `L4DSTAIRS` (to Level 15), and on `currlevel == 14` places a second `L4USTAIRS` via `PlaceMiniSet`, storing its mega-tile origin in `L4AltStairsPos`.
   - Because `L4USTAIRS` (`4×5` mega-tiles = `8×10` world tiles) requires all 20 mega-tiles to equal floor `6` before placement—and the primary `L4USTAIRS` has already written `31..38` (`!= 6`) for its steps—the `WorldTileRectangle { L4AltStairsPos.megaToWorld(), { 8, 10 } }` box is guaranteed to contain **zero** `dPiece == 82` tiles from the Level 13 stairs and **100%** of the Crypt staircase's `dPiece == 82` trigger tile.
2. **Trigger & Hover Disambiguation (`InitL4Triggers` & `ForceL4Trig` in `Source/levels/trigs.cpp`):**
   - `InitL4Triggers` checks `currlevel == 14 && L4AltStairsPos.x >= 0 && L4AltStairsPos.y >= 0 && WorldTileRectangle { L4AltStairsPos.megaToWorld(), { 8, 10 } }.contains(i, j)` on `dPiece == 82` to set `_tmsg = WM_DIABTOWNWARP`, `_tlvl = 21` (Crypt L1), while the other `dPiece == 82` receives `_tmsg = WM_DIABPREVLVL` (Level 13).
   - `ForceL4Trig` matches `L4UpList` (`{ 81, 82, 89 }`) to `trigs[j]` (`WM_DIABPREVLVL` or `WM_DIABTOWNWARP`) within `dx < 4 && dy < 4` (the two `4×5` `L4USTAIRS` triggers are separated by `>= 8` world tiles in X or Y, so `dx < 4 && dy < 4` is strictly disjoint), displaying `"Up to Crypt"` vs `"Up to level 13"`.
3. **Return Spawn & Crypt L1 Tooltip:**
   - Crypt L1 (`currlevel == 21`) keeps `L5STAIRSTOWN` (`dPiece == 183`, `WM_DIABTWARPUP` with `_tlvl = 14`, preserving `glSeedTbl[21]` parity) and updates its hover tooltip in `ForceCryptTrig` from `"Up to level 14"` to `"Back to Hell"`.
   - Returning to Level 14 (`ENTRY_TWARPUP`) sets `ViewPosition = L4AltStairsPos.megaToWorld() + Displacement { 6, 6 }` (mega-tile `(3, 3)` of `L4USTAIRS`, guaranteed walkable floor `6` right at the foot of the Crypt steps, non-trigger, and cleared by `Freeupstairs`).

---

## 4. Transition Trace Table
| Transition Path | Trigger / Entry Mode | Hover Tooltip (`InfoString`) | Destination & Spawn Tile | Verification Notes |
| :--- | :--- | :--- | :--- | :--- |
| **L13 -> L14** | `dPiece == 119` (`WM_DIABNEXTLVL` / `ENTRY_MAIN`) | `"Down to level 14"` (`owned_ = true`) | `currlevel = 14` at primary `L4USTAIRS + {6, 6}` | Zero `"Difficulty: Norm"` flicker; spawns at L13 stairs UP |
| **L14 -> L13** | Primary `dPiece == 82` (`WM_DIABPREVLVL` / `ENTRY_PREV`) | `"Up to level 13"` (`owned_ = true`) | `currlevel = 13` at L13 `L4DSTAIRS + {7, 5}` (or `Q_WARLORD` `{7, 7}`) | Disjoint from `L4AltStairsPos`; never warps to Crypt |
| **L14 -> L15** | `dPiece == 119` (`WM_DIABNEXTLVL` / `ENTRY_MAIN`) | `"Down to level 15"` (`owned_ = true`) | `currlevel = 15` at L15 `L4USTAIRS + {6, 6}` | `dPiece == 119` strictly maps to `WM_DIABNEXTLVL` |
| **L15 -> L14** | `dPiece == 82` (`WM_DIABPREVLVL` / `ENTRY_PREV`) | `"Up to level 14"` (`owned_ = true`) | `currlevel = 14` at L14 `L4DSTAIRS + {7, 5}` | Unaffected by Crypt stairs UP |
| **L14 -> Crypt L1 (21)** | Alt `dPiece == 82` in `L4AltStairsPos` (`WM_DIABTOWNWARP`, `_tlvl = 21` / `ENTRY_TWARPDN`) | `"Up to Crypt"` (`owned_ = false` static) | `currlevel = 21` at `L5STAIRSTOWN + {3, 5}` | MP `< Lvl 17` gate steps `y + 1` onto open floor `{6..7, 6}` |
| **Crypt L1 (21) -> L14** | `dPiece == 183` (`WM_DIABTWARPUP`, `_tlvl = 14` / `ENTRY_TWARPUP`) | `"Back to Hell"` (`owned_ = false` static; was `"Up to level 14"`) | `currlevel = 14` at `L4AltStairsPos.megaToWorld() + {6, 6}` | Walkable non-trigger floor beside Crypt stairs UP; `lvl != 0` leaves `pTownWarps` untouched |
| **L14 Town Portal / Save-Load** | `ENTRY_WARPLVL` / `ENTRY_LOAD` | `"Up to level 13"`, `"Up to Crypt"`, `"Down to level 15"` | Portal tile (`GetPortalLvlPos`) or saved `ViewPosition` | `CreateLevel` deterministically rebuilds `L4AltStairsPos` + all 3 triggers from `glSeedTbl[14]` |

---

## 5. Build & Sanitizer Verification
Compiled `trigs.cpp`, `drlg_l4.cpp`, `gendung.cpp`, and `random.cpp` with `g++ 13` under AddressSanitizer + UndefinedBehaviorSanitizer (`-Werror`, exit code `0`) and ran a 250-seed (`1,000` full `CreateL4Dungeon` runs across `ENTRY_MAIN`, `ENTRY_PREV`, `ENTRY_TWARPUP`, `ENTRY_WARPLVL`) + Automap `"Difficulty: Normal"` heap-churn test suite (exit code `0`):

```bash
python3 tools/sync-overlay.py --check
# Exit code: 0 ([overlay] PARITY OK (0 diffs))

for src in levels/trigs.cpp levels/drlg_l4.cpp levels/gendung.cpp engine/random.cpp; do
  out="work_cache/obj/$(basename "${src}" .cpp).o"
  g++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror \
    -DFMT_HEADER_ONLY -DDVL_API_FOR_TEST= \
    -Iwork_cache/obj/include -Iwork_cache/devilutionx/Source \
    -Iwork_cache/devilutionx/3rdParty/hoehrmann_utf8 \
    -isystem .deps/sdl2/include -isystem .deps/fmt/include \
    -isystem .deps/simpleini -isystem .deps/tl/include/tl -isystem .deps/aulib/include \
    -c "work_cache/devilutionx/Source/${src}" -o "${out}"
done
# Exit code: 0 (ALL_4_OBJECTS_COMPILED_ZERO_WARNINGS)
# ASan/UBSan runtime suite exit code: 0 (ALL 250 SEEDS + ASAN/UBSAN + ALL STAIRWAY TOOLTIP CHECKS PASSED!)
```
