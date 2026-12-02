# Class Skills Rebalance Summary

## 1. Branch & Commit
- **Branch:** `balance/class-skills-rebalance` (created from `main`)
- **Implementation Commit:** `06c56fd` (`06c56fde990ad9d8ba9765cfe7f60fc7fd620163`)

---

## 2. Deterministic Character-Level Scaling (`kClassSkillLevelScalePct`)
- **Table & Helpers (`Source/player.h:45-90`):** Added `constexpr std::array<int, 51> kClassSkillLevelScalePct` (slow climb Lv 1–27: `100` → `150`, accelerating ramp Lv 28–50: `151` → `400`, index `0` fallback `100`) and integer-only `constexpr` helpers `GetClassSkillLevelScalePct(int clvl)`, `ScaleClassSkillByLevelPct(int baseValue, int clvl)`, and `ScaleClassSkillFromLv50(int lv50Value, int clvl, int minValue = 1)` using `int64_t` intermediates with zero floating-point math (`float`/`double`/`std::pow`/`std::exp` unused).
- **Scaling Model:** Rebalanced skill numbers act as the **Lv 50 (`400`)** ceiling and scale down to `25%` (`100/400`) at Lv 1 and `37.5%` (`150/400`) at Lv 27 with minimum floor `>= 1` (preventing unintended truncation to `0`). Durations (`10s` / `8s`) and cooldown (`25s` = `500` ticks) remain fixed across all levels.
- **Per-Skill Breakpoints (Lv 1 / Lv 27 / Lv 50):**
  - **Warrior — Bulwark:** AC `+8%` / `+13%` / `+35%`, All Res `+5%` / `+7%` / `+20%` (85% cap), DR `-6%` / `-9%` / `-25%`, hit-recovery immunity.
  - **Rogue — Deadeye:** Crit `5%` / `7%` / `20%` (2× physical), To-Hit `+10` / `+15` / `+40`, piercing arrows, faster bow speed, passive trap disarm.
  - **Sorcerer — Arcane Surge:** All Spell Levels `+1` / `+1` / `+2`, faster cast, lowers monster immunities to `75%` res.
  - **Monk — Inner Focus:** Unarmed/staff dodge `+3%` / `+5%` / `+15%`, life leech `1%` / `1%` / `4%`, mana leech `1%` / `1%` / `3%`, faster attack & walk speed.
  - **Slayer — Adrenaline:** Melee dmg `+5%` / `+7%` / `+20%`, kill heal `+1%` / `+1%` / `+5%` Max HP on melee kill, faster walk & hit recovery.

---

## 3. Summary of Changes (`file:line`)

### Shared Class Skill Infrastructure & Legacy Cleanup
- `Source/player.h:36-90`, `Source/player.h:434-435`, `Source/player.h:554-675`: Added constants (`BulwarkMaxResistance = 85`, `ClassSkillDurationTicksDefault = 200`, `ArcaneSurgeDurationTicks = 160`, `ClassSkillCooldownTicks = 500`), `kClassSkillLevelScalePct` lookup table and `constexpr` integer helpers, replaced `adrenalineActiveTicks`/`adrenalineCooldownTicks` with `classSkillActiveTicks`/`classSkillCooldownTicks`, and added `GetReworkedClassSkill()`, `IsReworkedClassSkill()`, `GetClassSkillDurationTicks()`, per-skill `Is*Active()` predicates, 11 level-scaled bonus getters (`GetBulwark*`, `GetDeadeye*`, `GetArcaneSurge*`, `GetInnerFocus*`, `GetAdrenaline*`), and `IsUnarmedOrStaff()`.
- `Source/msg.cpp:1563-1651`, `Source/spells.cpp:186-231`, `Source/player.cpp:2122-2125`, `Source/player.cpp:3250-3265`, `Source/player.cpp:3420-3500`, `Source/diablo.cpp:755-756`, `Source/track.cpp:97-120`, `Source/controls/plrctrls.cpp:2096-2107`: Generalized instant off-GCD self-cast activation, 25s post-expiry cooldown tick-down, non-repeat guards, and gamepad casting across all 5 reworked class skills.
- **Removed legacy Adrenaline/Rage stat & flag fixup code:**
  - Removed temporary `+1.5×Lvl` STR/VIT and `+1×Lvl` DEX mutations in `Source/items.cpp:2860-2873`.
  - Removed Slayer hit-recovery immunity in `Source/player.cpp:2841-2850`.
  - Removed obsolete `SpellFlag::RageActive | SpellFlag::RageCooldown` bit-clearing fixups in `Source/player.cpp:2655-2665`, `Source/player.cpp:2911-2920`, `Source/loadsave.cpp:600-605`, `Source/missiles.cpp:1211-1220`, `Source/msg.cpp:1640-1649`, and `Source/spells.cpp:218-231`.
  - Replaced legacy cursor-mode fallback handlers (`AddItemRepair`, `AddStaffRecharge`, `AddTrapDisarm`) in `Source/missiles.cpp:2595-2626` and added Monk `SpellType::Skill` handling in `AddSearch` at `Source/missiles.cpp:1687-1702`.

### Per-Skill Implementation
1. **Warrior — Bulwark (`SpellID::ItemRepair`, 10s / 25s):**
   - Level-scaled AC bonus (`+8%`..`+35%`) via `int64_t` intermediate in `Player::GetArmor()` (`Source/player.h:680-693`).
   - Level-scaled All Res bonus (`+5%`..`+20%`, 85% cap) in `CalcPlrItemVals()` (`Source/items.cpp:2941-2952`).
   - Level-scaled damage reduction (`-6%`..`-25%`) via `int64_t` intermediate in `ApplyPlrDamage()` (`Source/player.cpp:3032-3038`).
   - Hit-recovery immunity in `StartPlrHit()` (`Source/player.cpp:2841-2843`).
   - No `2×Lvl` melee reflect mechanic exists.
2. **Rogue — Deadeye (`SpellID::TrapDisarm`, 10s / 25s):**
   - Level-scaled To-Hit bonus (`+10`..`+40`) in `Player::GetRangedToHit()` (`Source/player.h:730-740`).
   - Faster bow speed via existing `ItemSpecialEffect::FasterAttack` speed tier in `Source/items.cpp:2869-2873` and `StartRangeAttack()` (`Source/player.cpp:274-288`).
   - Level-scaled crit chance (`5%`..`20%`, `2×` physical) on arrows in `MonsterMHit()` (`Source/missiles.cpp:263-264`) and `Plr2PlrMHit()` (`Source/missiles.cpp:414-418`).
   - Piercing arrows via `Missile::isPiercingArrow` / `lastPiercedMonsterId` in `Source/missiles.h:140-141`, `CheckMissileCol()` (`Source/missiles.cpp:469-490`), `AddElementalArrow()` (`Source/missiles.cpp:1750-1752`), and `AddArrow()` (`Source/missiles.cpp:1790-1792`).
   - Passive trap disarm on object interaction in `OperateObject()` (`Source/objects.cpp:4588-4605`).
3. **Sorcerer — Arcane Surge (`SpellID::StaffRecharge`, 8s / 25s):**
   - Level-scaled All Spell Levels bonus (`+1`..`+2`) in `Player::GetSpellLevel()` (`Source/player.h:788-796`).
   - Faster cast via existing animation frame-skipping (`skippedAnimationFrames = 2`) in `StartSpell()` (`Source/player.cpp:340-349`).
   - Lowers monster elemental immunities to `75%` res (`dam >>= 2`) in `MonsterMHit()` (`Source/missiles.cpp:211-220`, `Source/missiles.cpp:268-272`) and `ProcessAcidPuddle()` (`Source/missiles.cpp:3220-3231`).
   - No `-50%` mana cost reduction.
4. **Monk — Inner Focus (`SpellID::Search` as `SpellType::Skill`, 10s / 25s):**
   - Faster attack & walk speed via existing `ItemSpecialEffect::FasterWalk` and `ItemSpecialEffect::FasterAttack` tiers in `Source/items.cpp:2863-2868` and `StartWalkAnimation()` (`Source/player.cpp:176-177`).
   - Level-scaled unarmed/staff dodge (`+3%`..`+15%`) in `MonsterAttackPlayer()` (`Source/monster.cpp:1215-1216`), `PlayerMHit()` (`Source/missiles.cpp:1132-1134`), `PlrHitPlr()` (`Source/player.cpp:894-896`), and `Plr2PlrMHit()` (`Source/missiles.cpp:397-399`).
   - Level-scaled life leech (`1%`..`4%`) & mana leech (`1%`..`3%`) combined cleanly with gear leech in `int64_t` 1/64 fixed-point math (`std::max<int64_t>(1, (static_cast<int64_t>(pct) * dam) / 100)`) in `PlrHitMonst()` (`Source/player.cpp:758-789`) — no double-triggering and no integer truncation to 0 on normal hits.
5. **Slayer — Adrenaline (`SpellID::Rage`, 10s / 25s):**
   - Level-scaled melee damage (`+5%`..`+20%`) via `int64_t` intermediate in `PlrHitMonst()` (`Source/player.cpp:716-718`) and `PlrHitPlr()` (`Source/player.cpp:916-918`).
   - Faster walk speed & faster hit recovery via existing `ItemSpecialEffect::FasterWalk | ItemSpecialEffect::FasterHitRecovery` tiers in `Source/items.cpp:2860-2862` and `StartWalkAnimation()` (`Source/player.cpp:176-177`).
   - Level-scaled Max HP restored on melee kill (`+1%`..`+5%`, clamped to current `_pMaxHP`, never altering `_pMaxHP`/`_pMaxHPBase`) in `PlrHitMonst()` (`Source/player.cpp:791-801`).

### UI, Tooltips & Docs (1:1 Parity)
- `Source/spelldat.cpp:49-51`: Updated display names (`Bulwark`, `Arcane Surge`, `Deadeye`) and removed `AllowedInTown` from Bulwark/Arcane Surge while leaving all 8 Guard-hashed numeric fields untouched. (Untouched in level-scaling commit.)
- `Source/panels/spell_list.hpp:20-26`, `Source/panels/spell_list.cpp:311-390`, `Source/panels/spell_list.cpp:489-495`, `Source/panels/spell_book.cpp:160-168`, `Source/control.cpp:1130-1138`: Generalized radial HUD timer overlays and floating status icon to all 5 class skills; Spellbook summaries and hover tooltips dynamically format the exact scaled numeric values for `player._pLevel`.
- `Source/panels/charpanel.cpp:95-99`, `Source/panels/charpanel.cpp:170-188`: Reflected active level-scaled Bulwark AC, Deadeye ranged To-Hit, and Adrenaline melee damage live (highlighted in blue) on the Character Sheet.
- `README.md:82-90` & `README-PL.md:77-85`: Updated English and Polish class-skill tables 1:1 with code, documenting Lv 1–50 deterministic scaling.

---

## 4. Build & Test Results
- **Overlay parity:** `python3 tools/sync-overlay.py --check` -> `[overlay] PARITY OK (0 diffs)` (`exit=0`).
- **Strict `-Wall -Wextra -Werror` compilation (Win64 MinGW GCC 13):** All 8 modified `.cpp` TUs (`Source/items.cpp`, `Source/player.cpp`, `Source/monster.cpp`, `Source/missiles.cpp`, `Source/panels/charpanel.cpp`, `Source/panels/spell_list.cpp`, `Source/panels/spell_book.cpp`, `Source/control.cpp`) compiled with **0 warnings / 0 errors (`exit=0`)**.
- **Synchronous Win64 Release Build & Binary Verification:** Linked against official `libdx_eternity_guard-win64.a` and static OpenAL Soft 1.23.1; `tools/verify-binary.py` passed (`SHA-256 MATCH OK`, `DLL ALLOWLIST OK`, `CHAOS/SECRET SCAN OK`, `DX-Eternity Beta v0.9j`, `exit=0`).
- **Dedicated GoogleTest Suite (`class_skills_rebalance_test`):** **7/7 passed (`exit=0`)**, verifying `kClassSkillLevelScalePct` clamping (`clvl <= 0`, `clvl > 50`), exact breakpoints (`Lv 1 = 100%`, `Lv 27 = 150%`, `Lv 50 = 400%`), strict monotonicity across `1..50`, `int64_t` overflow safety on `INT_MAX`, minimum floor `>= 1`, live Lv 1/27/50 skill combat mechanics, and dynamic level-scaled tooltips. Targeted `ctest` (`InvTest` + `ClassSkillsRebalance`) passed **21/21 (`exit=0`)**.

---

## 5. Server-Side Parity & Anti-Cheat Notes for `dx-eternity-realm` & `dx-eternity-guard` (Unmodified)
- **`dx-eternity-guard` Parity (Confirmed Safe):** `Source/spelldat.cpp` was not modified by level scaling, `PlayerPack` (`1262B`) layout is unchanged, and all 8 `dx-eternity-guard` hashed `SpellsData` columns (`bookCost10`, `staffCost10`, `sManaCost`, `sBookLvl`, `sStaffLvl`, `minInt`, `sStaffMin`, `sStaffMax` in `dx-eternity-guard/src/dx_eternity_guard.cpp:877-902`) are untouched. Official `libdx_eternity_guard-win64.a` links and verifies cleanly.
- **`dx-eternity-realm` Parity (Read-Only Audit):** Because the rebalanced Lv 50 values serve as the upper ceiling and Lv 1–49 values strictly scale *down* (`25%..94.5%` of Lv 50), character-level scaling introduces **zero new client-exceeds-server ceiling desyncs** beyond the Lv 50 parity updates already identified:
  1. **Slayer Adrenaline damage ceiling (`Server/game/item_verifier.cpp:2449-2528` — `CalculatePlayerEquippedStats()`):** Replace legacy `adrenalineStr`/`adrenalineVit` (`+1.5×Lvl` STR/VIT) in `peakClassDamageMod` with the scaled Adrenaline melee multiplier (`+5%..+20%`, capped at `+20%` at Lv 50) for `HeroClass::Barbarian`. Keep `walkSpeedTier >= 2` (`FasterWalk`, 19 tiles/s @20Hz / 24 tiles/s @25Hz).
  2. **Sorcerer Arcane Surge spell ceiling & immunity audit (`Server/anticheat/anomaly_detector.cpp:130-209` — `EstimateMaxSpellHit()`):** Include `+1` (Lv 1–49) / `+2` (Lv 50) `bonusSlvl` (allowing `effSlvl` up to `22` at Lv 50 with gear) for `HeroClass::Sorcerer`. Faster cast (6 ticks/cast = 300ms @20Hz / 240ms @25Hz) already stays within `minAttackIntervalMs` (`180ms` / `144ms`), and Sorcerer spells can deal `25%` (`75%` res) damage against elemental-immune monsters.
  3. **Rogue Deadeye piercing arrows & bow cadence (`Server/anticheat/anomaly_detector.cpp:247-260` — `CalculateAuthoritativeCombatCeiling()`):** Allow same-tick multi-target kill burst folding for `HeroClass::Rogue` (piercing arrows). `2×` physical crit is already covered by `multiplier = 2` in `item_verifier.cpp:2513`, and `FasterAttack` bow cadence (5 ticks/shot = 250ms @20Hz / 200ms @25Hz) stays within current ceilings.
  4. **Monk Inner Focus (when Monk is enabled on Closed Realm) (`Server/anticheat/anomaly_detector.cpp:248-298`):** Grant `HeroClass::Monk` `walkSpeedTier >= 2` (`FasterWalk`, 19/24 tiles/s) and `FasterAttack` cadence (`120ms` / `96ms`).
  5. **Warrior Bulwark:** Purely defensive (`+8%..+35%` AC, `+5%..+20%` All Res up to 85%, `-6%..-25%` damage taken, FHR immunity; no reflect, no DPS/velocity increase); no server ceiling changes required.
