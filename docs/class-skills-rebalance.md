# Class Skills Rebalance Summary

## 1. Branch & Commit
- **Branch:** `balance/class-skills-rebalance` (created from `main`)
- **Implementation Commit:** `06c56fd` (`06c56fde990ad9d8ba9765cfe7f60fc7fd620163`)

---

## 2. Summary of Changes (`file:line`)

### Shared Class Skill Infrastructure & Legacy Cleanup
- `Source/player.h:36-39`, `Source/player.h:384-385`, `Source/player.h:505-571`: Added constants (`BulwarkMaxResistance = 85`, `ClassSkillDurationTicksDefault = 200`, `ArcaneSurgeDurationTicks = 160`, `ClassSkillCooldownTicks = 500`), replaced `adrenalineActiveTicks`/`adrenalineCooldownTicks` with `classSkillActiveTicks`/`classSkillCooldownTicks`, and added `GetReworkedClassSkill()`, `IsReworkedClassSkill()`, `GetClassSkillDurationTicks()`, per-skill `Is*Active()` predicates, and `IsUnarmedOrStaff()`.
- `Source/msg.cpp:1563-1651`, `Source/spells.cpp:186-231`, `Source/player.cpp:2122-2125`, `Source/player.cpp:3250-3265`, `Source/player.cpp:3420-3500`, `Source/diablo.cpp:755-756`, `Source/track.cpp:97-120`, `Source/controls/plrctrls.cpp:2096-2107`: Generalized instant off-GCD self-cast activation, 25s post-expiry cooldown tick-down, non-repeat guards, and gamepad casting across all 5 reworked class skills.
- **Removed legacy Adrenaline/Rage stat & flag fixup code:**
  - Removed temporary `+1.5×Lvl` STR/VIT and `+1×Lvl` DEX mutations in `Source/items.cpp:2860-2873`.
  - Removed Slayer hit-recovery immunity in `Source/player.cpp:2841-2850`.
  - Removed obsolete `SpellFlag::RageActive | SpellFlag::RageCooldown` bit-clearing fixups in `Source/player.cpp:2655-2665`, `Source/player.cpp:2911-2920`, `Source/loadsave.cpp:600-605`, `Source/missiles.cpp:1211-1220`, `Source/msg.cpp:1640-1649`, and `Source/spells.cpp:218-231`.
  - Replaced legacy cursor-mode fallback handlers (`AddItemRepair`, `AddStaffRecharge`, `AddTrapDisarm`) in `Source/missiles.cpp:2595-2626` and added Monk `SpellType::Skill` handling in `AddSearch` at `Source/missiles.cpp:1687-1702`.

### Per-Skill Implementation
1. **Warrior — Bulwark (`SpellID::ItemRepair`, 10s / 25s):**
   - `+35% AC` in `Player::GetArmor()` (`Source/player.h:576-589`).
   - `+20% All Res (85% cap)` in `CalcPlrItemVals()` (`Source/items.cpp:2941-2951`).
   - `-25% damage taken` in `ApplyPlrDamage()` (`Source/player.cpp:3031-3037`).
   - Hit-recovery immunity in `StartPlrHit()` (`Source/player.cpp:2841-2843`).
   - No `2×Lvl` melee reflect mechanic exists.
2. **Rogue — Deadeye (`SpellID::TrapDisarm`, 10s / 25s):**
   - `+40 To-Hit` in `Player::GetRangedToHit()` (`Source/player.h:626-636`).
   - Faster bow speed via existing `ItemSpecialEffect::FasterAttack` speed tier in `Source/items.cpp:2869-2873` and `StartRangeAttack()` (`Source/player.cpp:274-288`).
   - `20%` crit (`2×` physical) on arrows in `MonsterMHit()` (`Source/missiles.cpp:263-264`) and `Plr2PlrMHit()` (`Source/missiles.cpp:414-418`).
   - Piercing arrows via `Missile::isPiercingArrow` / `lastPiercedMonsterId` in `Source/missiles.h:140-141`, `CheckMissileCol()` (`Source/missiles.cpp:469-490`), `AddElementalArrow()` (`Source/missiles.cpp:1750-1752`), and `AddArrow()` (`Source/missiles.cpp:1790-1792`).
   - Passive trap disarm on object interaction in `OperateObject()` (`Source/objects.cpp:4588-4605`).
3. **Sorcerer — Arcane Surge (`SpellID::StaffRecharge`, 8s / 25s):**
   - `+2 All Spell Levels` in `Player::GetSpellLevel()` (`Source/player.h:684-692`).
   - Faster cast via existing animation frame-skipping (`skippedAnimationFrames = 2`) in `StartSpell()` (`Source/player.cpp:340-349`).
   - Lowers monster elemental immunities to `75%` res (`dam >>= 2`) in `MonsterMHit()` (`Source/missiles.cpp:211-220`, `Source/missiles.cpp:268-272`) and `ProcessAcidPuddle()` (`Source/missiles.cpp:3220-3231`).
   - No `-50%` mana cost reduction.
4. **Monk — Inner Focus (`SpellID::Search` as `SpellType::Skill`, 10s / 25s):**
   - Faster attack & walk speed via existing `ItemSpecialEffect::FasterWalk` and `ItemSpecialEffect::FasterAttack` tiers in `Source/items.cpp:2863-2868` and `StartWalkAnimation()` (`Source/player.cpp:176-177`).
   - `+15%` unarmed/staff dodge in `MonsterAttackPlayer()` (`Source/monster.cpp:1215-1216`), `PlayerMHit()` (`Source/missiles.cpp:1132-1134`), `PlrHitPlr()` (`Source/player.cpp:893-895`), and `Plr2PlrMHit()` (`Source/missiles.cpp:397-399`).
   - `4%` life leech & `3%` mana leech combined cleanly with gear leech in 1/64 fixed-point math (`std::max(1, pct * dam / 100)`) in `PlrHitMonst()` (`Source/player.cpp:758-789`) — no double-triggering and no integer truncation to 0 on normal hits.
5. **Slayer — Adrenaline (`SpellID::Rage`, 10s / 25s):**
   - `+20%` melee damage in `PlrHitMonst()` (`Source/player.cpp:716-718`) and `PlrHitPlr()` (`Source/player.cpp:915-917`).
   - Faster walk speed & faster hit recovery via existing `ItemSpecialEffect::FasterWalk | ItemSpecialEffect::FasterHitRecovery` tiers in `Source/items.cpp:2860-2862` and `StartWalkAnimation()` (`Source/player.cpp:176-177`).
   - `+5% Max HP` restored on melee kill (clamped to current `_pMaxHP`, never altering `_pMaxHP`/`_pMaxHPBase`) in `PlrHitMonst()` (`Source/player.cpp:791-800`).

### UI, Tooltips & Docs (1:1 Parity)
- `Source/spelldat.cpp:49-51`: Updated display names (`Bulwark`, `Arcane Surge`, `Deadeye`) and removed `AllowedInTown` from Bulwark/Arcane Surge while leaving all 8 Guard-hashed numeric fields untouched.
- `Source/panels/spell_list.hpp:20-24`, `Source/panels/spell_list.cpp:93-106`, `Source/panels/spell_list.cpp:287-448`, `Source/panels/spell_book.cpp:152-169`, `Source/control.cpp:1130-1138`: Generalized radial HUD timer overlays and floating status icon to all 5 class skills; added exact 1:1 skill names (including `"Inner Focus"` for Monk's `SpellID::Search` skill while preserving `"Search"` for scrolls), durations/CDs, and effect tooltips.
- `Source/panels/charpanel.cpp:95-99`, `Source/panels/charpanel.cpp:170-185`: Reflected active Bulwark AC, Deadeye ranged To-Hit, and Adrenaline melee damage live (highlighted in blue) on the Character Sheet.
- `README.md:82-90` & `README-PL.md:77-85`: Updated English and Polish class-skill tables 1:1 with code.

---

## 3. Build & Test Results
- **Overlay parity:** `python3 tools/sync-overlay.py` -> `[overlay] PARITY OK (0 diffs)`.
- **Build:** Compiled full `libdevilutionx` and all test executables natively via CMake + Ninja (`-DBUILD_TESTING=ON -DDX_USE_GUARD_STUB=ON`). Recompiled all 16 modified `.cpp` units cleanly with **0 errors and 0 new warnings**.
- **Existing DevilutionX unit/integration suite (`ctest`):** **204/213 passed**. All 9 failures are pre-existing DX:Eternity-specific deviations unrelated to this rebalance (`Drlg_l3` L12 Hive stairs, `Drlg_l4` L14 Crypt stairs, `PackTest.UnPackItem_hellfire`, `NetPackTest.UnPackNetPlayer_invalid_monsterItemLevel`, `Stores.AddStoreHoldRepair_*`, `Timedemo.WarriorLevel1to2` missing retail MPQ, `Writehero.pfile_write_hero`). All `PlayerTest.*`, `MissilesTest.*`, `AnimationInfoTest.*`, `InvTest.*`, and `PackTest.*` (non-Hellfire) tests passed.
- **Dedicated rebalance GTest verification (`class_skills_rebalance_test`):** **6/6 passed** (`WarriorBulwark`, `RogueDeadeye`, `SorcererArcaneSurge`, `MonkInnerFocusLeechAndDodge`, `SlayerAdrenaline`, `DisplayNamesAndLabels`), verifying all durations/CDs, Bulwark AC/res cap/-25% dmg/FHR immunity, Deadeye +40 To-Hit/FasterAttack bow frame skip/piercing arrows/20% crit/passive trap disarm, Arcane Surge +2 spell levels/no -50% mana cut/faster cast frame skip/75% immunity break, Monk unarmed & staff 4%/3% leech without truncation or double-triggering + unarmed/staff predicate, and Slayer +20% melee dmg/+5% Max HP on melee kill with zero STR/VIT/DEX/MaxHP mutations and FasterHitRecovery (no FHR immunity).

---

## 4. Server-Side Parity & Anti-Cheat Notes for `dx-eternity-realm` (Unmodified)
- **Wire & Guard Compatibility (No breakage):** `PlayerPack` (`1262B`) layout and all 8 `dx-eternity-guard` hashed `SpellsData` columns (`bookCost10`, `staffCost10`, `sManaCost`, `sBookLvl`, `sStaffLvl`, `minInt`, `sStaffMin`, `sStaffMax`) are unchanged.
- **Recommended `dx-eternity-realm` updates:**
  1. **Slayer Adrenaline damage ceiling (`Server/game/item_verifier.cpp:2449-2528` — `CalculatePlayerEquippedStats()`):** Remove legacy `adrenalineStr`/`adrenalineVit` (`+1.5×Lvl` STR/VIT) scaling from `peakClassDamageMod` and instead apply a `+20%` (`* 6 / 5`) melee single-hit multiplier for `HeroClass::Barbarian`. Keep `walkSpeedTier >= 2` (`FasterWalk`, 19 tiles/s @20Hz / 24 tiles/s @25Hz).
  2. **Sorcerer Arcane Surge spell ceiling & immunity audit (`Server/anticheat/anomaly_detector.cpp:130-209` — `EstimateMaxSpellHit()`):** Include `+2` `bonusSlvl` (and allow `effSlvl` up to `22` when combined with +All Spell Levels gear) for `HeroClass::Sorcerer`. Note that faster cast (6 ticks/cast = 300ms @20Hz / 240ms @25Hz) already stays within `minAttackIntervalMs` (`180ms` / `144ms`), and Sorcerer spells can now deal `25%` (`75%` res) damage against elemental-immune monsters.
  3. **Rogue Deadeye piercing arrows & bow cadence (`Server/anticheat/anomaly_detector.cpp:247-260` — `CalculateAuthoritativeCombatCeiling()`):** Allow same-tick multi-target kill burst folding for `HeroClass::Rogue` (piercing arrows can kill lined-up targets on the same tick). Rogue's `2×` physical crit is already covered by `multiplier = 2` in `item_verifier.cpp`, and `FasterAttack` bow cadence (5 ticks/shot = 250ms @20Hz / 200ms @25Hz) is within current attack interval ceilings (optionally align `minAttackIntervalMs` to `FasterAttack` tier `120ms` / `96ms`).
  4. **Monk Inner Focus (when Monk is enabled on Closed Realm) (`Server/anticheat/anomaly_detector.cpp:248-298`):** Grant `HeroClass::Monk` `walkSpeedTier >= 2` (`FasterWalk`, 19/24 tiles/s) and `FasterAttack` cadence (`120ms` / `96ms`).
  5. **Warrior Bulwark:** Purely defensive (no melee reflect, no DPS/velocity increase); no server ceiling changes required.
