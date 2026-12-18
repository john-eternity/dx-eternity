/**
 * @file trigs.h
 *
 * Interface of functionality for triggering events when the player enters an area.
 */
#pragma once

#include <cstdint>

#include "engine/point.hpp"
#include "interfac.h"
#include "levels/gendung.h"

namespace devilution {

#define MAXTRIGGERS 8

struct TriggerStruct {
	WorldTilePosition position;
	interface_mode _tmsg;
	int _tlvl;
};

extern bool trigflag;
extern int numtrigs;
extern TriggerStruct trigs[MAXTRIGGERS];
extern int TWarpFrom;

void InitNoTriggers();
void ResetTormentSessionTownWarps() noexcept;
void UnlockTormentSessionTownWarpForLevel(uint8_t level) noexcept;
void UnlockTormentSessionTownWarpForDungeonType(dungeon_type type) noexcept;
uint8_t GetTormentSessionTownWarps() noexcept;
bool IsWarpOpen(dungeon_type type);
bool IsReliquaryPortalOpenInTown();
bool IsOnReliquaryPortalFootprint(Point cursor, Point portalPos);
struct Player;
enum class HeroClass : uint8_t;
enum _sfx_id : int16_t;
enum class ReliquarySpeechCue : uint8_t {
	BadFeeling47,
	CannotDoThat37,
};
_sfx_id ResolveReliquaryCutSpeechSfx(HeroClass cls, ReliquarySpeechCue cue) noexcept;
struct ReliquaryWarpTarget {
	uint8_t level;
	dungeon_type levelType;
};
ReliquaryWarpTarget ResolveReliquaryWarpUpTarget(uint8_t fromLevel, bool sessionUnlocked) noexcept;
bool PlayerHasUnsealingEmber(const Player &player) noexcept;
bool TryUnlockCathedral4ReliquaryEntrance(Player &player);
void InitTownTriggers();
void InitL1Triggers();
void InitL2Triggers();
void InitL3Triggers();
void InitL4Triggers();
void EnsureLevel15DiabloTrigger();
void InitHiveTriggers();
void InitCryptTriggers();
void InitSKingTriggers();
void InitSChambTriggers();
void InitPWaterTriggers();
void InitVPTriggers();
void Freeupstairs();
void CheckTrigForce();
void CheckTriggers();

/**
 * @brief Check if the provided position is in the entrance boundary of the entrance.
 * @param entrance The entrance to check.
 * @param position The position to check against the entrance boundary.
 */
bool EntranceBoundaryContains(Point entrance, Point position);

} // namespace devilution
