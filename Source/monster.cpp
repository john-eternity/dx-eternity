/**
 * @file monster.cpp
 *
 * Implementation of monster functionality, AI, actions, spawning, loading, etc.
 */
#include "monster.h"

#include <climits>
#include <cstdint>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <vector>

#include <fmt/core.h>
#include <fmt/format.h>

#include "control.h"
#include "cursor.h"
#include "dead.h"
#include "engine/load_cl2.hpp"
#include "engine/load_file.hpp"
#include "engine/points_in_rectangle_range.hpp"
#include "engine/random.hpp"
#include "engine/render/clx_render.hpp"
#include "engine/sound_position.hpp"
#include "engine/trn.hpp"
#include "engine/world_tile.hpp"
#include "init.h"
#include "levels/crypt.h"
#include "levels/drlg_l4.h"
#include "levels/reliquary_patrol.h"
#include "levels/reliquary_wfc.h"
#include "levels/themes.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "minitext.h"
#include "missiles.h"
#include "movie.h"
#include "net/realm_client.h"
#include "options.h"
#include "qol/floatingnumbers.h"
#include "spelldat.h"
#include "storm/storm_net.hpp"
#include "towners.h"
#include "utils/cl2_to_clx.hpp"
#include "utils/clx_decode.hpp"
#include "utils/clx_encode.hpp"
#include "utils/endian.hpp"
#include "utils/file_name_generator.hpp"
#include "utils/language.h"
#include "utils/stdcompat/string_view.hpp"
#include "utils/str_cat.hpp"
#include "utils/utf8.hpp"

#if defined(_DEBUG) || defined(DX_DEV_CHEATS)
#include "debug.h"
#endif

namespace devilution {

extern Point CryptUpStairsMegaPos;
extern Point CryptDownStairsMegaPos;
extern Rectangle AndarielSanctuaryMegaRect;
extern Point AndarielSanctuaryWorldCenter;
extern Rectangle AndarielSanctuaryWorldBounds;

CMonster LevelMonsterTypes[MaxLvlMTypes];
size_t LevelMonsterTypeCount;
Monster Monsters[MaxMonsters];
int ActiveMonsters[MaxMonsters];
size_t ActiveMonsterCount;
/** Tracks the total number of monsters killed per monster_id. */
int MonsterKillCounts[NUM_MTYPES];
bool sgbSaveSoundOn;

namespace {

constexpr int NightmareToHitBonus = 85;
constexpr int HellToHitBonus = 120;

constexpr int NightmareAcBonus = 50;
constexpr int HellAcBonus = 80;

/** Tracks which missile files are already loaded */
size_t totalmonsters;
int monstimgtot;
int uniquetrans;

constexpr const std::array<_monster_id, 12> SkeletonTypes {
	MT_WSKELAX,
	MT_TSKELAX,
	MT_RSKELAX,
	MT_XSKELAX,
	MT_WSKELBW,
	MT_TSKELBW,
	MT_RSKELBW,
	MT_XSKELBW,
	MT_WSKELSD,
	MT_TSKELSD,
	MT_RSKELSD,
	MT_XSKELSD,
};

/** Maps from monster action to monster animation letter. */
constexpr char Animletter[7] = "nwahds";

size_t GetNumAnims(const MonsterData &monsterData)
{
	return monsterData.hasSpecial ? 6 : 5;
}

void ApplyMonsterTRN(CMonster &monst, const uint8_t *colorTranslations)
{
	const size_t numAnims = GetNumAnims(*monst.data);
	for (size_t i = 0; i < numAnims; i++) {
		if (i == 1 && IsAnyOf(monst.type, MT_COUNSLR, MT_MAGISTR, MT_CABALIST, MT_ADVOCATE, MT_LICH, MT_ARCHLICH)) {
			continue;
		}

		AnimStruct &anim = monst.anims[i];
		if (!anim.sprites) {
			continue;
		}
		if (anim.sprites->isSheet()) {
			ClxApplyTrans(ClxSpriteSheet { anim.sprites->sheet() }, colorTranslations);
		} else {
			ClxApplyTrans(ClxSpriteList { anim.sprites->list() }, colorTranslations);
		}
	}
}

void InitMonsterTRN(CMonster &monst)
{
	char path[64];
	*BufCopy(path, "monsters\\", monst.data->trnFile, ".trn") = '\0';
	std::array<uint8_t, 256> colorTranslations;
	LoadFileInMem(path, colorTranslations);
	std::replace(colorTranslations.begin(), colorTranslations.end(), 255, 0);

	ApplyMonsterTRN(monst, colorTranslations.data());
}

void InitMonster(Monster &monster, Direction rd, size_t typeIndex, Point position)
{
	monster.direction = rd;
	monster.position.tile = position;
	monster.position.future = position;
	monster.position.old = position;
	monster.levelType = typeIndex;
	monster.mode = MonsterMode::Stand;
	monster.animInfo = {};
	monster.changeAnimationData(MonsterGraphic::Stand);
	monster.animInfo.tickCounterOfCurrentFrame = GenerateRnd(monster.animInfo.ticksPerFrame - 1);
	monster.animInfo.currentFrame = GenerateRnd(monster.animInfo.numberOfFrames - 1);

	int maxhp = monster.data().hitPointsMinimum + GenerateRnd(monster.data().hitPointsMaximum - monster.data().hitPointsMinimum + 1);
	if (monster.type().type == MT_DIABLO && !gbIsHellfire) {
		maxhp /= 2;
	}
	monster.maxHitPoints = maxhp << 6;

	if (!gbIsMultiplayer)
		monster.maxHitPoints = std::max(monster.maxHitPoints / 2, 64);

	monster.hitPoints = monster.maxHitPoints;
	monster.ai = monster.data().ai;
	monster.intelligence = monster.data().intelligence;
	monster.goal = MonsterGoal::Normal;
	monster.goalVar1 = 0;
	monster.goalVar2 = 0;
	monster.goalVar3 = 0;
	monster.pathCount = 0;
	monster.isInvalid = false;
	monster.uniqueType = UniqueMonsterType::None;
	monster.acidNovaCooldown = 0;
	monster.acidWallCooldown = 0;
	monster.boneSpiritCooldown = 0;
	monster.guardianCooldown = 0;
	monster.defilerFirePuddleCooldown = 0;
	monster.defilerAwakened = false;
	monster.activeForTicks = 0;
	monster.lightId = NO_LIGHT;
	monster.rndItemSeed = AdvanceRndSeed();
	monster.aiSeed = AdvanceRndSeed();
	monster.whoHit = 0;
	monster.minDamage = monster.data().minDamage;
	monster.maxDamage = monster.data().maxDamage;
	monster.minDamageSpecial = monster.data().minDamageSpecial;
	monster.maxDamageSpecial = monster.data().maxDamageSpecial;
	monster.armorClass = monster.data().armorClass;
	monster.resistance = monster.data().resistance;
	monster.leader = Monster::NoLeader;
	monster.leaderRelation = LeaderRelation::None;
	monster.flags = monster.data().abilityFlags;
	monster.talkMsg = TEXT_NONE;

	if (monster.ai == MonsterAIID::Gargoyle) {
		monster.changeAnimationData(MonsterGraphic::Special);
		monster.animInfo.currentFrame = 0;
		monster.flags |= MFLAG_ALLOW_SPECIAL;
		monster.mode = MonsterMode::SpecialMeleeAttack;
	}

	if (sgGameInitInfo.nDifficulty == DIFF_NIGHTMARE) {
		monster.maxHitPoints = 3 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 100 : 50) << 6;
		else
			monster.maxHitPoints += 100 << 6;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = 2 * (monster.minDamage + 2);
		monster.maxDamage = 2 * (monster.maxDamage + 2);
		monster.minDamageSpecial = 2 * (monster.minDamageSpecial + 2);
		monster.maxDamageSpecial = 2 * (monster.maxDamageSpecial + 2);
		monster.armorClass += NightmareAcBonus;
	} else if (sgGameInitInfo.nDifficulty == DIFF_HELL) {
		monster.maxHitPoints = 4 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 200 : 100) << 6;
		else
			monster.maxHitPoints += 200 << 6;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = 4 * monster.minDamage + 6;
		monster.maxDamage = 4 * monster.maxDamage + 6;
		monster.minDamageSpecial = 4 * monster.minDamageSpecial + 6;
		monster.maxDamageSpecial = 4 * monster.maxDamageSpecial + 6;
		monster.armorClass += HellAcBonus;
		monster.resistance = monster.data().resistanceHell;
	} else if (sgGameInitInfo.nDifficulty == DIFF_TORMENT) {
		monster.maxHitPoints = 4 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 200 : 100) << 6;
		else
			monster.maxHitPoints += 200 << 6;
		monster.maxHitPoints = (monster.maxHitPoints * 130) / 100;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = ((4 * monster.minDamage + 6) * 130) / 100;
		monster.maxDamage = ((4 * monster.maxDamage + 6) * 130) / 100;
		monster.minDamageSpecial = ((4 * monster.minDamageSpecial + 6) * 130) / 100;
		monster.maxDamageSpecial = ((4 * monster.maxDamageSpecial + 6) * 130) / 100;
		monster.armorClass = ((monster.armorClass + HellAcBonus) * 130) / 100;
		monster.resistance = monster.data().resistanceHell;
	}
}

bool CanPlaceMonster(Point position)
{
	return InDungeonBounds(position)
	    && dMonster[position.x][position.y] == 0
	    && dPlayer[position.x][position.y] == 0
	    && !IsTileVisible(position)
	    && !TileContainsSetPiece(position)
	    && !IsTileOccupied(position);
}

void PlaceMonster(int i, size_t typeIndex, Point position)
{
	if (LevelMonsterTypes[typeIndex].type == MT_NAKRUL) {
		for (size_t j = 0; j < ActiveMonsterCount; j++) {
			if (Monsters[j].levelType == typeIndex) {
				return;
			}
		}
	}
	dMonster[position.x][position.y] = i + 1;

	auto rd = static_cast<Direction>(GenerateRnd(8));
	InitMonster(Monsters[i], rd, typeIndex, position);
}

bool IsInCrypt4SanctuaryExclusionZone(Point pt)
{
	if (currlevel != 24 || setlevel)
		return false;
	if (AndarielSanctuaryWorldBounds.size.width <= 0 || AndarielSanctuaryWorldBounds.size.height <= 0)
		return false;
	constexpr int kSanctuaryExclusionPadding = 4;
	const int minX = AndarielSanctuaryWorldBounds.position.x - kSanctuaryExclusionPadding;
	const int minY = AndarielSanctuaryWorldBounds.position.y - kSanctuaryExclusionPadding;
	const int maxX = AndarielSanctuaryWorldBounds.position.x + AndarielSanctuaryWorldBounds.size.width + kSanctuaryExclusionPadding;
	const int maxY = AndarielSanctuaryWorldBounds.position.y + AndarielSanctuaryWorldBounds.size.height + kSanctuaryExclusionPadding;
	return pt.x >= minX && pt.x < maxX && pt.y >= minY && pt.y < maxY;
}

bool IsInCryptStairExclusionZone(Point pt)
{
	if (setlevel || currlevel < 21 || currlevel > 23)
		return false;

	constexpr int kCryptUniqueStairExclusionRadius = 8;
	auto withinExclusion = [&](Point anchor) {
		return std::max(std::abs(pt.x - anchor.x), std::abs(pt.y - anchor.y)) < kCryptUniqueStairExclusionRadius;
	};

	for (int i = 0; i < numtrigs; i++) {
		if (withinExclusion(trigs[i].position))
			return true;
	}
	if (CryptUpStairsMegaPos.x >= 0 && CryptUpStairsMegaPos.y >= 0) {
		if (withinExclusion(CryptUpStairsMegaPos.megaToWorld() + Displacement { 3, 5 }))
			return true;
	}
	if (CryptDownStairsMegaPos.x >= 0 && CryptDownStairsMegaPos.y >= 0) {
		if (withinExclusion(CryptDownStairsMegaPos.megaToWorld() + Displacement { 3, 5 }))
			return true;
	}

	return false;
}

void PlaceGroup(size_t typeIndex, unsigned num, Monster *leader = nullptr, bool leashed = false)
{
	unsigned placed = 0;

	for (int try1 = 0; try1 < 10; try1++) {
		while (placed != 0) {
			ActiveMonsterCount--;
			placed--;
			const auto &position = Monsters[ActiveMonsterCount].position.tile;
			dMonster[position.x][position.y] = 0;
		}

		int xp;
		int yp;
		if (leader != nullptr) {
			int offset = GenerateRnd(8);
			auto position = leader->position.tile + static_cast<Direction>(offset);
			xp = position.x;
			yp = position.y;
		} else {
			int anchorAttempts = 0;
			do {
				xp = GenerateRnd(80) + 16;
				yp = GenerateRnd(80) + 16;
				if (++anchorAttempts >= 10000)
					return;
			} while (!CanPlaceMonster({ xp, yp })
			    || IsInCrypt4SanctuaryExclusionZone({ xp, yp })
			    || (IsReliquaryLevel(currlevel) && IsReliquaryAstralPitOrHavenTile({ xp, yp })));
		}
		int x1 = xp;
		int y1 = yp;

		const size_t monsterCap = std::min(totalmonsters, MaxMonsters);
		if (ActiveMonsterCount >= monsterCap) {
			num = 0;
		} else if (num + ActiveMonsterCount > monsterCap) {
			num = static_cast<unsigned>(monsterCap - ActiveMonsterCount);
		}

		unsigned j = 0;
		for (unsigned try2 = 0; j < num && try2 < 100; xp += Displacement(static_cast<Direction>(GenerateRnd(8))).deltaX, yp += Displacement(static_cast<Direction>(GenerateRnd(8))).deltaX) { /// BUGFIX: `yp += Point.y`
			if (!CanPlaceMonster({ xp, yp })
			    || IsInCrypt4SanctuaryExclusionZone({ xp, yp })
			    || (IsReliquaryLevel(currlevel) && IsReliquaryAstralPitOrHavenTile({ xp, yp }))
			    || (IsReliquaryLevel(currlevel) && leader != nullptr && leader->isUnique()
			        && (IsReliquaryVaultInteriorTile({ xp, yp }) || !IsReliquaryTileReachableFromEntrance({ xp, yp })))
			    || (dTransVal[xp][yp] != dTransVal[x1][y1])
			    || (leashed && (abs(xp - x1) >= 4 || abs(yp - y1) >= 4))) {
				try2++;
				continue;
			}

			PlaceMonster(ActiveMonsterCount, typeIndex, { xp, yp });
			if (leader != nullptr) {
				auto &minion = Monsters[ActiveMonsterCount];
				minion.maxHitPoints *= 2;
				minion.hitPoints = minion.maxHitPoints;
				minion.intelligence = leader->intelligence;

				if (leashed) {
					minion.setLeader(leader);
				}

				if (minion.ai != MonsterAIID::Gargoyle) {
					minion.changeAnimationData(MonsterGraphic::Stand);
					minion.animInfo.currentFrame = GenerateRnd(minion.animInfo.numberOfFrames - 1);
					minion.flags &= ~MFLAG_ALLOW_SPECIAL;
					minion.mode = MonsterMode::Stand;
				}
			}
			ActiveMonsterCount++;
			placed++;
			j++;
		}

		if (placed >= num) {
			break;
		}
	}

	if (leashed) {
		leader->packSize = placed;
	}
}

size_t GetMonsterTypeIndex(_monster_id type)
{
	for (size_t i = 0; i < LevelMonsterTypeCount; i++) {
		if (LevelMonsterTypes[i].type == type)
			return i;
	}
	return LevelMonsterTypeCount;
}

bool IsCryptStairWorldTile(Point pt)
{
	if (!InDungeonBounds(pt))
		return false;

	const uint16_t piece = dPiece[pt.x][pt.y];
	if (IsAnyOf(piece, 125, 157, 183))
		return true;

	if (leveltype == DTYPE_CRYPT) {
		if (pt.x >= 16 && pt.y >= 16) {
			const int mx = (pt.x - 16) / 2;
			const int my = (pt.y - 16) / 2;
			if (mx >= 0 && mx < DMAXX && my >= 0 && my < DMAXY) {
				const uint8_t megaTile = dungeon[mx][my];
				if (megaTile >= 45 && megaTile <= 68)
					return true;
			}
		}

		auto inStairBox = [&](Point stairMega) {
			if (stairMega.x < 0 || stairMega.y < 0)
				return false;
			const Point origin = stairMega.megaToWorld();
			return pt.x >= origin.x && pt.x < origin.x + 8
			    && pt.y >= origin.y && pt.y < origin.y + 10;
		};
		if (inStairBox(CryptUpStairsMegaPos) || inStairBox(CryptDownStairsMegaPos))
			return true;
	}

	return false;
}

bool IsAndarielClearTile(Point pt)
{
	if (!InDungeonBounds(pt))
		return false;
	const uint16_t piece = dPiece[pt.x][pt.y];
	if (piece == 0 || TileHasAny(piece, TileProperties::Solid))
		return false;
	return !IsCryptStairWorldTile(pt);
}

bool CanPlaceAndarielInSanctuary(Point position)
{
	return InDungeonBounds(position)
	    && dMonster[position.x][position.y] == 0
	    && dPlayer[position.x][position.y] == 0
	    && !TileContainsSetPiece(position)
	    && !IsTileOccupied(position)
	    && IsAndarielClearTile(position);
}

bool IsAndarielSanctuaryAnchorValid(Point center)
{
	if (!CanPlaceAndarielInSanctuary(center))
		return false;

	int corpseRingFree = 0;
	for (int dy = -3; dy <= 3; ++dy) {
		for (int dx = -3; dx <= 3; ++dx) {
			const Point pt = center + Displacement { dx, dy };
			if (!IsAndarielClearTile(pt))
				return false;
			if (dObject[pt.x][pt.y] != 0)
				return false;

			const int cheb = std::max(std::abs(dx), std::abs(dy));
			if (cheb >= 2
			    && dMonster[pt.x][pt.y] == 0
			    && dPlayer[pt.x][pt.y] == 0
			    && dItem[pt.x][pt.y] == 0) {
				++corpseRingFree;
			}
		}
	}

	return corpseRingFree >= 3;
}

std::optional<Point> GetAndarielSpawnPosition()
{
	if (AndarielSanctuaryWorldCenter.x >= 0 && AndarielSanctuaryWorldCenter.y >= 0
	    && IsAndarielSanctuaryAnchorValid(AndarielSanctuaryWorldCenter)) {
		return AndarielSanctuaryWorldCenter;
	}

	// Strictly exhaust ALL valid anchor tiers INSIDE the designated Sanctuary chamber (ignoring stair
	// trigger DoVision via CanPlaceAndarielInSanctuary) before ever scanning map-wide 9x9/11x11 fallback
	// tiers. Because the 4 Sanctuary framing pillars sit at +/-5 tiles from center (leaving a 9x9 core,
	// not 11x11), falling through to map-wide 11x11 tiers would boot Andariel + pentagram + guards out
	// into an outside room while leaving the carved 4-pillar Sanctuary arena completely empty.
	if (AndarielSanctuaryWorldBounds.size.width > 0 && AndarielSanctuaryWorldBounds.size.height > 0) {
		const Point targetCenter = (AndarielSanctuaryWorldCenter.x >= 0 && AndarielSanctuaryWorldCenter.y >= 0)
		    ? AndarielSanctuaryWorldCenter
		    : Point {
			      AndarielSanctuaryWorldBounds.position.x + AndarielSanctuaryWorldBounds.size.width / 2,
			      AndarielSanctuaryWorldBounds.position.y + AndarielSanctuaryWorldBounds.size.height / 2,
			  };
		bool foundInSanctuary = false;
		Point bestInSanctuary { -1, -1 };
		int bestTier = INT_MAX;
		int bestOct37 = -1;
		int bestObjCount = INT_MAX;
		bool bestHasCorpses = false;
		int bestCheb = INT_MAX;
		int bestDistSq = INT_MAX;

		const int minX = std::max(16, AndarielSanctuaryWorldBounds.position.x);
		const int maxX = std::min(96, AndarielSanctuaryWorldBounds.position.x + AndarielSanctuaryWorldBounds.size.width);
		const int minY = std::max(16, AndarielSanctuaryWorldBounds.position.y);
		const int maxY = std::min(96, AndarielSanctuaryWorldBounds.position.y + AndarielSanctuaryWorldBounds.size.height);
		for (int y = minY; y < maxY; ++y) {
			for (int x = minX; x < maxX; ++x) {
				const Point pt { x, y };
				if (!CanPlaceAndarielInSanctuary(pt))
					continue;

				int oct37Open = 0;
				bool hasStairIn7x7 = false;
				bool box7Clear = true;
				int pentagramObjects = 0;
				int corpseRingFree = 0;

				for (int dy = -3; dy <= 3; ++dy) {
					for (int dx = -3; dx <= 3; ++dx) {
						const Point nb = pt + Displacement { dx, dy };
						if (IsCryptStairWorldTile(nb))
							hasStairIn7x7 = true;
						const bool clear = IsAndarielClearTile(nb);
						if (!clear)
							box7Clear = false;
						if (std::abs(dx) + std::abs(dy) <= 4 && clear)
							++oct37Open;
						if (InDungeonBounds(nb) && dObject[nb.x][nb.y] != 0)
							++pentagramObjects;
						const int cheb = std::max(std::abs(dx), std::abs(dy));
						if (cheb >= 2 && clear
						    && dMonster[nb.x][nb.y] == 0
						    && dObject[nb.x][nb.y] == 0
						    && dPlayer[nb.x][nb.y] == 0
						    && dItem[nb.x][nb.y] == 0) {
							++corpseRingFree;
						}
					}
				}

				const bool hasCorpses = corpseRingFree >= 3;
				int tier = 4;
				if (box7Clear && !hasStairIn7x7 && pentagramObjects == 0 && hasCorpses) {
					tier = 0;
				} else if ((box7Clear || oct37Open == 37) && !hasStairIn7x7 && pentagramObjects == 0) {
					tier = 1;
				} else if ((box7Clear || oct37Open == 37) && !hasStairIn7x7) {
					tier = 2;
				} else if (!hasStairIn7x7) {
					tier = 3;
				}

				const int dx = std::abs(pt.x - targetCenter.x);
				const int dy = std::abs(pt.y - targetCenter.y);
				const int cheb = std::max(dx, dy);
				const int distSq = dx * dx + dy * dy;

				bool better = !foundInSanctuary;
				if (!better && tier != bestTier)
					better = tier < bestTier;
				else if (!better && tier >= 3 && oct37Open != bestOct37)
					better = oct37Open > bestOct37;
				else if (!better && pentagramObjects != bestObjCount)
					better = pentagramObjects < bestObjCount;
				else if (!better && hasCorpses != bestHasCorpses)
					better = hasCorpses;
				else if (!better && cheb != bestCheb)
					better = cheb < bestCheb;
				else if (!better && distSq != bestDistSq)
					better = distSq < bestDistSq;

				if (better) {
					foundInSanctuary = true;
					bestInSanctuary = pt;
					bestTier = tier;
					bestOct37 = oct37Open;
					bestObjCount = pentagramObjects;
					bestHasCorpses = hasCorpses;
					bestCheb = cheb;
					bestDistSq = distSq;
				}
			}
		}
		if (foundInSanctuary)
			return bestInSanctuary;
	}

	struct Candidate {
		Point pos;
		int pentagramObjects = 0;
	};

	std::vector<Candidate> tier1;
	std::vector<Candidate> tier2;
	std::vector<Candidate> tier3;
	std::vector<Candidate> tier4;
	std::vector<Candidate> tier5;
	int bestTier4Open = -1;
	int bestTier5Open = -1;

	for (int y = 16; y < 96; ++y) {
		for (int x = 16; x < 96; ++x) {
			const Point pos { x, y };
			if (!CanPlaceMonster(pos) || !IsAndarielClearTile(pos))
				continue;

			int oct37Open = 0;
			bool hasStairIn7x7 = false;
			bool box7Clear = true;
			int pentagramObjects = 0;
			int corpseRingFree = 0;

			for (int dy = -3; dy <= 3; ++dy) {
				for (int dx = -3; dx <= 3; ++dx) {
					const Point pt = pos + Displacement { dx, dy };
					if (IsCryptStairWorldTile(pt))
						hasStairIn7x7 = true;
					const bool clear = IsAndarielClearTile(pt);
					if (!clear)
						box7Clear = false;
					if (std::abs(dx) + std::abs(dy) <= 4 && clear)
						++oct37Open;
					if (InDungeonBounds(pt) && dObject[pt.x][pt.y] != 0)
						++pentagramObjects;
					const int cheb = std::max(std::abs(dx), std::abs(dy));
					if (cheb >= 2 && cheb <= 3 && clear
					    && dMonster[pt.x][pt.y] == 0
					    && dObject[pt.x][pt.y] == 0
					    && dPlayer[pt.x][pt.y] == 0
					    && dItem[pt.x][pt.y] == 0) {
						++corpseRingFree;
					}
				}
			}

			bool box9Clear = box7Clear;
			if (box9Clear) {
				for (int dy = -4; dy <= 4 && box9Clear; ++dy) {
					for (int dx = -4; dx <= 4; ++dx) {
						if (std::max(std::abs(dx), std::abs(dy)) != 4)
							continue;
						if (!IsAndarielClearTile(pos + Displacement { dx, dy })) {
							box9Clear = false;
							break;
						}
					}
				}
			}

			bool box11Clear = box9Clear;
			if (box11Clear) {
				for (int dy = -5; dy <= 5 && box11Clear; ++dy) {
					for (int dx = -5; dx <= 5; ++dx) {
						if (std::max(std::abs(dx), std::abs(dy)) != 5)
							continue;
						if (!IsAndarielClearTile(pos + Displacement { dx, dy })) {
							box11Clear = false;
							break;
						}
					}
				}
			}

			const Candidate cand { pos, pentagramObjects };
			if (box11Clear && corpseRingFree >= 3) {
				tier1.push_back(cand);
			} else if (box9Clear) {
				tier2.push_back(cand);
			} else if (box7Clear || (oct37Open == 37 && !hasStairIn7x7)) {
				tier3.push_back(cand);
			} else if (!hasStairIn7x7) {
				if (oct37Open > bestTier4Open) {
					bestTier4Open = oct37Open;
					tier4.clear();
					tier4.push_back(cand);
				} else if (oct37Open == bestTier4Open) {
					tier4.push_back(cand);
				}
			} else {
				if (oct37Open > bestTier5Open) {
					bestTier5Open = oct37Open;
					tier5.clear();
					tier5.push_back(cand);
				} else if (oct37Open == bestTier5Open) {
					tier5.push_back(cand);
				}
			}
		}
	}

	// Prefer the highest clearance tier that has zero objects overlapping the 7x7 pentagram/corpse area.
	std::vector<Point> pool;
	const std::array<const std::vector<Candidate> *, 5> tiers = { { &tier1, &tier2, &tier3, &tier4, &tier5 } };
	for (const std::vector<Candidate> *tier : tiers) {
		for (const Candidate &cand : *tier) {
			if (cand.pentagramObjects == 0)
				pool.push_back(cand.pos);
		}
		if (!pool.empty())
			break;
	}
	if (pool.empty()) {
		for (const std::vector<Candidate> *tier : tiers) {
			if (!tier->empty()) {
				pool.reserve(tier->size());
				for (const Candidate &cand : *tier)
					pool.push_back(cand.pos);
				break;
			}
		}
	}
	if (pool.empty())
		return std::nullopt;

	// Prefer candidates inside the designated Sanctuary chamber closest to its center.
	if (AndarielSanctuaryWorldBounds.size.width > 0 && AndarielSanctuaryWorldBounds.size.height > 0
	    && AndarielSanctuaryWorldCenter.x >= 0 && AndarielSanctuaryWorldCenter.y >= 0) {
		bool foundInSanctuary = false;
		Point bestInSanctuary { -1, -1 };
		int bestCheb = INT_MAX;
		int bestDistSq = INT_MAX;
		for (const Point &pt : pool) {
			if (!AndarielSanctuaryWorldBounds.contains(pt))
				continue;
			const int dx = std::abs(pt.x - AndarielSanctuaryWorldCenter.x);
			const int dy = std::abs(pt.y - AndarielSanctuaryWorldCenter.y);
			const int cheb = std::max(dx, dy);
			const int distSq = dx * dx + dy * dy;
			if (!foundInSanctuary || cheb < bestCheb || (cheb == bestCheb && distSq < bestDistSq)) {
				foundInSanctuary = true;
				bestInSanctuary = pt;
				bestCheb = cheb;
				bestDistSq = distSq;
			}
		}
		if (foundInSanctuary)
			return bestInSanctuary;
	}

	// Fallback: prefer candidates farthest from the Crypt 4 entrance stairs (top distance band, entry-independent).
	if (CryptUpStairsMegaPos.x >= 0 && CryptUpStairsMegaPos.y >= 0) {
		const Point upWorld = CryptUpStairsMegaPos.megaToWorld() + Displacement { 3, 5 };
		int maxDist = -1;
		for (const Point &pt : pool) {
			const int dist = std::max(std::abs(pt.x - upWorld.x), std::abs(pt.y - upWorld.y));
			maxDist = std::max(maxDist, dist);
		}
		std::vector<Point> farPool;
		for (const Point &pt : pool) {
			const int dist = std::max(std::abs(pt.x - upWorld.x), std::abs(pt.y - upWorld.y));
			if (dist >= maxDist - 4)
				farPool.push_back(pt);
		}
		if (!farPool.empty())
			pool = std::move(farPool);
	}

	return pool[static_cast<size_t>(GenerateRnd(static_cast<int32_t>(pool.size())))];
}

std::array<std::array<uint8_t, MAXDUNY>, MAXDUNX> ComputeAndarielReachability(Point andarielPos)
{
	std::array<std::array<uint8_t, MAXDUNY>, MAXDUNX> reachable {};
	if (!InDungeonBounds(andarielPos) || !IsAndarielClearTile(andarielPos))
		return reachable;

	std::vector<Point> queue;
	queue.reserve(1024);
	queue.push_back(andarielPos);
	reachable[andarielPos.x][andarielPos.y] = 1;
	constexpr std::array<Displacement, 4> kDirs = { {
	    { 1, 0 },
	    { -1, 0 },
	    { 0, 1 },
	    { 0, -1 },
	} };
	for (size_t qi = 0; qi < queue.size(); ++qi) {
		const Point cur = queue[qi];
		for (const Displacement &d : kDirs) {
			const Point nxt = cur + d;
			if (nxt.x < 16 || nxt.x >= 96 || nxt.y < 16 || nxt.y >= 96)
				continue;
			if (reachable[nxt.x][nxt.y] != 0)
				continue;
			if (std::max(std::abs(nxt.x - andarielPos.x), std::abs(nxt.y - andarielPos.y)) > 24)
				continue;
			if (!IsAndarielClearTile(nxt))
				continue;
			reachable[nxt.x][nxt.y] = 1;
			queue.push_back(nxt);
		}
	}
	return reachable;
}

bool IsSanctuaryGuardTileExcluded(Point pt, Point andarielPos)
{
	if (!IsAndarielClearTile(pt))
		return true;
	for (int i = 0; i < numtrigs; ++i) {
		if (std::max(std::abs(pt.x - trigs[i].position.x), std::abs(pt.y - trigs[i].position.y)) <= 1)
			return true;
	}
	if (InDungeonBounds(andarielPos)) {
		const int chebAnd = std::max(std::abs(pt.x - andarielPos.x), std::abs(pt.y - andarielPos.y));
		if (chebAnd <= 3)
			return true; // Exclude Andariel's 7x7 pentagram footprint.
	}
	return false;
}

bool IsValidSanctuaryGuardTile(Point pt, Point andarielPos)
{
	return CanPlaceAndarielInSanctuary(pt)
	    && dObject[pt.x][pt.y] == 0
	    && !IsSanctuaryGuardTileExcluded(pt, andarielPos);
}

bool HasOpenCardinalRing(Point pt)
{
	return IsAndarielClearTile(pt + Displacement { 1, 0 })
	    && IsAndarielClearTile(pt + Displacement { -1, 0 })
	    && IsAndarielClearTile(pt + Displacement { 0, 1 })
	    && IsAndarielClearTile(pt + Displacement { 0, -1 });
}

std::optional<Point> GetCrypt4BalrogGuardSpawnPosition(Point andarielPos)
{
	const bool hasSanctuary = (AndarielSanctuaryWorldBounds.size.width > 0 && AndarielSanctuaryWorldBounds.size.height > 0);
	const Point sancMin = hasSanctuary ? AndarielSanctuaryWorldBounds.position : Point { 0, 0 };
	const Point sancMax = hasSanctuary
	    ? Point { sancMin.x + AndarielSanctuaryWorldBounds.size.width - 1, sancMin.y + AndarielSanctuaryWorldBounds.size.height - 1 }
	    : Point { 0, 0 };

	auto outsideSanctuaryDist = [&](Point pt) -> int {
		if (!hasSanctuary)
			return 0;
		int dx = 0;
		if (pt.x < sancMin.x)
			dx = sancMin.x - pt.x;
		else if (pt.x > sancMax.x)
			dx = pt.x - sancMax.x;
		int dy = 0;
		if (pt.y < sancMin.y)
			dy = sancMin.y - pt.y;
		else if (pt.y > sancMax.y)
			dy = pt.y - sancMax.y;
		return std::max(dx, dy);
	};

	const auto reachable = ComputeAndarielReachability(andarielPos);

	std::vector<Point> tier1; // Inside Sanctuary just outside 7x7 pentagram (cheb 4..5), open 4-neighbor floor, BFS-reachable
	std::vector<Point> tier2; // Inside Sanctuary (cheb 4..5), BFS-reachable
	std::vector<Point> tier3; // Inside Sanctuary (cheb == 6), open 4-neighbor floor, BFS-reachable
	std::vector<Point> tier4; // Inside Sanctuary (cheb >= 4), BFS-reachable
	std::vector<Point> tier5; // Directly connected approach outside Sanctuary (outDist <= 6), BFS-reachable
	std::vector<Point> tier6; // Fallback: any BFS-reachable valid tile outside 7x7 pentagram

	for (int y = 16; y < 96; ++y) {
		for (int x = 16; x < 96; ++x) {
			const Point pt { x, y };
			if (!IsValidSanctuaryGuardTile(pt, andarielPos))
				continue;

			const bool isReachable = !InDungeonBounds(andarielPos) || reachable[pt.x][pt.y] != 0;
			if (!isReachable)
				continue;

			const int chebAnd = InDungeonBounds(andarielPos)
			    ? std::max(std::abs(pt.x - andarielPos.x), std::abs(pt.y - andarielPos.y))
			    : 4;
			const int outDist = outsideSanctuaryDist(pt);
			const bool inSanctuary = hasSanctuary && outDist == 0;

			if (inSanctuary && chebAnd >= 4 && chebAnd <= 5 && HasOpenCardinalRing(pt)) {
				tier1.push_back(pt);
			} else if (inSanctuary && chebAnd >= 4 && chebAnd <= 5) {
				tier2.push_back(pt);
			} else if (inSanctuary && chebAnd == 6 && HasOpenCardinalRing(pt)) {
				tier3.push_back(pt);
			} else if (inSanctuary && chebAnd >= 4) {
				tier4.push_back(pt);
			} else if (hasSanctuary && outDist <= 6 && chebAnd >= 4) {
				tier5.push_back(pt);
			} else if (chebAnd >= 4) {
				tier6.push_back(pt);
			}
		}
	}

	std::vector<Point> pool;
	if (!tier1.empty()) {
		pool = std::move(tier1);
	} else if (!tier2.empty()) {
		pool = std::move(tier2);
	} else if (!tier3.empty()) {
		pool = std::move(tier3);
	} else if (!tier4.empty()) {
		pool = std::move(tier4);
	} else if (!tier5.empty()) {
		pool = std::move(tier5);
	} else if (!tier6.empty()) {
		pool = std::move(tier6);
	} else {
		// Ultimate deterministic fallback if BFS failed (e.g., degenerate synthetic map).
		int bestEmergencyDist = -1;
		for (int y = 16; y < 96; ++y) {
			for (int x = 16; x < 96; ++x) {
				const Point pt { x, y };
				if (!IsValidSanctuaryGuardTile(pt, andarielPos))
					continue;
				const int chebAnd = InDungeonBounds(andarielPos)
				    ? std::max(std::abs(pt.x - andarielPos.x), std::abs(pt.y - andarielPos.y))
				    : 4;
				if (chebAnd > bestEmergencyDist) {
					bestEmergencyDist = chebAnd;
					pool.clear();
					pool.push_back(pt);
				} else if (chebAnd == bestEmergencyDist) {
					pool.push_back(pt);
				}
			}
		}
		if (pool.empty())
			return std::nullopt;
	}

	// Prefer approach-side candidates (closer to Crypt 4 entrance stairs than Andariel is) so Malakor
	// stands between approaching players and Andariel just outside the 7x7 pentagram (cheb 4..5).
	if (InDungeonBounds(andarielPos) && CryptUpStairsMegaPos.x >= 0 && CryptUpStairsMegaPos.y >= 0) {
		const Point upWorld = CryptUpStairsMegaPos.megaToWorld() + Displacement { 3, 5 };
		const int andToUp = std::max(std::abs(andarielPos.x - upWorld.x), std::abs(andarielPos.y - upWorld.y));
		std::vector<Point> approachPool;
		for (const Point &pt : pool) {
			const int ptToUp = std::max(std::abs(pt.x - upWorld.x), std::abs(pt.y - upWorld.y));
			if (ptToUp < andToUp)
				approachPool.push_back(pt);
		}
		if (!approachPool.empty())
			pool = std::move(approachPool);
	}

	return pool[static_cast<size_t>(GenerateRnd(static_cast<int32_t>(pool.size())))];
}

std::optional<Point> PlaceCrypt4ObsidianBalrog(Point andarielPos)
{
	const size_t typeIndex = GetMonsterTypeIndex(MT_BALROG);
	if (typeIndex == LevelMonsterTypeCount || ActiveMonsterCount >= MaxMonsters)
		return std::nullopt;

	const std::optional<Point> spawnPos = GetCrypt4BalrogGuardSpawnPosition(andarielPos);
	if (!spawnPos)
		return std::nullopt;

	PlaceMonster(ActiveMonsterCount, typeIndex, *spawnPos);
	Monster &monster = Monsters[ActiveMonsterCount];
	ActiveMonsterCount++;

	// Runtime unique tuning for Malakor (tanky Hell-tier Sir Gorash equivalent, zero static table edits).
	monster.flags |= MFLAG_OBSIDIAN_GUARD;
	monster.ai = MonsterAIID::Mega;
	monster.intelligence = 3;
	monster.resistance = IMMUNE_FIRE | RESIST_MAGIC | RESIST_LIGHTNING;
	monster.talkMsg = TEXT_NONE;

	monster.maxHitPoints = 1100 << 6;
	if (!gbIsMultiplayer)
		monster.maxHitPoints = std::max(monster.maxHitPoints / 2, 64);
	monster.hitPoints = monster.maxHitPoints;

	monster.minDamage = 26;
	monster.maxDamage = 44;
	monster.minDamageSpecial = 26;
	monster.maxDamageSpecial = 44;
	monster.armorClass = 85;

	if (sgGameInitInfo.nDifficulty == DIFF_NIGHTMARE) {
		monster.maxHitPoints = 3 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 100 : 50) << 6;
		else
			monster.maxHitPoints += 100 << 6;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = 2 * (monster.minDamage + 2);
		monster.maxDamage = 2 * (monster.maxDamage + 2);
		monster.minDamageSpecial = 2 * (monster.minDamageSpecial + 2);
		monster.maxDamageSpecial = 2 * (monster.maxDamageSpecial + 2);
		monster.armorClass += NightmareAcBonus;
	} else if (sgGameInitInfo.nDifficulty == DIFF_HELL) {
		monster.maxHitPoints = 4 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 200 : 100) << 6;
		else
			monster.maxHitPoints += 200 << 6;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = 4 * monster.minDamage + 6;
		monster.maxDamage = 4 * monster.maxDamage + 6;
		monster.minDamageSpecial = 4 * monster.minDamageSpecial + 6;
		monster.maxDamageSpecial = 4 * monster.maxDamageSpecial + 6;
		monster.armorClass += HellAcBonus;
	} else if (sgGameInitInfo.nDifficulty == DIFF_TORMENT) {
		monster.maxHitPoints = 4 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 200 : 100) << 6;
		else
			monster.maxHitPoints += 200 << 6;
		monster.maxHitPoints = (monster.maxHitPoints * 130) / 100;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = ((4 * monster.minDamage + 6) * 130) / 100;
		monster.maxDamage = ((4 * monster.maxDamage + 6) * 130) / 100;
		monster.minDamageSpecial = ((4 * monster.minDamageSpecial + 6) * 130) / 100;
		monster.maxDamageSpecial = ((4 * monster.maxDamageSpecial + 6) * 130) / 100;
		monster.armorClass = ((monster.armorClass + HellAcBonus) * 130) / 100;
	}

	monster.lightId = AddLight(monster.position.tile, 3);
	{
		auto trn = std::make_unique<uint8_t[]>(256);
		std::copy_n(GetObsidianBalrogTRN(), 256, trn.get());
		monster.uniqueMonsterTRN = std::move(trn);
	}
	monster.uniqTrans = uniquetrans++;

	monster.changeAnimationData(MonsterGraphic::Stand);
	monster.animInfo.currentFrame = GenerateRnd(monster.animInfo.numberOfFrames - 1);
	monster.flags &= ~MFLAG_ALLOW_SPECIAL;
	monster.mode = MonsterMode::Stand;
	return *spawnPos;
}

std::optional<Point> GetCrypt4VenomfletchSpawnPosition(Point andarielPos, std::optional<Point> malakorPos)
{
	const bool hasSanctuary = (AndarielSanctuaryWorldBounds.size.width > 0 && AndarielSanctuaryWorldBounds.size.height > 0);
	const auto reachable = ComputeAndarielReachability(andarielPos);

	std::vector<Point> tier1; // Inside Sanctuary (cheb 5..7), open 4-neighbor floor, BFS-reachable
	std::vector<Point> tier2; // Inside Sanctuary (cheb 5..7), BFS-reachable
	std::vector<Point> tier3; // Inside Sanctuary (cheb >= 4), BFS-reachable
	std::vector<Point> tier4; // Fallback: any BFS-reachable valid tile outside 7x7 pentagram

	for (int y = 16; y < 96; ++y) {
		for (int x = 16; x < 96; ++x) {
			const Point pt { x, y };
			if (!IsValidSanctuaryGuardTile(pt, andarielPos))
				continue;

			const bool isReachable = !InDungeonBounds(andarielPos) || reachable[pt.x][pt.y] != 0;
			if (!isReachable)
				continue;

			const int chebAnd = InDungeonBounds(andarielPos)
			    ? std::max(std::abs(pt.x - andarielPos.x), std::abs(pt.y - andarielPos.y))
			    : 6;
			const bool inSanctuary = hasSanctuary && AndarielSanctuaryWorldBounds.contains(pt);

			if (inSanctuary && chebAnd >= 5 && chebAnd <= 7 && HasOpenCardinalRing(pt)) {
				tier1.push_back(pt);
			} else if (inSanctuary && chebAnd >= 5 && chebAnd <= 7) {
				tier2.push_back(pt);
			} else if (inSanctuary && chebAnd >= 4) {
				tier3.push_back(pt);
			} else if (chebAnd >= 4) {
				tier4.push_back(pt);
			}
		}
	}

	std::vector<Point> pool;
	if (!tier1.empty()) {
		pool = std::move(tier1);
	} else if (!tier2.empty()) {
		pool = std::move(tier2);
	} else if (!tier3.empty()) {
		pool = std::move(tier3);
	} else if (!tier4.empty()) {
		pool = std::move(tier4);
	} else {
		for (int y = 16; y < 96; ++y) {
			for (int x = 16; x < 96; ++x) {
				const Point pt { x, y };
				if (IsValidSanctuaryGuardTile(pt, andarielPos))
					pool.push_back(pt);
			}
		}
		if (pool.empty())
			return std::nullopt;
	}

	// Prefer a flanking/opposite quadrant from Malakor so the two lieutenants do not clump.
	if (InDungeonBounds(andarielPos) && malakorPos && InDungeonBounds(*malakorPos)) {
		const int mdx = malakorPos->x - andarielPos.x;
		const int mdy = malakorPos->y - andarielPos.y;
		std::vector<Point> oppositePool;
		std::vector<Point> flankPool;
		std::vector<Point> spreadPool;
		for (const Point &pt : pool) {
			const int pdx = pt.x - andarielPos.x;
			const int pdy = pt.y - andarielPos.y;
			const int dot = pdx * mdx + pdy * mdy;
			const int chebMal = std::max(std::abs(pt.x - malakorPos->x), std::abs(pt.y - malakorPos->y));
			if (dot < 0 && chebMal >= 6)
				oppositePool.push_back(pt);
			else if (dot <= 0 && chebMal >= 4)
				flankPool.push_back(pt);
			else if (chebMal >= 4)
				spreadPool.push_back(pt);
		}
		if (!oppositePool.empty())
			pool = std::move(oppositePool);
		else if (!flankPool.empty())
			pool = std::move(flankPool);
		else if (!spreadPool.empty())
			pool = std::move(spreadPool);
	}

	return pool[static_cast<size_t>(GenerateRnd(static_cast<int32_t>(pool.size())))];
}

void PlaceCrypt4Venomfletch(Point andarielPos, std::optional<Point> malakorPos)
{
	const size_t typeIndex = GetMonsterTypeIndex(MT_GGOATBW);
	if (typeIndex == LevelMonsterTypeCount || ActiveMonsterCount >= MaxMonsters)
		return;

	const std::optional<Point> spawnPos = GetCrypt4VenomfletchSpawnPosition(andarielPos, malakorPos);
	if (!spawnPos)
		return;

	PlaceMonster(ActiveMonsterCount, typeIndex, *spawnPos);
	Monster &monster = Monsters[ActiveMonsterCount];
	ActiveMonsterCount++;

	// Runtime unique tuning for Venomfletch the Blighted (ranged Goat Archer lieutenant, zero static table edits).
	monster.flags |= MFLAG_VENOMFLETCH_GUARD | MFLAG_SEARCH | MFLAG_CAN_OPEN_DOOR;
	monster.ai = MonsterAIID::GoatRanged;
	monster.intelligence = 3;
	monster.resistance = IMMUNE_MAGIC | RESIST_LIGHTNING;
	monster.talkMsg = TEXT_NONE;

	monster.maxHitPoints = 850 << 6;
	if (!gbIsMultiplayer)
		monster.maxHitPoints = std::max(monster.maxHitPoints / 2, 64);
	monster.hitPoints = monster.maxHitPoints;

	monster.minDamage = 20;
	monster.maxDamage = 34;
	monster.minDamageSpecial = 20;
	monster.maxDamageSpecial = 34;
	monster.armorClass = 75;

	if (sgGameInitInfo.nDifficulty == DIFF_NIGHTMARE) {
		monster.maxHitPoints = 3 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 100 : 50) << 6;
		else
			monster.maxHitPoints += 100 << 6;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = 2 * (monster.minDamage + 2);
		monster.maxDamage = 2 * (monster.maxDamage + 2);
		monster.minDamageSpecial = 2 * (monster.minDamageSpecial + 2);
		monster.maxDamageSpecial = 2 * (monster.maxDamageSpecial + 2);
		monster.armorClass += NightmareAcBonus;
	} else if (sgGameInitInfo.nDifficulty == DIFF_HELL) {
		monster.maxHitPoints = 4 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 200 : 100) << 6;
		else
			monster.maxHitPoints += 200 << 6;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = 4 * monster.minDamage + 6;
		monster.maxDamage = 4 * monster.maxDamage + 6;
		monster.minDamageSpecial = 4 * monster.minDamageSpecial + 6;
		monster.maxDamageSpecial = 4 * monster.maxDamageSpecial + 6;
		monster.armorClass += HellAcBonus;
	} else if (sgGameInitInfo.nDifficulty == DIFF_TORMENT) {
		monster.maxHitPoints = 4 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 200 : 100) << 6;
		else
			monster.maxHitPoints += 200 << 6;
		monster.maxHitPoints = (monster.maxHitPoints * 130) / 100;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = ((4 * monster.minDamage + 6) * 130) / 100;
		monster.maxDamage = ((4 * monster.maxDamage + 6) * 130) / 100;
		monster.minDamageSpecial = ((4 * monster.minDamageSpecial + 6) * 130) / 100;
		monster.maxDamageSpecial = ((4 * monster.maxDamageSpecial + 6) * 130) / 100;
		monster.armorClass = ((monster.armorClass + HellAcBonus) * 130) / 100;
	}

	monster.lightId = AddLight(monster.position.tile, 3);
	{
		auto trn = std::make_unique<uint8_t[]>(256);
		std::copy_n(GetVenomfletchTRN(), 256, trn.get());
		monster.uniqueMonsterTRN = std::move(trn);
	}
	monster.uniqTrans = uniquetrans++;

	monster.changeAnimationData(MonsterGraphic::Stand);
	monster.animInfo.currentFrame = GenerateRnd(monster.animInfo.numberOfFrames - 1);
	monster.flags &= ~MFLAG_ALLOW_SPECIAL;
	monster.mode = MonsterMode::Stand;
}

std::optional<Point> GetDefilerSpawnPosition();

int CountReliquaryWalkableNeighbors(Point position)
{
	constexpr std::array<Direction, 8> kDirs = {
		Direction::North,
		Direction::NorthEast,
		Direction::East,
		Direction::SouthEast,
		Direction::South,
		Direction::SouthWest,
		Direction::West,
		Direction::NorthWest,
	};

	int openNeighbors = 0;
	for (Direction dir : kDirs) {
		const Point nb = position + dir;
		if (!InDungeonBounds(nb) || dPlayer[nb.x][nb.y] != 0 || dMonster[nb.x][nb.y] != 0 || !IsTileWalkable(nb))
			continue;
		if (dir == Direction::East && IsTileSolid(position + Direction::SouthEast))
			continue;
		if (dir == Direction::West && IsTileSolid(position + Direction::SouthWest))
			continue;
		if (dir == Direction::North
		    && (IsTileSolid(position + Direction::NorthEast) || IsTileSolid(position + Direction::NorthWest)))
			continue;
		if (dir == Direction::South
		    && (IsTileSolid(position + Direction::SouthWest) || IsTileSolid(position + Direction::SouthEast)))
			continue;
		openNeighbors++;
	}
	return openNeighbors;
}

bool IsValidReliquaryRoamingUniqueTile(Point position)
{
	if (!CanPlaceMonster(position))
		return false;
	const int megaX = (position.x - 16) / 2;
	const int megaY = (position.y - 16) / 2;
	if (megaX < 2 || megaX > 37 || megaY < 2 || megaY > 37)
		return false;
	if (IsReliquaryTileExcludedFromPatrol(position))
		return false;
	if (IsReliquaryVaultInteriorTile(position))
		return false;
	if (gReliquaryAstralPitAnchor.valid
	    && position.x >= gReliquaryAstralPitAnchor.alcoveBoundsMin.x - 2
	    && position.x <= gReliquaryAstralPitAnchor.alcoveBoundsMax.x + 2
	    && position.y >= gReliquaryAstralPitAnchor.alcoveBoundsMin.y - 2
	    && position.y <= gReliquaryAstralPitAnchor.alcoveBoundsMax.y + 2) {
		return false;
	}
	if (!IsReliquaryTileReachableFromEntrance(position))
		return false;
	if (dObject[position.x][position.y] != 0)
		return false;
	return CountReliquaryWalkableNeighbors(position) >= 6;
}

Point GetUniqueMonstPosition(UniqueMonsterType uniqindex)
{
	if (setlevel) {
		switch (uniqindex) {
		case UniqueMonsterType::Lazarus:
			return { 32, 46 };
		case UniqueMonsterType::RedVex:
			return { 40, 45 };
		case UniqueMonsterType::BlackJade:
			return { 38, 49 };
		case UniqueMonsterType::SkeletonKing:
			return { 35, 47 };
		default:
			break;
		}
	}

	switch (uniqindex) {
	case UniqueMonsterType::SnotSpill:
		return SetPiece.position.megaToWorld() + Displacement { 8, 12 };
	case UniqueMonsterType::WarlordOfBlood:
		return SetPiece.position.megaToWorld() + Displacement { 6, 7 };
	case UniqueMonsterType::Zhar:
		for (int i = 0; i < themeCount; i++) {
			if (i == zharlib) {
				return themeLoc[i].room.position.megaToWorld() + Displacement { 4, 4 };
			}
		}
		break;
	case UniqueMonsterType::Lazarus:
		return SetPiece.position.megaToWorld() + Displacement { 3, 6 };
	case UniqueMonsterType::RedVex:
		return SetPiece.position.megaToWorld() + Displacement { 5, 3 };
	case UniqueMonsterType::BlackJade:
		return SetPiece.position.megaToWorld() + Displacement { 5, 9 };
	case UniqueMonsterType::Butcher:
		return SetPiece.position.megaToWorld() + Displacement { 4, 4 };
	case UniqueMonsterType::NaKrul:
		if (UberRow == 0 || UberCol == 0) {
			UberDiabloMonsterIndex = -1;
			break;
		}
		UberDiabloMonsterIndex = static_cast<int>(ActiveMonsterCount);
		return { UberRow - 2, UberCol };
	case UniqueMonsterType::Andariel:
		if (std::optional<Point> andarielPos = GetAndarielSpawnPosition()) {
			return *andarielPos;
		}
		break;
	case UniqueMonsterType::Defiler:
		if (std::optional<Point> defilerPos = GetDefilerSpawnPosition()) {
			return *defilerPos;
		}
		break;
	case UniqueMonsterType::ArchWardenKellas: {
		const ReliquarySanctumAnchor &anchor = GetReliquarySanctumAnchor();
		if (anchor.valid) {
			auto isUnpinnedSanctumTile = [](Point cand) {
				return InDungeonBounds(cand)
				    && CanPlaceMonster(cand)
				    && dObject[cand.x][cand.y] == 0
				    && IsReliquaryTileReachableFromEntrance(cand)
				    && CountReliquaryWalkableNeighbors(cand) >= 3;
			};
			if (isUnpinnedSanctumTile(anchor.bossSpawnTile))
				return anchor.bossSpawnTile;
			for (int radius = 1; radius <= 6; ++radius) {
				for (int dy = -radius; dy <= radius; ++dy) {
					for (int dx = -radius; dx <= radius; ++dx) {
						if (std::max(std::abs(dx), std::abs(dy)) != radius)
							continue;
						const Point cand = anchor.bossSpawnTile + Displacement { dx, dy };
						if (cand.x < anchor.boundsMin.x || cand.x > anchor.boundsMax.x
						    || cand.y < anchor.boundsMin.y || cand.y > anchor.boundsMax.y)
							continue;
						if (isUnpinnedSanctumTile(cand))
							return cand;
					}
				}
			}
			for (int radius = 1; radius <= 12; ++radius) {
				for (int dy = -radius; dy <= radius; ++dy) {
					for (int dx = -radius; dx <= radius; ++dx) {
						if (std::max(std::abs(dx), std::abs(dy)) != radius)
							continue;
						const Point cand = anchor.bossSpawnTile + Displacement { dx, dy };
						if (InDungeonBounds(cand) && CanPlaceMonster(cand) && IsReliquaryTileReachableFromEntrance(cand))
							return cand;
					}
				}
			}
		}
		break;
	}
	default:
		break;
	}

	if (IsReliquaryLevel(currlevel) && uniqindex != UniqueMonsterType::ArchWardenKellas) {
		for (int attempt = 0; attempt < 4000; ++attempt) {
			const Point candidate = Point { GenerateRnd(72), GenerateRnd(72) } + Displacement { 20, 20 };
			if (!IsValidReliquaryRoamingUniqueTile(candidate))
				continue;

			if (attempt < 1000) {
				int openInBox = 0;
				for (int x = candidate.x - 3; x < candidate.x + 3; ++x) {
					for (int y = candidate.y - 3; y < candidate.y + 3; ++y) {
						if (InDungeonBounds({ x, y }) && CanPlaceMonster({ x, y })
						    && !IsReliquaryVaultInteriorTile({ x, y })
						    && IsReliquaryTileReachableFromEntrance({ x, y })) {
							openInBox++;
						}
					}
				}
				if (openInBox < 9)
					continue;
			}
			return candidate;
		}
		for (int y = 20; y < 92; ++y) {
			for (int x = 20; x < 92; ++x) {
				if (IsValidReliquaryRoamingUniqueTile({ x, y }))
					return { x, y };
			}
		}
	}

	Point position;
	int count = 0;
	do {
		position = Point { GenerateRnd(80), GenerateRnd(80) } + Displacement { 16, 16 };
		int count2 = 0;
		for (int x = position.x - 3; x < position.x + 3; x++) {
			for (int y = position.y - 3; y < position.y + 3; y++) {
				if (InDungeonBounds({ x, y }) && CanPlaceMonster({ x, y })) {
					count2++;
				}
			}
		}

		if (count2 < 9) {
			count++;
			if (count < 1000) {
				continue;
			}
		}
	} while (!CanPlaceMonster(position)
	    || (uniqindex != UniqueMonsterType::Andariel && IsInCrypt4SanctuaryExclusionZone(position))
	    || IsInCryptStairExclusionZone(position));

	return position;
}

void PlaceUniqueMonst(UniqueMonsterType uniqindex, size_t minionType, int bosspacksize)
{
	if (ActiveMonsterCount >= MaxMonsters)
		return;

	const auto &uniqueMonsterData = UniqueMonstersData[static_cast<size_t>(uniqindex)];
	const size_t typeIndex = GetMonsterTypeIndex(uniqueMonsterData.mtype);
	const Point position = GetUniqueMonstPosition(uniqindex);
	PlaceMonster(ActiveMonsterCount, typeIndex, position);

	Monster &monster = Monsters[ActiveMonsterCount];
	ActiveMonsterCount++;
	PrepareUniqueMonst(monster, uniqindex, minionType, bosspacksize, uniqueMonsterData);
}

size_t AddMonsterType(_monster_id type, placeflag placeflag)
{
	const size_t typeIndex = GetMonsterTypeIndex(type);
	CMonster &monsterType = LevelMonsterTypes[typeIndex];

	if (typeIndex == LevelMonsterTypeCount) {
		LevelMonsterTypeCount++;
		monsterType.type = type;
		monstimgtot += MonstersData[type].image;
		InitMonsterGFX(monsterType);
		InitMonsterSND(monsterType);
	}

	monsterType.placeFlags |= placeflag;
	return typeIndex;
}

inline size_t AddMonsterType(UniqueMonsterType uniqueType, placeflag placeflag)
{
	return AddMonsterType(UniqueMonstersData[static_cast<size_t>(uniqueType)].mtype, placeflag);
}

void ClearMVars(Monster &monster)
{
	monster.var1 = 0;
	monster.var2 = 0;
	monster.var3 = 0;
	monster.position.temp = { 0, 0 };
}

void ClrAllMonsters()
{
	for (auto &monster : Monsters) {
		ClearMVars(monster);
		monster.goal = MonsterGoal::None;
		monster.mode = MonsterMode::Stand;
		monster.var1 = 0;
		monster.var2 = 0;
		monster.position.tile = { 0, 0 };
		monster.position.future = { 0, 0 };
		monster.position.old = { 0, 0 };
		monster.direction = static_cast<Direction>(GenerateRnd(8));
		monster.animInfo = {};
		monster.flags = 0;
		monster.isInvalid = false;
		monster.acidNovaCooldown = 0;
		monster.acidWallCooldown = 0;
		monster.boneSpiritCooldown = 0;
		monster.guardianCooldown = 0;
		monster.defilerFirePuddleCooldown = 0;
		monster.defilerAwakened = false;
		monster.enemy = GenerateRnd(gbActivePlayers);
		monster.enemyPosition = Players[monster.enemy].position.future;
	}
}

void PlaceQuestMonsters()
{
	if (!setlevel) {
		if (Quests[Q_BUTCHER].IsAvailable()) {
			PlaceUniqueMonst(UniqueMonsterType::Butcher, 0, 0);
		}

		if (currlevel == Quests[Q_SKELKING]._qlevel && UseMultiplayerQuests()) {
			for (size_t i = 0; i < LevelMonsterTypeCount; i++) {
				if (IsSkel(LevelMonsterTypes[i].type)) {
					PlaceUniqueMonst(UniqueMonsterType::SkeletonKing, i, 30);
					break;
				}
			}
		}

		if (Quests[Q_LTBANNER].IsAvailable()) {
			auto dunData = LoadFileInMem<uint16_t>("levels\\l1data\\banner1.dun");
			SetMapMonsters(dunData.get(), SetPiece.position.megaToWorld());
		}
		if (Quests[Q_BLOOD].IsAvailable()) {
			auto dunData = LoadFileInMem<uint16_t>("levels\\l2data\\blood2.dun");
			SetMapMonsters(dunData.get(), SetPiece.position.megaToWorld());
		}
		if (Quests[Q_BLIND].IsAvailable()) {
			auto dunData = LoadFileInMem<uint16_t>("levels\\l2data\\blind2.dun");
			SetMapMonsters(dunData.get(), SetPiece.position.megaToWorld());
		}
		if (Quests[Q_ANVIL].IsAvailable()) {
			auto dunData = LoadFileInMem<uint16_t>("levels\\l3data\\anvil.dun");
			SetMapMonsters(dunData.get(), SetPiece.position.megaToWorld() + Displacement { 2, 2 });
		}
		if (Quests[Q_WARLORD].IsAvailable()) {
			auto dunData = LoadFileInMem<uint16_t>("levels\\l4data\\warlord.dun");
			SetMapMonsters(dunData.get(), SetPiece.position.megaToWorld());
			AddMonsterType(UniqueMonsterType::WarlordOfBlood, PLACE_SCATTER);
		}
		if (Quests[Q_VEIL].IsAvailable()) {
			AddMonsterType(UniqueMonsterType::Lachdan, PLACE_SCATTER);
		}
		if (Quests[Q_ZHAR].IsAvailable() && zharlib == -1) {
			Quests[Q_ZHAR]._qactive = QUEST_NOTAVAIL;
		}

		if (currlevel == Quests[Q_BETRAYER]._qlevel && UseMultiplayerQuests()) {
			AddMonsterType(UniqueMonsterType::Lazarus, PLACE_UNIQUE);
			AddMonsterType(UniqueMonsterType::RedVex, PLACE_UNIQUE);
			PlaceUniqueMonst(UniqueMonsterType::Lazarus, 0, 0);
			PlaceUniqueMonst(UniqueMonsterType::RedVex, 0, 0);
			PlaceUniqueMonst(UniqueMonsterType::BlackJade, 0, 0);
			auto dunData = LoadFileInMem<uint16_t>("levels\\l4data\\vile1.dun");
			SetMapMonsters(dunData.get(), SetPiece.position.megaToWorld());
		}

		if (currlevel == 24) {
			UberDiabloMonsterIndex = -1;
			PlaceUniqueMonst(UniqueMonsterType::Andariel, 0, 0);
			Point andarielPos { -1, -1 };
			for (size_t i = ActiveMonsterCount; i > 0; --i) {
				const Monster &monster = Monsters[i - 1];
				if (monster.uniqueType == UniqueMonsterType::Andariel) {
					andarielPos = monster.position.tile;
					SpawnAndarielCorpseDecals(andarielPos);
					break;
				}
			}
			const std::optional<Point> malakorPos = PlaceCrypt4ObsidianBalrog(andarielPos);
			PlaceCrypt4Venomfletch(andarielPos, malakorPos);
		}
	} else if (setlvlnum == SL_SKELKING) {
		PlaceUniqueMonst(UniqueMonsterType::SkeletonKing, 0, 0);
	} else if (setlvlnum == SL_VILEBETRAYER) {
		AddMonsterType(UniqueMonsterType::Lazarus, PLACE_UNIQUE);
		AddMonsterType(UniqueMonsterType::RedVex, PLACE_UNIQUE);
		AddMonsterType(UniqueMonsterType::BlackJade, PLACE_UNIQUE);
		PlaceUniqueMonst(UniqueMonsterType::Lazarus, 0, 0);
		PlaceUniqueMonst(UniqueMonsterType::RedVex, 0, 0);
		PlaceUniqueMonst(UniqueMonsterType::BlackJade, 0, 0);
	}
}

void LoadDiabMonsts()
{
	{
		auto dunData = LoadFileInMem<uint16_t>("levels\\l4data\\diab1.dun");
		SetMapMonsters(dunData.get(), DiabloQuad1.megaToWorld());
	}
	{
		auto dunData = LoadFileInMem<uint16_t>("levels\\l4data\\diab2a.dun");
		SetMapMonsters(dunData.get(), DiabloQuad2.megaToWorld());
	}
	{
		auto dunData = LoadFileInMem<uint16_t>("levels\\l4data\\diab3a.dun");
		SetMapMonsters(dunData.get(), DiabloQuad3.megaToWorld());
	}
	{
		auto dunData = LoadFileInMem<uint16_t>("levels\\l4data\\diab4a.dun");
		SetMapMonsters(dunData.get(), DiabloQuad4.megaToWorld());
	}
}

void DeleteMonster(size_t activeIndex)
{
	const auto &monster = Monsters[ActiveMonsters[activeIndex]];
	if ((monster.flags & MFLAG_BERSERK) != 0) {
		AddUnLight(monster.lightId);
	}

	ActiveMonsterCount--;
	std::swap(ActiveMonsters[activeIndex], ActiveMonsters[ActiveMonsterCount]); // This ensures alive monsters are before ActiveMonsterCount in the array and any deleted monster after
}

void NewMonsterAnim(Monster &monster, MonsterGraphic graphic, Direction md, AnimationDistributionFlags flags = AnimationDistributionFlags::None, int8_t numSkippedFrames = 0, int8_t distributeFramesBeforeFrame = 0)
{
	const auto &animData = monster.type().getAnimData(graphic);
	monster.animInfo.setNewAnimation(animData.spritesForDirection(md), animData.frames, animData.rate, flags, numSkippedFrames, distributeFramesBeforeFrame);
	monster.flags &= ~(MFLAG_LOCK_ANIMATION | MFLAG_ALLOW_SPECIAL);
	monster.direction = md;
}

void StartMonsterGotHit(Monster &monster)
{
	if (monster.type().type != MT_GOLEM) {
		auto animationFlags = gGameLogicStep < GameLogicStep::ProcessMonsters ? AnimationDistributionFlags::ProcessAnimationPending : AnimationDistributionFlags::None;
		int8_t numSkippedFrames = (gbIsHellfire && monster.type().type == MT_DIABLO) ? 4 : 0;
		if (monster.uniqueType == UniqueMonsterType::Andariel)
			numSkippedFrames = 5; // 2-frame (100ms @ 20Hz) fastest hit recovery on 7-frame GotHit anim
		else if (monster.uniqueType == UniqueMonsterType::Defiler)
			numSkippedFrames = 4; // 2-frame (100ms @ 20Hz) fastest hit recovery on 6-frame GotHit anim
		NewMonsterAnim(monster, MonsterGraphic::GotHit, monster.direction, animationFlags, numSkippedFrames);
		monster.mode = MonsterMode::HitRecovery;
	}
	monster.position.tile = monster.position.old;
	monster.position.future = monster.position.old;
	M_ClearSquares(monster);
	dMonster[monster.position.tile.x][monster.position.tile.y] = monster.getId() + 1;
}

bool IsRanged(Monster &monster)
{
	return IsAnyOf(monster.ai, MonsterAIID::SkeletonRanged, MonsterAIID::GoatRanged, MonsterAIID::Succubus, MonsterAIID::LazarusSuccubus);
}

void UpdateEnemy(Monster &monster)
{
	WorldTilePosition target;
	int menemy = -1;
	int bestDist = -1;
	bool bestsameroom = false;
	const WorldTilePosition position = monster.position.tile;
	const bool isPlayerMinion = monster.isPlayerMinion();
	if (!isPlayerMinion) {
		for (size_t pnum = 0; pnum < Players.size(); pnum++) {
			const Player &player = Players[pnum];
			if (!player.plractive || !player.isOnActiveLevel() || player._pLvlChanging
			    || (((player._pHitPoints >> 6) == 0) && gbIsMultiplayer))
				continue;
			const bool sameroom = (dTransVal[position.x][position.y] == dTransVal[player.position.tile.x][player.position.tile.y]);
			const int dist = position.WalkingDistance(player.position.tile);
			if ((sameroom && !bestsameroom)
			    || ((sameroom || !bestsameroom) && dist < bestDist)
			    || (menemy == -1)) {
				monster.flags &= ~MFLAG_TARGETS_MONSTER;
				menemy = static_cast<int>(pnum);
				target = player.position.future;
				bestDist = dist;
				bestsameroom = sameroom;
			}
		}
	}
	for (size_t i = 0; i < ActiveMonsterCount; i++) {
		const int monsterId = ActiveMonsters[i];
		Monster &otherMonster = Monsters[monsterId];
		if (&otherMonster == &monster)
			continue;
		if ((otherMonster.hitPoints >> 6) <= 0)
			continue;
		if (otherMonster.position.tile == GolemHoldingCell)
			continue;
		if (otherMonster.talkMsg != TEXT_NONE && M_Talker(otherMonster))
			continue;
		if (isPlayerMinion && otherMonster.isPlayerMinion()) // prevent golems from fighting each other
			continue;

		const int dist = otherMonster.position.tile.WalkingDistance(position);
		if (((monster.flags & MFLAG_GOLEM) == 0
		        && (monster.flags & MFLAG_BERSERK) == 0
		        && dist >= 2
		        && !IsRanged(monster))
		    || ((monster.flags & MFLAG_GOLEM) == 0
		        && (monster.flags & MFLAG_BERSERK) == 0
		        && (otherMonster.flags & MFLAG_GOLEM) == 0)) {
			continue;
		}
		const bool sameroom = dTransVal[position.x][position.y] == dTransVal[otherMonster.position.tile.x][otherMonster.position.tile.y];
		if ((sameroom && !bestsameroom)
		    || ((sameroom || !bestsameroom) && dist < bestDist)
		    || (menemy == -1)) {
			monster.flags |= MFLAG_TARGETS_MONSTER;
			menemy = monsterId;
			target = otherMonster.position.future;
			bestDist = dist;
			bestsameroom = sameroom;
		}
	}
	if (menemy != -1) {
		monster.flags &= ~MFLAG_NO_ENEMY;
		monster.enemy = menemy;
		monster.enemyPosition = target;
	} else {
		monster.flags |= MFLAG_NO_ENEMY;
	}
}

/**
 * @brief Make the AI wait a bit before thinking again
 * @param monster The monster that will wait
 * @param len
 */
void AiDelay(Monster &monster, int len)
{
	if (len <= 0) {
		return;
	}

	if (monster.ai == MonsterAIID::Lazarus) {
		return;
	}

	monster.var2 = len;
	monster.mode = MonsterMode::Delay;
}

/**
 * @brief Get the direction from the monster to its current enemy
 */
Direction GetMonsterDirection(Monster &monster)
{
	return GetDirection(monster.position.tile, monster.enemyPosition);
}

void StartSpecialStand(Monster &monster, Direction md)
{
	NewMonsterAnim(monster, MonsterGraphic::Special, md);
	monster.mode = MonsterMode::SpecialStand;
	monster.position.future = monster.position.tile;
	monster.position.old = monster.position.tile;
}

int8_t GetMonsterWalkSkippedFrames(const Monster &monster)
{
	// Runtime-only 20 Hz walk-tick speedup for Crypt 4 Sanctuary bodyguards:
	// - Malakor (MT_BALROG, 7 walk frames @ rate 1): 7 -> 6 ticks/tile
	// - Venomfletch (MT_GGOATBW, 8 walk frames @ rate 1): 8 -> 7 ticks/tile
	// Strictly gated to Crypt 4 guards so ordinary MT_BALROG/MT_GGOATBW retain vanilla ticks/tile.
	if (currlevel == 24 && !setlevel && (monster.isObsidianBalrogGuard() || monster.isVenomfletchGuard())) {
		return 0;
	}
	return -1;
}

void WalkNorthwards(Monster &monster, int xadd, int yadd, Direction endDir)
{
	const auto fx = static_cast<WorldTileCoord>(xadd + monster.position.tile.x);
	const auto fy = static_cast<WorldTileCoord>(yadd + monster.position.tile.y);

	dMonster[fx][fy] = -(monster.getId() + 1);
	monster.mode = MonsterMode::MoveNorthwards;
	monster.position.old = monster.position.tile;
	monster.position.future = { fx, fy };
	monster.var1 = xadd;
	monster.var2 = yadd;
	monster.var3 = static_cast<int>(endDir);
	NewMonsterAnim(monster, MonsterGraphic::Walk, endDir, AnimationDistributionFlags::ProcessAnimationPending, GetMonsterWalkSkippedFrames(monster));
}

void WalkSouthwards(Monster &monster, int xoff, int yoff, int xadd, int yadd, Direction endDir)
{
	const auto fx = static_cast<WorldTileCoord>(xadd + monster.position.tile.x);
	const auto fy = static_cast<WorldTileCoord>(yadd + monster.position.tile.y);

	dMonster[monster.position.tile.x][monster.position.tile.y] = -(monster.getId() + 1);
	monster.var1 = monster.position.tile.x;
	monster.var2 = monster.position.tile.y;
	monster.position.old = monster.position.tile;
	monster.position.tile = { fx, fy };
	monster.position.future = { fx, fy };
	dMonster[fx][fy] = monster.getId() + 1;
	if (monster.lightId != NO_LIGHT)
		ChangeLightXY(monster.lightId, monster.position.tile);
	monster.mode = MonsterMode::MoveSouthwards;
	monster.var3 = static_cast<int>(endDir);
	NewMonsterAnim(monster, MonsterGraphic::Walk, endDir, AnimationDistributionFlags::ProcessAnimationPending, GetMonsterWalkSkippedFrames(monster));
}

void WalkSideways(Monster &monster, int xoff, int yoff, int xadd, int yadd, int mapx, int mapy, Direction endDir)
{
	const auto fx = static_cast<WorldTileCoord>(xadd + monster.position.tile.x);
	const auto fy = static_cast<WorldTileCoord>(yadd + monster.position.tile.y);
	const auto x = static_cast<WorldTileCoord>(mapx + monster.position.tile.x);
	const auto y = static_cast<WorldTileCoord>(mapy + monster.position.tile.y);

	if (monster.lightId != NO_LIGHT)
		ChangeLightXY(monster.lightId, { x, y });

	dMonster[monster.position.tile.x][monster.position.tile.y] = -(monster.getId() + 1);
	dMonster[fx][fy] = monster.getId() + 1;
	monster.position.temp = { x, y };
	monster.position.old = monster.position.tile;
	monster.position.future = { fx, fy };
	monster.mode = MonsterMode::MoveSideways;
	monster.var1 = fx;
	monster.var2 = fy;
	monster.var3 = static_cast<int>(endDir);
	NewMonsterAnim(monster, MonsterGraphic::Walk, endDir, AnimationDistributionFlags::ProcessAnimationPending, GetMonsterWalkSkippedFrames(monster));
}

void StartAttack(Monster &monster)
{
	Direction md = GetMonsterDirection(monster);
	NewMonsterAnim(monster, MonsterGraphic::Attack, md, AnimationDistributionFlags::ProcessAnimationPending);
	monster.mode = MonsterMode::MeleeAttack;
	monster.position.future = monster.position.tile;
	monster.position.old = monster.position.tile;
}

void StartRangedAttack(Monster &monster, MissileID missileType, int dam)
{
	Direction md = GetMonsterDirection(monster);
	NewMonsterAnim(monster, MonsterGraphic::Attack, md, AnimationDistributionFlags::ProcessAnimationPending);
	monster.mode = MonsterMode::RangedAttack;
	monster.var1 = static_cast<int8_t>(missileType);
	monster.var2 = dam;
	monster.position.future = monster.position.tile;
	monster.position.old = monster.position.tile;
}

void StartRangedSpecialAttack(Monster &monster, MissileID missileType, int dam)
{
	Direction md = GetMonsterDirection(monster);
	int8_t distributeFramesBeforeFrame = 0;
	if (monster.ai == MonsterAIID::Mega)
		distributeFramesBeforeFrame = monster.data().animFrameNumSpecial;
	NewMonsterAnim(monster, MonsterGraphic::Special, md, AnimationDistributionFlags::ProcessAnimationPending, 0, distributeFramesBeforeFrame);
	monster.mode = MonsterMode::SpecialRangedAttack;
	monster.var1 = static_cast<int8_t>(missileType);
	monster.var2 = 0;
	monster.var3 = dam;
	monster.position.future = monster.position.tile;
	monster.position.old = monster.position.tile;
}

void StartSpecialAttack(Monster &monster)
{
	Direction md = GetMonsterDirection(monster);
	NewMonsterAnim(monster, MonsterGraphic::Special, md);
	monster.mode = MonsterMode::SpecialMeleeAttack;
	monster.position.future = monster.position.tile;
	monster.position.old = monster.position.tile;
}

void StartEating(Monster &monster)
{
	NewMonsterAnim(monster, MonsterGraphic::Special, monster.direction);
	monster.mode = MonsterMode::SpecialMeleeAttack;
	monster.position.future = monster.position.tile;
	monster.position.old = monster.position.tile;
}

void DiabloDeath(Monster &diablo, bool sendmsg)
{
	PlaySfxLoc(USFX_DIABLOD, diablo.position.tile);
	auto &quest = Quests[Q_DIABLO];
	quest._qactive = QUEST_DONE;
	if (sendmsg)
		NetSendCmdQuest(true, quest);
	sgbSaveSoundOn = gbSoundOn;
	gbProcessPlayers = true;
	for (size_t i = 0; i < ActiveMonsterCount; i++) {
		int monsterId = ActiveMonsters[i];
		Monster &monster = Monsters[monsterId];
		if (monster.type().type == MT_DIABLO || diablo.activeForTicks == 0)
			continue;

		NewMonsterAnim(monster, MonsterGraphic::Death, monster.direction);
		monster.mode = MonsterMode::Death;
		monster.var1 = 0;
		monster.position.tile = monster.position.old;
		monster.position.future = monster.position.tile;
		M_ClearSquares(monster);
		dMonster[monster.position.tile.x][monster.position.tile.y] = monsterId + 1;
	}
	AddLight(diablo.position.tile, 8);
	DoVision(diablo.position.tile, 8, MAP_EXP_NONE, true);
	Player &myPlayer = *MyPlayer;
	myPlayer.pDiabloKillLevel = std::max(myPlayer.pDiabloKillLevel, static_cast<uint8_t>(sgGameInitInfo.nDifficulty + 1));
	if (gbIsClosedRealm) {
		GetRealmClient().SealLocalPlayerGuardStats();
	}
}

bool SpawnLoot(Monster &monster, bool sendmsg, const Player *killer = nullptr)
{
	if (monster.type().type == MT_HORKSPWN) {
		return false;
	}

	if (gbIsClosedRealm) {
		if (!monster.isPlayerMinion())
			return GetRealmClient().HandleMonsterKill(monster, sendmsg, killer);
		return false;
	}

	if (Quests[Q_GARBUD].IsAvailable() && monster.uniqueType == UniqueMonsterType::Garbud) {
		CreateTypeItem(monster.position.tile + Displacement { 1, 1 }, true, ItemType::Mace, IMISC_NONE, sendmsg, false);
	} else if (monster.uniqueType == UniqueMonsterType::Defiler) {
		if (effect_is_playing(USFX_DEFILER8))
			stream_stop();
		if (gbIsHellfire) {
			SpawnMapOfDoom(monster.position.tile, sendmsg);
			Quests[Q_DEFILER]._qactive = QUEST_DONE;
			NetSendCmdQuest(true, Quests[Q_DEFILER]);
		} else if (currlevel == 20) {
			SpawnDefilerLairLoot(monster, monster.position.tile, sendmsg, killer);
		} else {
			SpawnItem(monster, monster.position.tile, sendmsg);
		}
	} else if (monster.uniqueType == UniqueMonsterType::HorkDemon) {
		if (sgGameInitInfo.bTheoQuest != 0) {
			SpawnTheodore(monster.position.tile, sendmsg);
		} else {
			CreateAmulet(monster.position.tile, 13, sendmsg, false);
		}
	} else if (monster.type().type == MT_NAKRUL) {
		int nSFX = IsUberRoomOpened ? USFX_NAKRUL4 : USFX_NAKRUL5;
		if (sgGameInitInfo.bCowQuest != 0)
			nSFX = USFX_NAKRUL6;
		if (effect_is_playing(nSFX))
			stream_stop();
		UberDiabloMonsterIndex = -2;
		CreateMagicWeapon(monster.position.tile, ItemType::Sword, ICURS_GREAT_SWORD, sendmsg, false);
		CreateMagicWeapon(monster.position.tile, ItemType::Staff, ICURS_WAR_STAFF, sendmsg, false);
		CreateMagicWeapon(monster.position.tile, ItemType::Bow, ICURS_LONG_WAR_BOW, sendmsg, false);
		if (gbIsHellfire)
			CreateSpellBook(monster.position.tile, SpellID::Apocalypse, sendmsg, false);
		else
			SpawnItem(monster, monster.position.tile, sendmsg);
	} else if (!monster.isPlayerMinion()) {
		SpawnItem(monster, monster.position.tile, sendmsg);
		if (!gbIsClosedRealm) {
			SpawnSpBossSuperiorDrops(monster, monster.position.tile, sendmsg, killer);
		}
		if (!gbIsClosedRealm && monster.type().type == MT_DIABLO && IsAnyOf(sgGameInitInfo.nDifficulty, DIFF_HELL, DIFF_TORMENT)) {
			if (GenerateRnd(50) == 0)
				SpawnUnique(UITEM_KADISFURY, monster.position.tile + Displacement { 1, 1 }, std::nullopt, sendmsg);
			if (GenerateRnd(50) == 0)
				SpawnUnique(UITEM_APOSTATESCROOK, monster.position.tile + Displacement { -1, 1 }, std::nullopt, sendmsg);
			if (GenerateRnd(50) == 0)
				SpawnUnique(UITEM_LOXLEYSBEND, monster.position.tile + Displacement { 1, -1 }, std::nullopt, sendmsg);
			if (GenerateRnd(50) == 0)
				SpawnUnique(UITEM_WORLDBREAKER, monster.position.tile + Displacement { -1, -1 }, std::nullopt, sendmsg);
			if (GenerateRnd(50) == 0)
				SpawnUnique(UITEM_SERENITY, monster.position.tile + Displacement { 0, 1 }, std::nullopt, sendmsg);
		}
		TryRollReliquaryReprieveDrop(monster, sendmsg);
	}
	return true;
}

std::optional<Point> GetTeleportTile(const Monster &monster)
{
	int mx = monster.enemyPosition.x;
	int my = monster.enemyPosition.y;
	int rx = PickRandomlyAmong({ -1, 1 });
	int ry = PickRandomlyAmong({ -1, 1 });

	for (int j = -1; j <= 1; j++) {
		for (int k = -1; k < 1; k++) {
			if (j == 0 && k == 0)
				continue;
			int x = mx + rx * j;
			int y = my + ry * k;
			if (!InDungeonBounds({ x, y }) || x == monster.position.tile.x || y == monster.position.tile.y)
				continue;
			if (IsTileAvailable(monster, { x, y }))
				return Point { x, y };
		}
	}
	return {};
}

void Teleport(Monster &monster)
{
	if (monster.mode == MonsterMode::Petrified)
		return;

	std::optional<Point> position = GetTeleportTile(monster);
	if (!position)
		return;

	M_ClearSquares(monster);
	dMonster[monster.position.tile.x][monster.position.tile.y] = 0;
	dMonster[position->x][position->y] = monster.getId() + 1;
	monster.position.old = *position;
	monster.direction = GetMonsterDirection(monster);

	if (monster.lightId != NO_LIGHT) {
		ChangeLightXY(monster.lightId, *position);
	}
}

bool IsHardHit(Monster &target, unsigned dam)
{
	switch (target.type().type) {
	case MT_SNEAK:
	case MT_STALKER:
	case MT_UNSEEN:
	case MT_ILLWEAV:
		return true;
	default:
		return (dam >> 6) >= target.level(sgGameInitInfo.nDifficulty) + 3;
	}
}

void MonsterHitMonster(Monster &attacker, Monster &target, int dam)
{
	if (IsHardHit(target, dam)) {
		target.direction = Opposite(attacker.direction);
	}

	M_StartHit(target, dam);
}

void StartDeathFromMonster(Monster &attacker, Monster &target)
{
	Direction md = GetDirection(target.position.tile, attacker.position.tile);
	const Player *killer = nullptr;
	if (attacker.isPlayerMinion()) {
		const size_t ownerSlot = static_cast<size_t>(attacker.getId());
		if (ownerSlot < Players.size() && Players[ownerSlot].plractive)
			killer = &Players[ownerSlot];
	}
	MonsterDeath(target, md, true, killer);

	if (gbIsHellfire)
		M_StartStand(attacker, attacker.direction);
}

void StartFadein(Monster &monster, Direction md, bool backwards)
{
	NewMonsterAnim(monster, MonsterGraphic::Special, md);
	monster.mode = MonsterMode::FadeIn;
	monster.position.future = monster.position.tile;
	monster.position.old = monster.position.tile;
	monster.flags &= ~MFLAG_HIDDEN;
	if (backwards) {
		monster.flags |= MFLAG_LOCK_ANIMATION;
		monster.animInfo.currentFrame = monster.animInfo.numberOfFrames - 1;
	}
}

void StartFadeout(Monster &monster, Direction md, bool backwards)
{
	NewMonsterAnim(monster, MonsterGraphic::Special, md);
	monster.mode = MonsterMode::FadeOut;
	monster.position.future = monster.position.tile;
	monster.position.old = monster.position.tile;
	if (backwards) {
		monster.flags |= MFLAG_LOCK_ANIMATION;
		monster.animInfo.currentFrame = monster.animInfo.numberOfFrames - 1;
	}
}

/**
 * @brief Starts the monster healing procedure.
 *
 * The monster will be healed between 1.47% and 25% of its max HP. The healing amount is stored in _mVar1.
 *
 * This is only used by Gargoyles.
 *
 * @param monster The monster that will be healed.
 */
void StartHeal(Monster &monster)
{
	monster.changeAnimationData(MonsterGraphic::Special);
	monster.animInfo.currentFrame = monster.type().getAnimData(MonsterGraphic::Special).frames - 1;
	monster.flags |= MFLAG_LOCK_ANIMATION;
	monster.mode = MonsterMode::Heal;
	monster.var1 = monster.maxHitPoints / (16 * (GenerateRnd(5) + 4));
}

void SyncLightPosition(Monster &monster)
{
	if (monster.lightId == NO_LIGHT)
		return;

	const WorldTileDisplacement offset = monster.isWalking() ? monster.position.CalculateWalkingOffset(monster.direction, monster.animInfo) : WorldTileDisplacement {};
	ChangeLightOffset(monster.lightId, offset.screenToLight());
}

void MonsterIdle(Monster &monster)
{
	if (monster.type().type == MT_GOLEM)
		monster.changeAnimationData(MonsterGraphic::Walk);
	else
		monster.changeAnimationData(MonsterGraphic::Stand);

	if (monster.animInfo.isLastFrame())
		UpdateEnemy(monster);

	if (monster.var2 < std::numeric_limits<int16_t>::max())
		monster.var2++;
}

/**
 * @brief Continue movement towards new tile
 */
bool MonsterWalk(Monster &monster, MonsterMode variant)
{
	// Check if we reached new tile
	const bool isAnimationEnd = monster.animInfo.isLastFrame();
	if (isAnimationEnd) {
		switch (variant) {
		case MonsterMode::MoveNorthwards:
			dMonster[monster.position.tile.x][monster.position.tile.y] = 0;
			monster.position.tile.x += monster.var1;
			monster.position.tile.y += monster.var2;
			dMonster[monster.position.tile.x][monster.position.tile.y] = monster.getId() + 1;
			break;
		case MonsterMode::MoveSouthwards:
			dMonster[monster.var1][monster.var2] = 0;
			break;
		case MonsterMode::MoveSideways:
			dMonster[monster.position.tile.x][monster.position.tile.y] = 0;
			monster.position.tile = WorldTilePosition { static_cast<WorldTileCoord>(monster.var1), static_cast<WorldTileCoord>(monster.var2) };
			// dMonster is set here for backwards comparability, without it the monster would be invisible if loaded from a vanilla save.
			dMonster[monster.position.tile.x][monster.position.tile.y] = monster.getId() + 1;
			break;
		default:
			break;
		}
		if (monster.lightId != NO_LIGHT)
			ChangeLightXY(monster.lightId, monster.position.tile);
		M_StartStand(monster, monster.direction);
	} else { // We didn't reach new tile so update monster's "sub-tile" position
		if (monster.animInfo.tickCounterOfCurrentFrame == 0) {
			if (monster.animInfo.currentFrame == 0 && monster.type().type == MT_FLESTHNG && monster.data().hasSpecialSound)
				PlayEffect(monster, MonsterSound::Special);
		}
	}

	if (monster.lightId != NO_LIGHT)
		SyncLightPosition(monster);

	return isAnimationEnd;
}

void MonsterAttackMonster(Monster &attacker, Monster &target, int hper, int mind, int maxd)
{
	if (!target.isPossibleToHit())
		return;

	int hit = GenerateRnd(100);
	if (target.mode == MonsterMode::Petrified)
		hit = 0;
	if (target.tryLiftGargoyle())
		return;
	if (hit >= hper)
		return;

	int dam = (mind + GenerateRnd(maxd - mind + 1)) << 6;
	const bool isLocalAttribution = attacker.isPlayerMinion() && attacker.getId() == MyPlayerId;
	ApplyMonsterDamage(DamageType::Physical, target, dam, isLocalAttribution);

	if (attacker.isPlayerMinion()) {
		int playerId = attacker.getId();
		const Player &player = Players[playerId];
		target.tag(player);
	}

	if (target.hitPoints >> 6 <= 0) {
		StartDeathFromMonster(attacker, target);
	} else {
		MonsterHitMonster(attacker, target, dam);
	}

	if (target.activeForTicks == 0) {
		target.activeForTicks = UINT8_MAX;
		target.position.last = attacker.position.tile;
	}
}

int CheckReflect(Monster &monster, Player &player, int dam)
{
	player.wReflections--;
	if (player.wReflections <= 0)
		NetSendCmdParam1(true, CMD_SETREFLECT, 0);
	// reflects 20-30% damage
	int mdam = dam * RandomIntBetween(20, 30, true) / 100;
	ApplyMonsterDamage(DamageType::Physical, monster, mdam, &player == MyPlayer);
	if (monster.hitPoints >> 6 <= 0)
		M_StartKill(monster, player);
	else
		M_StartHit(monster, player, mdam);

	return mdam;
}

int GetMinHit()
{
	switch (currlevel) {
	case 16:
		return 30;
	case 15:
		return 25;
	case 14:
		return 20;
	default:
		return 15;
	}
}

void MonsterAttackPlayer(Monster &monster, Player &player, int hit, int minDam, int maxDam)
{
	if (player._pHitPoints >> 6 <= 0 || player._pInvincible || HasAnyOf(player._pSpellFlags, SpellFlag::Etherealize))
		return;
	if (monster.position.tile.WalkingDistance(player.position.tile) >= 2)
		return;

	int hper = GenerateRnd(100);
#if defined(_DEBUG) || defined(DX_DEV_CHEATS)
	if (DebugGodMode)
		hper = 1000;
#endif
	int ac = player.GetArmor();
	if (HasAnyOf(player.pDamAcFlags, ItemSpecialEffectHf::ACAgainstDemons) && monster.data().monsterClass == MonsterClass::Demon)
		ac += 40;
	if (HasAnyOf(player.pDamAcFlags, ItemSpecialEffectHf::ACAgainstUndead) && monster.data().monsterClass == MonsterClass::Undead)
		ac += 20;
	hit += 2 * (monster.level(sgGameInitInfo.nDifficulty) - player._pLevel)
	    + 30
	    - ac;
	int minhit = GetMinHit();
	hit = std::max(hit, minhit);
	int blkper = 100;
	if ((player._pmode == PM_STAND || player._pmode == PM_ATTACK) && player._pBlockFlag) {
		blkper = GenerateRnd(100);
	}
	int blk = player.GetEffectiveBlockChance(monster.level(sgGameInitInfo.nDifficulty));
	if (hper >= hit)
		return;
	if (player.IsInnerFocusActive() && player.IsUnarmedOrStaff() && GenerateRnd(100) < player.GetInnerFocusDodgePct())
		return;
	if (blkper < blk) {
		Direction dir = GetDirection(player.position.tile, monster.position.tile);
		StartPlrBlock(player, dir);
		if (&player == MyPlayer && player.wReflections > 0) {
			int dam = GenerateRnd(((maxDam - minDam) << 6) + 1) + (minDam << 6);
			dam = std::max(dam + (player._pIGetHit << 6), 64);
			CheckReflect(monster, player, dam);
		}
		return;
	}
	if (monster.type().type == MT_YZOMBIE && &player == MyPlayer) {
		if (player._pMaxHP > 64) {
			if (player._pMaxHPBase > 64) {
				player._pMaxHP -= 64;
				if (player._pHitPoints > player._pMaxHP) {
					player._pHitPoints = player._pMaxHP;
				}
				player._pMaxHPBase -= 64;
				if (player._pHPBase > player._pMaxHPBase) {
					player._pHPBase = player._pMaxHPBase;
				}
			}
		}
	}
	int dam = (minDam << 6) + GenerateRnd(((maxDam - minDam) << 6) + 1);
	dam = std::max(dam + (player._pIGetHit << 6), 64);
	if (&player == MyPlayer) {
		if (player.wReflections > 0) {
			int reflectedDamage = CheckReflect(monster, player, dam);
			dam = std::max(dam - reflectedDamage, 0);
		}
		ApplyPlrDamage(DamageType::Physical, player, 0, 0, dam);
	}

	// Reflect can also kill a monster, so make sure the monster is still alive
	if (HasAnyOf(player._pIFlags, ItemSpecialEffect::Thorns) && monster.mode != MonsterMode::Death) {
		int mdam = (GenerateRnd(3) + 1) << 6;
		ApplyMonsterDamage(DamageType::Physical, monster, mdam, &player == MyPlayer);
		if (monster.hitPoints >> 6 <= 0)
			M_StartKill(monster, player);
		else
			M_StartHit(monster, player, mdam);
	}

	if ((monster.flags & MFLAG_NOLIFESTEAL) == 0 && monster.type().type == MT_SKING && gbIsMultiplayer)
		monster.hitPoints += dam;
	if (player._pHitPoints >> 6 <= 0) {
		if (gbIsHellfire)
			M_StartStand(monster, monster.direction);
		return;
	}
	StartPlrHit(player, dam, false);
	if ((monster.flags & MFLAG_KNOCKBACK) != 0) {
		if (player._pmode != PM_GOTHIT)
			StartPlrHit(player, 0, true);

		Point newPosition = player.position.tile + monster.direction;
		if (PosOkPlayer(player, newPosition)) {
			player.position.tile = newPosition;
			FixPlayerLocation(player, player._pdir);
			FixPlrWalkTags(player);
			dPlayer[newPosition.x][newPosition.y] = player.getId() + 1;
			SetPlayerOld(player);
		}
	}
}

void MonsterAttackEnemy(Monster &monster, int hit, int minDam, int maxDam)
{
	if ((monster.flags & MFLAG_TARGETS_MONSTER) != 0)
		MonsterAttackMonster(monster, Monsters[monster.enemy], hit, minDam, maxDam);
	else
		MonsterAttackPlayer(monster, Players[monster.enemy], hit, minDam, maxDam);
}

bool MonsterAttack(Monster &monster)
{
	if (monster.animInfo.currentFrame == monster.data().animFrameNum - 1 && monster.animInfo.tickCounterOfCurrentFrame == 0) {
		MonsterAttackEnemy(monster, monster.toHit(sgGameInitInfo.nDifficulty), monster.minDamage, monster.maxDamage);
		if (monster.ai != MonsterAIID::Snake)
			PlayEffect(monster, MonsterSound::Attack);
	}
	if (IsAnyOf(monster.type().type, MT_NMAGMA, MT_YMAGMA, MT_BMAGMA, MT_WMAGMA) && monster.animInfo.currentFrame == 8 && monster.animInfo.tickCounterOfCurrentFrame == 0) {
		MonsterAttackEnemy(monster, monster.toHit(sgGameInitInfo.nDifficulty) + 10, monster.minDamage - 2, monster.maxDamage - 2);

		PlayEffect(monster, MonsterSound::Attack);
	}
	if (IsAnyOf(monster.type().type, MT_STORM, MT_RSTORM, MT_STORML, MT_MAEL) && monster.animInfo.currentFrame == 12 && monster.animInfo.tickCounterOfCurrentFrame == 0) {
		MonsterAttackEnemy(monster, monster.toHit(sgGameInitInfo.nDifficulty) - 20, monster.minDamage + 4, monster.maxDamage + 4);

		PlayEffect(monster, MonsterSound::Attack);
	}
	if (monster.ai == MonsterAIID::Snake && monster.animInfo.currentFrame == 0 && monster.animInfo.tickCounterOfCurrentFrame == 0)
		PlayEffect(monster, MonsterSound::Attack);
	if (monster.animInfo.isLastFrame()) {
		M_StartStand(monster, monster.direction);
		return true;
	}

	return false;
}

bool MonsterRangedAttack(Monster &monster)
{
	if (monster.animInfo.currentFrame == monster.data().animFrameNum - 1 && monster.animInfo.tickCounterOfCurrentFrame == 0) {
		const auto &missileType = static_cast<MissileID>(monster.var1);
		if (missileType != MissileID::Null) {
			int multimissiles = 1;
			if (missileType == MissileID::ChargedBolt)
				multimissiles = 3;
			for (int mi = 0; mi < multimissiles; mi++) {
				AddMissile(
				    monster.position.tile,
				    monster.enemyPosition,
				    monster.direction,
				    missileType,
				    TARGET_PLAYERS,
				    monster.getId(),
				    monster.var2,
				    0);
			}
		}
		PlayEffect(monster, MonsterSound::Attack);
	}

	if (monster.animInfo.isLastFrame()) {
		M_StartStand(monster, monster.direction);
		return true;
	}

	return false;
}

bool MonsterRangedSpecialAttack(Monster &monster)
{
	if (monster.animInfo.currentFrame == monster.data().animFrameNumSpecial - 1 && monster.animInfo.tickCounterOfCurrentFrame == 0 && (monster.ai != MonsterAIID::Mega || monster.var2 == 0)) {
		if (AddMissile(
		        monster.position.tile,
		        monster.enemyPosition,
		        monster.direction,
		        static_cast<MissileID>(monster.var1),
		        TARGET_PLAYERS,
		        monster.getId(),
		        monster.var3,
		        0)
		    != nullptr) {
			PlayEffect(monster, MonsterSound::Special);
		}
	}

	if (monster.ai == MonsterAIID::Mega && monster.animInfo.currentFrame == monster.data().animFrameNumSpecial - 1) {
		if (monster.var2++ == 0) {
			monster.flags |= MFLAG_ALLOW_SPECIAL;
		} else if (monster.var2 == 15) {
			monster.flags &= ~MFLAG_ALLOW_SPECIAL;
		}
	}

	if (monster.animInfo.isLastFrame()) {
		M_StartStand(monster, monster.direction);
		return true;
	}

	return false;
}

bool MonsterSpecialAttack(Monster &monster)
{
	if (monster.animInfo.currentFrame == monster.data().animFrameNumSpecial - 1 && monster.animInfo.tickCounterOfCurrentFrame == 0) {
		MonsterAttackEnemy(monster, monster.toHitSpecial(sgGameInitInfo.nDifficulty), monster.minDamageSpecial, monster.maxDamageSpecial);
	}

	if (monster.animInfo.isLastFrame()) {
		M_StartStand(monster, monster.direction);
		return true;
	}

	return false;
}

bool MonsterFadein(Monster &monster)
{
	if (((monster.flags & MFLAG_LOCK_ANIMATION) == 0 || monster.animInfo.currentFrame != 0)
	    && ((monster.flags & MFLAG_LOCK_ANIMATION) != 0 || monster.animInfo.currentFrame != monster.animInfo.numberOfFrames - 1)) {
		return false;
	}

	M_StartStand(monster, monster.direction);
	monster.flags &= ~MFLAG_LOCK_ANIMATION;

	return true;
}

bool MonsterFadeout(Monster &monster)
{
	if (((monster.flags & MFLAG_LOCK_ANIMATION) == 0 || monster.animInfo.currentFrame != 0)
	    && ((monster.flags & MFLAG_LOCK_ANIMATION) != 0 || monster.animInfo.currentFrame != monster.animInfo.numberOfFrames - 1)) {
		return false;
	}

	monster.flags &= ~MFLAG_LOCK_ANIMATION;
	monster.flags |= MFLAG_HIDDEN;

	M_StartStand(monster, monster.direction);

	return true;
}

/**
 * @brief Applies the healing effect on the monster.
 *
 * This is triggered by StartHeal()
 *
 * @param monster The monster that will be healed.
 * @return
 */
void MonsterHeal(Monster &monster)
{
	if (monster.animInfo.currentFrame == 0) {
		monster.flags &= ~MFLAG_LOCK_ANIMATION;
		monster.flags |= MFLAG_ALLOW_SPECIAL;
		if (monster.var1 + monster.hitPoints < monster.maxHitPoints) {
			monster.hitPoints = monster.var1 + monster.hitPoints;
		} else {
			monster.hitPoints = monster.maxHitPoints;
			monster.flags &= ~MFLAG_ALLOW_SPECIAL;
			monster.mode = MonsterMode::SpecialMeleeAttack;
		}
	}
}

void MonsterTalk(Monster &monster)
{
	M_StartStand(monster, monster.direction);
	monster.goal = MonsterGoal::Talking;
	if (effect_is_playing(Speeches[monster.talkMsg].sfxnr))
		return;
	InitQTextMsg(monster.talkMsg);
	if (monster.uniqueType == UniqueMonsterType::SnotSpill) {
		if (monster.talkMsg == TEXT_BANNER10 && (monster.flags & MFLAG_QUEST_COMPLETE) == 0) {
			ObjChangeMap(SetPiece.position.x, SetPiece.position.y, SetPiece.position.x + (SetPiece.size.width / 2) + 2, SetPiece.position.y + (SetPiece.size.height / 2) - 2);
			auto tren = TransVal;
			TransVal = 9;
			DRLG_MRectTrans({ SetPiece.position, WorldTileSize(SetPiece.size.width / 2 + 4, SetPiece.size.height / 2) });
			TransVal = tren;
			Quests[Q_LTBANNER]._qvar1 = 2;
			if (Quests[Q_LTBANNER]._qactive == QUEST_INIT)
				Quests[Q_LTBANNER]._qactive = QUEST_ACTIVE;
			monster.flags |= MFLAG_QUEST_COMPLETE;
			NetSendCmdQuest(true, Quests[Q_LTBANNER]);
		}
		if (Quests[Q_LTBANNER]._qvar1 < 2) {
			app_fatal(StrCat("SS Talk = ", monster.talkMsg, ", Flags = ", monster.flags));
		}
	}
	if (monster.uniqueType == UniqueMonsterType::Lachdan) {
		if (monster.talkMsg == TEXT_VEIL9) {
			Quests[Q_VEIL]._qactive = QUEST_ACTIVE;
			Quests[Q_VEIL]._qlog = true;
			NetSendCmdQuest(true, Quests[Q_VEIL]);
		}
	}
	if (monster.uniqueType == UniqueMonsterType::WarlordOfBlood) {
		Quests[Q_WARLORD]._qvar1 = QS_WARLORD_TALKING;
		NetSendCmdQuest(true, Quests[Q_WARLORD]);
	}
	if (monster.uniqueType == UniqueMonsterType::Lazarus && UseMultiplayerQuests()) {
		Quests[Q_BETRAYER]._qvar1 = 6;
		monster.goal = MonsterGoal::Normal;
		monster.activeForTicks = UINT8_MAX;
		monster.talkMsg = TEXT_NONE;
	}
}

bool MonsterGotHit(Monster &monster)
{
	if (monster.animInfo.isLastFrame()) {
		M_StartStand(monster, monster.direction);

		return true;
	}

	return false;
}

void ReleaseMinions(const Monster &leader)
{
	for (size_t i = 0; i < ActiveMonsterCount; i++) {
		auto &minion = Monsters[ActiveMonsters[i]];
		if (minion.leaderRelation == LeaderRelation::Leashed && minion.getLeader() == &leader) {
			minion.setLeader(nullptr);
		}
	}
}

void ShrinkLeaderPacksize(const Monster &monster)
{
	if (monster.leaderRelation == LeaderRelation::Leashed) {
		monster.getLeader()->packSize--;
	}
}

void MonsterDeath(Monster &monster)
{
	monster.var1++;
	if (monster.type().type == MT_DIABLO) {
		if (monster.var1 == 140) {
			AddMissile({ 0, 0 }, monster.position.tile, Direction::South, MissileID::DiabloApocalypseBoom, TARGET_BOTH, monster.getId(), 0, 0);
			dMonster[monster.position.tile.x][monster.position.tile.y] = 0;
			monster.isInvalid = true;
			M_UpdateRelations(monster);
		}
	} else if (monster.animInfo.isLastFrame()) {
		if (monster.isUnique() || monster.isObsidianBalrogGuard() || monster.isVenomfletchGuard())
			AddCorpse(monster.position.tile, monster.corpseId, monster.direction);
		else
			AddCorpse(monster.position.tile, monster.type().corpseId, monster.direction);

		dMonster[monster.position.tile.x][monster.position.tile.y] = 0;
		monster.isInvalid = true;

		M_UpdateRelations(monster);
	}
}

bool MonsterSpecialStand(Monster &monster)
{
	if (monster.animInfo.currentFrame == monster.data().animFrameNumSpecial - 1 && monster.animInfo.tickCounterOfCurrentFrame == 0)
		PlayEffect(monster, MonsterSound::Special);

	if (monster.animInfo.isLastFrame()) {
		M_StartStand(monster, monster.direction);
		return true;
	}

	return false;
}

bool MonsterDelay(Monster &monster)
{
	monster.changeAnimationData(MonsterGraphic::Stand, GetMonsterDirection(monster));
	if (monster.ai == MonsterAIID::Lazarus) {
		if (monster.var2 > 8 || monster.var2 < 0)
			monster.var2 = 8;
	}

	if (monster.var2-- == 0) {
		int oFrame = monster.animInfo.currentFrame;
		M_StartStand(monster, monster.direction);
		monster.animInfo.currentFrame = oFrame;
		return true;
	}

	return false;
}

void MonsterPetrified(Monster &monster)
{
	if (monster.hitPoints <= 0) {
		dMonster[monster.position.tile.x][monster.position.tile.y] = 0;
		monster.isInvalid = true;
	}
}

Monster *AddSkeleton(Point position, Direction dir, bool inMap)
{
	size_t typeCount = 0;
	size_t skeletonIndexes[SkeletonTypes.size()];
	for (size_t i = 0; i < LevelMonsterTypeCount; i++) {
		if (IsSkel(LevelMonsterTypes[i].type)) {
			skeletonIndexes[typeCount++] = i;
		}
	}

	if (typeCount == 0) {
		return nullptr;
	}

	const size_t typeIndex = skeletonIndexes[GenerateRnd(typeCount)];
	return AddMonster(position, dir, typeIndex, inMap);
}

void SpawnSkeleton(Point position, Direction dir)
{
	if (IsReliquaryLevel(currlevel)) {
		const size_t templarType = GetMonsterTypeIndex(MT_UDEDBLRG);
		if (templarType < LevelMonsterTypeCount) {
			AddMonster(position, dir, templarType, true);
		}
		return;
	}
	Monster *skeleton = AddSkeleton(position, dir, true);
	if (skeleton != nullptr)
		StartSpecialStand(*skeleton, dir);
}

bool IsLineNotSolid(Point startPoint, Point endPoint)
{
	return LineClear(IsTileNotSolid, startPoint, endPoint);
}

void FollowTheLeader(Monster &monster)
{
	if (monster.leaderRelation != LeaderRelation::Leashed)
		return;

	Monster *leader = monster.getLeader();
	if (leader == nullptr)
		return;

	if (leader->activeForTicks > monster.activeForTicks) {
		monster.position.last = leader->position.tile;
		monster.activeForTicks = leader->activeForTicks - 1;
	}

	if (monster.ai != MonsterAIID::Gargoyle || (monster.flags & MFLAG_ALLOW_SPECIAL) == 0)
		return;
	if (leader->mode == MonsterMode::SpecialMeleeAttack)
		return;
	monster.flags &= ~MFLAG_ALLOW_SPECIAL;
	monster.mode = MonsterMode::SpecialMeleeAttack;
}

void GroupUnity(Monster &monster)
{
	if (monster.leaderRelation == LeaderRelation::None)
		return;

	// No unique monster would be a minion of someone else!
	assert(!monster.isUnique());

	// Someone with a leaderRelation should have a leader, if we end up trying to access a nullptr then the relation was already broken...

	auto &leader = *monster.getLeader();
	if (IsLineNotSolid(monster.position.tile, leader.position.future)) {
		if (monster.leaderRelation == LeaderRelation::Separated
		    && monster.position.tile.WalkingDistance(leader.position.future) < 4) {
			// Reunite the separated monster with the pack
			leader.packSize++;
			monster.leaderRelation = LeaderRelation::Leashed;
		}
	} else if (monster.leaderRelation == LeaderRelation::Leashed) {
		leader.packSize--;
		monster.leaderRelation = LeaderRelation::Separated;
	}

	if (monster.leaderRelation == LeaderRelation::Leashed) {
		if (monster.activeForTicks > leader.activeForTicks) {
			leader.position.last = monster.position.tile;
			leader.activeForTicks = monster.activeForTicks - 1;
		}
		if (leader.ai == MonsterAIID::Gargoyle && (leader.flags & MFLAG_ALLOW_SPECIAL) != 0) {
			leader.flags &= ~MFLAG_ALLOW_SPECIAL;
			leader.mode = MonsterMode::SpecialMeleeAttack;
		}
	}
}

bool RandomWalk(Monster &monster, Direction md)
{
	Direction mdtemp = md;

	bool ok = DirOK(monster, md);
	if (FlipCoin())
		ok = ok || (md = Right(mdtemp), DirOK(monster, md)) || (md = Left(mdtemp), DirOK(monster, md));
	else
		ok = ok || (md = Left(mdtemp), DirOK(monster, md)) || (md = Right(mdtemp), DirOK(monster, md));
	if (FlipCoin()) {
		ok = ok
		    || (md = Left(Left(mdtemp)), DirOK(monster, md))
		    || (md = Right(Right(mdtemp)), DirOK(monster, md));
	} else {
		ok = ok
		    || (md = Right(Right(mdtemp)), DirOK(monster, md))
		    || (md = Left(Left(mdtemp)), DirOK(monster, md));
	}
	if (ok)
		Walk(monster, md);
	return ok;
}

bool RandomWalk2(Monster &monster, Direction md)
{
	Direction mdtemp = md;
	bool ok = DirOK(monster, md); // Can we continue in the same direction

	// Randomly go left or right
	if (FlipCoin()) {
		ok = ok || (mdtemp = Right(md), DirOK(monster, Right(md))) || (mdtemp = Left(md), DirOK(monster, Left(md)));
	} else {
		ok = ok || (mdtemp = Left(md), DirOK(monster, Left(md))) || (mdtemp = Right(md), DirOK(monster, Right(md)));
	}

	if (ok)
		Walk(monster, mdtemp);

	return ok;
}

/**
 * @brief Check if a tile is affected by a spell we are vunerable to
 */
bool IsTileSafe(const Monster &monster, Point position)
{
	if (!InDungeonBounds(position))
		return false;

	const bool fearsFire = (monster.resistance & IMMUNE_FIRE) == 0 || monster.type().type == MT_DIABLO;
	const bool fearsLightning = (monster.resistance & IMMUNE_LIGHTNING) == 0 || monster.type().type == MT_DIABLO;

	return !(fearsFire && HasAnyOf(dFlags[position.x][position.y], DungeonFlag::MissileFireWall))
	    && !(fearsLightning && HasAnyOf(dFlags[position.x][position.y], DungeonFlag::MissileLightningWall));
}

/**
 * @brief Check that the given tile is not currently blocked
 */
bool IsTileAvailable(Point position)
{
	if (dPlayer[position.x][position.y] != 0 || dMonster[position.x][position.y] != 0)
		return false;

	if (!IsTileWalkable(position))
		return false;

	return true;
}

int ChebyshevDistance(Point a, Point b)
{
	return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

bool IsLivingPlayerOnActiveLevel(const Player &player)
{
	return player.plractive
	    && player.isOnActiveLevel()
	    && !player._pLvlChanging
	    && (player._pHitPoints >> 6) > 0;
}

bool IsCrypt4SanctuaryTrioMember(const Monster &monster)
{
	return currlevel == 24
	    && !setlevel
	    && (monster.uniqueType == UniqueMonsterType::Andariel
	        || monster.isObsidianBalrogGuard()
	        || monster.isVenomfletchGuard());
}

Monster *FindLivingAndarielOnCrypt4()
{
	if (currlevel != 24 || setlevel)
		return nullptr;

	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		Monster &candidate = Monsters[ActiveMonsters[i]];
		if (candidate.uniqueType == UniqueMonsterType::Andariel
		    && !candidate.isInvalid
		    && (candidate.hitPoints >> 6) > 0
		    && candidate.mode != MonsterMode::Death) {
			return &candidate;
		}
	}
	return nullptr;
}

int FindClosestLivingPlayerOnActiveLevel(Point from)
{
	int bestPlayer = -1;
	int bestDist = INT_MAX;
	for (size_t pnum = 0; pnum < Players.size(); ++pnum) {
		const Player &player = Players[pnum];
		if (!IsLivingPlayerOnActiveLevel(player))
			continue;
		const int dist = ChebyshevDistance(from, player.position.tile);
		if (bestPlayer == -1 || dist < bestDist) {
			bestPlayer = static_cast<int>(pnum);
			bestDist = dist;
		}
	}
	return bestPlayer;
}

bool HasTier1MeleeThreatOnAndariel(Point andarielPos)
{
	for (size_t pnum = 0; pnum < Players.size(); ++pnum) {
		const Player &player = Players[pnum];
		if (!IsLivingPlayerOnActiveLevel(player))
			continue;
		if (ChebyshevDistance(player.position.tile, andarielPos) <= 2)
			return true;
	}
	return false;
}

bool IsSanctuaryDoorwayTile(Point pt)
{
	if (!InDungeonBounds(pt) || AndarielSanctuaryWorldBounds.size.width <= 0 || AndarielSanctuaryWorldBounds.size.height <= 0)
		return false;
	if (!AndarielSanctuaryWorldBounds.contains(pt))
		return false;

	const int minX = AndarielSanctuaryWorldBounds.position.x;
	const int minY = AndarielSanctuaryWorldBounds.position.y;
	const int maxX = minX + AndarielSanctuaryWorldBounds.size.width - 1;
	const int maxY = minY + AndarielSanctuaryWorldBounds.size.height - 1;
	if (pt.x <= minX + 1 || pt.x >= maxX - 1 || pt.y <= minY + 1 || pt.y >= maxY - 1) {
		constexpr std::array<Displacement, 4> kDirs = { { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } } };
		for (const Displacement &d : kDirs) {
			const Point neighbor = pt + d;
			if (!AndarielSanctuaryWorldBounds.contains(neighbor) && IsAndarielClearTile(neighbor))
				return true;
		}
	}

	const bool solidN = !IsAndarielClearTile(pt + Displacement { 0, -1 });
	const bool solidS = !IsAndarielClearTile(pt + Displacement { 0, 1 });
	const bool solidE = !IsAndarielClearTile(pt + Displacement { 1, 0 });
	const bool solidW = !IsAndarielClearTile(pt + Displacement { -1, 0 });
	return (solidN && solidS && !solidE && !solidW) || (solidE && solidW && !solidN && !solidS);
}

void WakeCrypt4SanctuaryTrio(Monster &source, int preferredPlayerId)
{
	if (!IsCrypt4SanctuaryTrioMember(source))
		return;

	int targetPlayerId = -1;
	if (preferredPlayerId >= 0
	    && static_cast<size_t>(preferredPlayerId) < Players.size()
	    && IsLivingPlayerOnActiveLevel(Players[preferredPlayerId])) {
		targetPlayerId = preferredPlayerId;
	} else if ((source.flags & MFLAG_TARGETS_MONSTER) == 0
	    && source.enemy < Players.size()
	    && IsLivingPlayerOnActiveLevel(Players[source.enemy])) {
		targetPlayerId = static_cast<int>(source.enemy);
	} else {
		targetPlayerId = FindClosestLivingPlayerOnActiveLevel(source.position.tile);
	}
	if (targetPlayerId < 0)
		return;

	const Player &targetPlayer = Players[targetPlayerId];

	if (!source.isInvalid
	    && (source.hitPoints >> 6) > 0
	    && source.mode != MonsterMode::Death
	    && source.mode != MonsterMode::Petrified
	    && source.activeForTicks == 0) {
		source.activeForTicks = UINT8_MAX;
		source.flags &= ~(MFLAG_TARGETS_MONSTER | MFLAG_NO_ENEMY);
		source.enemy = static_cast<uint8_t>(targetPlayerId);
		source.enemyPosition = targetPlayer.position.future;
		source.position.last = targetPlayer.position.future;
	}

	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		Monster &other = Monsters[ActiveMonsters[i]];
		if (&other == &source || !IsCrypt4SanctuaryTrioMember(other))
			continue;
		if (other.isInvalid
		    || (other.hitPoints >> 6) <= 0
		    || other.mode == MonsterMode::Death
		    || other.mode == MonsterMode::Petrified) {
			continue;
		}

		const bool wasAsleep = (other.activeForTicks == 0);
		other.activeForTicks = UINT8_MAX;
		if (wasAsleep || (other.flags & MFLAG_NO_ENEMY) != 0) {
			other.flags &= ~(MFLAG_TARGETS_MONSTER | MFLAG_NO_ENEMY);
			other.enemy = static_cast<uint8_t>(targetPlayerId);
			other.enemyPosition = targetPlayer.position.future;
			other.position.last = targetPlayer.position.future;
		}
	}
}

int SelectMalakorBodyguardTarget(const Monster &malakor, const Monster *andariel, bool &hasTier1Threat)
{
	hasTier1Threat = false;
	if (andariel == nullptr) {
		return FindClosestLivingPlayerOnActiveLevel(malakor.position.tile);
	}

	const Point andPos = andariel->position.tile;
	const int andTargetId = ((andariel->flags & MFLAG_TARGETS_MONSTER) == 0 && (andariel->flags & MFLAG_NO_ENEMY) == 0)
	    ? static_cast<int>(andariel->enemy)
	    : -1;

	int bestPlayer = -1;
	int bestTier = 4;
	bool bestAttacking = false;
	int bestDistToAndariel = INT_MAX;

	for (size_t pnum = 0; pnum < Players.size(); ++pnum) {
		const Player &player = Players[pnum];
		if (!IsLivingPlayerOnActiveLevel(player))
			continue;

		const int distAnd = ChebyshevDistance(player.position.tile, andPos);
		int tier = 3;
		if (distAnd <= 2) {
			tier = 1;
		} else if (distAnd <= 5 || (static_cast<int>(pnum) == andTargetId && distAnd <= 7)) {
			tier = 2;
		}
		const bool attacking = (tier == 1 && player._pmode == PM_ATTACK);

		const bool isBetter = (bestPlayer == -1)
		    || (tier < bestTier)
		    || (tier == bestTier && attacking && !bestAttacking)
		    || (tier == bestTier && attacking == bestAttacking && distAnd < bestDistToAndariel);
		if (isBetter) {
			bestPlayer = static_cast<int>(pnum);
			bestTier = tier;
			bestAttacking = attacking;
			bestDistToAndariel = distAnd;
		}
	}

	hasTier1Threat = (bestTier == 1);
	return bestPlayer;
}

bool ApplyMalakorBodyguardTarget(Monster &malakor, const Monster *andariel, bool &hasTier1Threat)
{
	const int targetId = SelectMalakorBodyguardTarget(malakor, andariel, hasTier1Threat);
	if (targetId < 0)
		return false;

	const Player &targetPlayer = Players[targetId];
	malakor.flags &= ~(MFLAG_TARGETS_MONSTER | MFLAG_NO_ENEMY);
	malakor.enemy = static_cast<uint8_t>(targetId);
	malakor.enemyPosition = targetPlayer.position.future;
	malakor.position.last = targetPlayer.position.future;
	return true;
}

Point FindMalakorFlankTile(const Monster &malakor, Point andPos, Point threatPos)
{
	Point bestTile = andPos;
	bool found = false;
	int bestThreatDist = INT_MAX;
	int bestSelfDist = INT_MAX;
	const bool andarielInSanctuary = AndarielSanctuaryWorldBounds.size.width > 0
	    && AndarielSanctuaryWorldBounds.size.height > 0
	    && AndarielSanctuaryWorldBounds.contains(andPos);

	for (int dy = -4; dy <= 4; ++dy) {
		for (int dx = -4; dx <= 4; ++dx) {
			const int distAnd = std::max(std::abs(dx), std::abs(dy));
			if (distAnd < 2 || distAnd > 4)
				continue;
			const Point pt = andPos + Displacement { dx, dy };
			if (!InDungeonBounds(pt) || !IsAndarielClearTile(pt))
				continue;
			if (andarielInSanctuary && !AndarielSanctuaryWorldBounds.contains(pt))
				continue;
			if (IsSanctuaryDoorwayTile(pt))
				continue;
			if (pt != malakor.position.tile && (dMonster[pt.x][pt.y] != 0 || dPlayer[pt.x][pt.y] != 0))
				continue;

			const int threatDist = ChebyshevDistance(pt, threatPos);
			const int selfDist = ChebyshevDistance(pt, malakor.position.tile);
			if (!found || threatDist < bestThreatDist || (threatDist == bestThreatDist && selfDist < bestSelfDist)) {
				found = true;
				bestTile = pt;
				bestThreatDist = threatDist;
				bestSelfDist = selfDist;
			}
		}
	}

	return bestTile;
}

bool WalkTowardTileConstrained(Monster &monster, Point goalTile, tl::function_ref<bool(Point)> allowTile)
{
	if (monster.position.tile == goalTile)
		return false;

	const Direction md = GetDirection(monster.position.tile, goalTile);
	const std::array<Direction, 5> candidates = { {
	    md,
	    Left(md),
	    Right(md),
	    Left(Left(md)),
	    Right(Right(md)),
	} };

	Direction bestDir = Direction::NoDirection;
	int bestDist = INT_MAX;
	for (Direction dir : candidates) {
		const Point next = monster.position.tile + dir;
		if (!DirOK(monster, dir) || !allowTile(next))
			continue;
		const int dist = ChebyshevDistance(next, goalTile);
		if (bestDir == Direction::NoDirection || dist < bestDist) {
			bestDir = dir;
			bestDist = dist;
		}
	}

	if (bestDir != Direction::NoDirection)
		return Walk(monster, bestDir);

	return false;
}

int SelectVenomfletchBacklineTarget(const Monster &venomfletch, const Monster *andariel)
{
	if (andariel == nullptr) {
		return FindClosestLivingPlayerOnActiveLevel(venomfletch.position.tile);
	}

	const Point andPos = andariel->position.tile;
	int bestPlayer = -1;
	int bestGroup = 2;
	int bestLosRank = 2;
	int bestDistSelf = INT_MAX;

	for (size_t pnum = 0; pnum < Players.size(); ++pnum) {
		const Player &player = Players[pnum];
		if (!IsLivingPlayerOnActiveLevel(player))
			continue;

		const int distAnd = ChebyshevDistance(player.position.tile, andPos);
		const int distSelf = ChebyshevDistance(player.position.tile, venomfletch.position.tile);
		const int group = (distAnd > 2) ? 0 : 1; // Inverse of Malakor: prioritize backline/ranged players outside melee of Andariel
		const int losRank = (distSelf <= 14 && LineClearMissile(venomfletch.position.tile, player.position.tile)) ? 0 : 1;

		const bool isBetter = (bestPlayer == -1)
		    || (group < bestGroup)
		    || (group == bestGroup && losRank < bestLosRank)
		    || (group == bestGroup && losRank == bestLosRank && distSelf < bestDistSelf);
		if (isBetter) {
			bestPlayer = static_cast<int>(pnum);
			bestGroup = group;
			bestLosRank = losRank;
			bestDistSelf = distSelf;
		}
	}

	return bestPlayer;
}

bool ApplyVenomfletchBacklineTarget(Monster &venomfletch, const Monster *andariel)
{
	const int targetId = SelectVenomfletchBacklineTarget(venomfletch, andariel);
	if (targetId < 0)
		return false;

	const Player &targetPlayer = Players[targetId];
	venomfletch.flags &= ~(MFLAG_TARGETS_MONSTER | MFLAG_NO_ENEMY);
	venomfletch.enemy = static_cast<uint8_t>(targetId);
	venomfletch.enemyPosition = targetPlayer.position.future;
	venomfletch.position.last = targetPlayer.position.future;
	return true;
}

/**
 * @brief If a monster can access the given tile (possibly by opening a door)
 */
bool IsTileAccessibleInternal(const Monster &monster, Point position)
{
	if (dPlayer[position.x][position.y] != 0 || dMonster[position.x][position.y] != 0)
		return false;

	if (!IsTileWalkable(position, (monster.flags & MFLAG_CAN_OPEN_DOOR) != 0))
		return false;

	if (currlevel == 24 && !setlevel) {
		if (monster.isVenomfletchGuard()) {
			if (const Monster *andariel = FindLivingAndarielOnCrypt4(); andariel != nullptr) {
				const int curDist = ChebyshevDistance(monster.position.tile, andariel->position.tile);
				const int nextDist = ChebyshevDistance(position, andariel->position.tile);
				if (nextDist > 10 && nextDist >= curDist)
					return false;
			}
		}
		if (monster.isObsidianBalrogGuard()) {
			if (const Monster *andariel = FindLivingAndarielOnCrypt4();
			    andariel != nullptr && !HasTier1MeleeThreatOnAndariel(andariel->position.tile)) {
				const int curDist = ChebyshevDistance(monster.position.tile, andariel->position.tile);
				const int nextDist = ChebyshevDistance(position, andariel->position.tile);
				if (nextDist > 6 && nextDist >= curDist)
					return false;
			}
		}
	}

	if (IsReliquaryLevel(currlevel) && currlevel == kReliquaryLevel2 && monster.type().type == MT_BALROG
	    && gReliquaryAstralPitAnchor.valid && !gReliquaryAstralPitAnchor.unlocked) {
		const ReliquaryAstralPitAnchor &pit = gReliquaryAstralPitAnchor;
		if (position.x < pit.pitBoundsMin.x || position.x > pit.pitBoundsMax.x
		    || position.y < pit.pitBoundsMin.y || position.y > pit.pitBoundsMax.y) {
			return false;
		}
	}

	return IsTileSafe(monster, position);
}

bool AiPlanWalk(Monster &monster)
{
	int8_t path[MaxPathLength];

	/** Maps from walking path step to facing direction. */
	const Direction plr2monst[9] = { Direction::South, Direction::NorthEast, Direction::NorthWest, Direction::SouthEast, Direction::SouthWest, Direction::North, Direction::East, Direction::South, Direction::West };

	if (FindPath([&monster](Point position) { return IsTileAccessibleInternal(monster, position); }, monster.position.tile, monster.enemyPosition, path) == 0) {
		return false;
	}

	RandomWalk(monster, plr2monst[path[0]]);
	return true;
}

Direction Turn(Direction direction, bool turnLeft)
{
	return turnLeft ? Left(direction) : Right(direction);
}

bool RoundWalk(Monster &monster, Direction direction, int8_t *dir)
{
	Direction turn45deg = Turn(direction, *dir != 0);
	Direction turn90deg = Turn(turn45deg, *dir != 0);

	// Turn 90 degrees
	if (Walk(monster, turn90deg)) {
		return true;
	}

	// Only do a small turn
	if (Walk(monster, turn45deg)) {
		return true;
	}

	// Continue straight
	if (Walk(monster, direction)) {
		return true;
	}

	// Try 90 degrees in the opposite than desired direction
	*dir = (*dir == 0) ? 1 : 0;
	return RandomWalk(monster, Opposite(turn90deg));
}

bool AiPlanPath(Monster &monster)
{
	if (monster.type().type != MT_GOLEM) {
		if (monster.activeForTicks == 0)
			return false;
		if (monster.mode != MonsterMode::Stand)
			return false;
		if (IsNoneOf(monster.goal, MonsterGoal::Normal, MonsterGoal::Move, MonsterGoal::Attack))
			return false;
		if (monster.position.tile == GolemHoldingCell)
			return false;
	}

	bool clear = LineClear(
	    [&monster](Point position) { return IsTileAvailable(monster, position); },
	    monster.position.tile,
	    monster.enemyPosition);
	if (!clear || (monster.pathCount >= 5 && monster.pathCount < 8)) {
		if ((monster.flags & MFLAG_CAN_OPEN_DOOR) != 0)
			MonstCheckDoors(monster);
		monster.pathCount++;
		if (monster.pathCount < 5)
			return false;
		if (AiPlanWalk(monster))
			return true;
	}

	if (monster.type().type != MT_GOLEM)
		monster.pathCount = 0;

	return false;
}

void AiAvoidance(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	Direction md = GetDirection(monster.position.tile, monster.position.last);
	if (monster.activeForTicks < UINT8_MAX)
		MonstCheckDoors(monster);
	int v = GenerateRnd(100);
	unsigned distanceToEnemy = monster.distanceToEnemy();
	if (distanceToEnemy >= 2 && monster.activeForTicks == UINT8_MAX && dTransVal[monster.position.tile.x][monster.position.tile.y] == dTransVal[monster.enemyPosition.x][monster.enemyPosition.y]) {
		if (monster.goal == MonsterGoal::Move || (distanceToEnemy >= 4 && FlipCoin(4))) {
			if (monster.goal != MonsterGoal::Move) {
				monster.goalVar1 = 0;
				monster.goalVar2 = GenerateRnd(2);
			}
			monster.goal = MonsterGoal::Move;
			if ((monster.goalVar1++ >= static_cast<int>(2 * distanceToEnemy) && DirOK(monster, md)) || dTransVal[monster.position.tile.x][monster.position.tile.y] != dTransVal[monster.enemyPosition.x][monster.enemyPosition.y]) {
				monster.goal = MonsterGoal::Normal;
			} else if (!RoundWalk(monster, md, &monster.goalVar2)) {
				AiDelay(monster, GenerateRnd(10) + 10);
			}
		}
	} else {
		monster.goal = MonsterGoal::Normal;
	}
	if (monster.goal == MonsterGoal::Normal) {
		if (distanceToEnemy >= 2) {
			if ((monster.var2 > 20 && v < 2 * monster.intelligence + 28)
			    || (IsMonsterModeMove(static_cast<MonsterMode>(monster.var1))
			        && monster.var2 == 0
			        && v < 2 * monster.intelligence + 78)) {
				RandomWalk(monster, md);
			}
		} else if (v < 2 * monster.intelligence + 23) {
			monster.direction = md;
			if (IsAnyOf(monster.ai, MonsterAIID::GoatMelee, MonsterAIID::Gharbad) && monster.hitPoints < (monster.maxHitPoints / 2) && !FlipCoin())
				StartSpecialAttack(monster);
			else
				StartAttack(monster);
		}
	}

	monster.checkStandAnimationIsLoaded(md);
}

MissileID GetMissileType(MonsterAIID ai)
{
	switch (ai) {
	case MonsterAIID::GoatMelee:
		return MissileID::Arrow;
	case MonsterAIID::Succubus:
	case MonsterAIID::LazarusSuccubus:
		return MissileID::BloodStar;
	case MonsterAIID::Acid:
	case MonsterAIID::AcidUnique:
		return MissileID::Acid;
	case MonsterAIID::FireBat:
		return MissileID::Firebolt;
	case MonsterAIID::Torchant:
		return MissileID::Fireball;
	case MonsterAIID::Lich:
		return MissileID::OrangeFlare;
	case MonsterAIID::ArchLich:
		return MissileID::YellowFlare;
	case MonsterAIID::Psychorb:
		return MissileID::BlueFlare;
	case MonsterAIID::Necromorb:
		return MissileID::RedFlare;
	case MonsterAIID::Magma:
		return MissileID::MagmaBall;
	case MonsterAIID::Storm:
		return MissileID::ThinLightningControl;
	case MonsterAIID::Diablo:
		return MissileID::DiabloApocalypse;
	case MonsterAIID::BoneDemon:
		return MissileID::BlueFlare2;
	default:
		return MissileID::Arrow;
	}
}

void SpawnAndarielAcidNova(Monster &monster)
{
	const int boltCount = 5 + GenerateRnd(4); // Deterministic 5..8 fanned Acid projectiles
	int vx = monster.enemyPosition.x - monster.position.tile.x;
	int vy = monster.enemyPosition.y - monster.position.tile.y;
	const int maxAbs = std::max(abs(vx), abs(vy));
	if (maxAbs == 0) {
		const Displacement d = Displacement(monster.direction) * 8;
		vx = d.deltaX;
		vy = d.deltaY;
	} else {
		vx = (vx * 8) / maxAbs;
		vy = (vy * 8) / maxAbs;
	}

	const int px = -vy;
	const int py = vx;
	const int den = boltCount + 1;
	const int monsterId = static_cast<int>(monster.getId());

	for (int i = 0; i < boltCount; i++) {
		const int offsetIdx = 2 * i - (boltCount - 1);
		Point dst {
			clamp(monster.position.tile.x + vx + (px * offsetIdx) / den, 1, MAXDUNX - 2),
			clamp(monster.position.tile.y + vy + (py * offsetIdx) / den, 1, MAXDUNY - 2),
		};
		if (dst == monster.position.tile) {
			dst = monster.position.tile + monster.direction;
		}
		AddMissile(
		    monster.position.tile,
		    dst,
		    GetDirection(monster.position.tile, dst),
		    MissileID::Acid,
		    TARGET_PLAYERS,
		    monsterId,
		    0,
		    0);
	}
}

void SpawnAndarielAcidFireWall(Monster &monster, Direction md)
{
	constexpr int HalfWallLength = 2; // Cap total wall length to 5 tiles (center + 2 left + 2 right)
	const int monsterId = static_cast<int>(monster.getId());
	Point center = monster.enemyPosition;
	if (!InDungeonBounds(center) || TileHasAny(dPiece[center.x][center.y], TileProperties::BlockMissile)) {
		center = monster.position.tile + md;
	}
	if (!InDungeonBounds(center) || TileHasAny(dPiece[center.x][center.y], TileProperties::BlockMissile)) {
		return;
	}

	const auto spawnTile = [&](Point pos) -> bool {
		if (!InDungeonBounds(pos) || TileHasAny(dPiece[pos.x][pos.y], TileProperties::BlockMissile)) {
			return false;
		}
		Missile *wall = AddMissile(pos, pos, md, MissileID::FireWall, TARGET_PLAYERS, monsterId, 0, 0);
		if (wall != nullptr) {
			wall->isAcidFireWall = true;
		}
		return true;
	};

	spawnTile(center);

	const Direction leftDir = Left(Left(md));
	Point leftPos = center;
	for (int step = 0; step < HalfWallLength; step++) {
		leftPos += leftDir;
		if (!spawnTile(leftPos)) {
			break;
		}
	}

	const Direction rightDir = Right(Right(md));
	Point rightPos = center;
	for (int step = 0; step < HalfWallLength; step++) {
		rightPos += rightDir;
		if (!spawnTile(rightPos)) {
			break;
		}
	}
}

void AiAndariel(Monster &monster)
{
	if (monster.acidNovaCooldown > 0)
		monster.acidNovaCooldown--;
	if (monster.acidWallCooldown > 0)
		monster.acidWallCooldown--;

	if (monster.mode != MonsterMode::Stand) {
		return;
	}

	if (monster.activeForTicks == UINT8_MAX || (monster.flags & MFLAG_TARGETS_MONSTER) != 0) {
		Direction md = GetMonsterDirection(monster);
		if (monster.activeForTicks < UINT8_MAX)
			MonstCheckDoors(monster);
		monster.direction = md;

		const unsigned dist = monster.distanceToEnemy();
		const bool hasLine = LineClearMissile(monster.position.tile, monster.enemyPosition);

		// Melee pressure: scaled-down green Acid Firewall on deterministic cooldown when target is close.
		if (dist <= 3 && monster.acidWallCooldown == 0 && hasLine) {
			SpawnAndarielAcidFireWall(monster, md);
			StartRangedAttack(monster, MissileID::Null, 0);
			monster.acidWallCooldown = static_cast<uint16_t>(140 + GenerateRnd(60));
			return;
		}

		// Melee + Ranged burst: fanned 5-8 Acid Split Nova on deterministic cooldown.
		if (monster.acidNovaCooldown == 0 && hasLine) {
			SpawnAndarielAcidNova(monster);
			StartRangedAttack(monster, MissileID::Null, 0);
			monster.acidNovaCooldown = static_cast<uint16_t>(80 + GenerateRnd(40));
			return;
		}

		// Direct melee strike when adjacent.
		if (dist <= 1) {
			StartAttack(monster);
			return;
		}

		// Aggressive advance + ranged Acid spit pressure (never flees/kites via Opposite(md)).
		if (hasLine && GenerateRnd(100) < 45) {
			StartRangedAttack(monster, MissileID::Acid, 0);
			return;
		}

		if (RandomWalk(monster, md)) {
			return;
		}
		if (hasLine) {
			StartRangedAttack(monster, MissileID::Acid, 0);
			return;
		}
		monster.checkStandAnimationIsLoaded(md);
		return;
	}

	if (monster.activeForTicks != 0) {
		Direction md = GetDirection(monster.position.tile, monster.position.last);
		MonstCheckDoors(monster);
		RandomWalk(monster, md);
	}
}

void AiRanged(Monster &monster)
{
	if (monster.uniqueType == UniqueMonsterType::Andariel) {
		AiAndariel(monster);
		return;
	}

	const Monster *crypt4Andariel = nullptr;
	if (monster.isVenomfletchGuard() && currlevel == 24 && !setlevel) {
		crypt4Andariel = FindLivingAndarielOnCrypt4();
		ApplyVenomfletchBacklineTarget(monster, crypt4Andariel);
	}

	if (monster.mode != MonsterMode::Stand) {
		return;
	}

	if (monster.isVenomfletchGuard() && currlevel == 24 && !setlevel
	    && crypt4Andariel != nullptr && monster.activeForTicks != 0) {
		const Point andPos = crypt4Andariel->position.tile;
		const int distFromAndariel = ChebyshevDistance(monster.position.tile, andPos);
		if (distFromAndariel > 9) {
			if ((monster.flags & MFLAG_CAN_OPEN_DOOR) != 0)
				MonstCheckDoors(monster);
			const bool inSanctuary = AndarielSanctuaryWorldBounds.size.width > 0
			    && AndarielSanctuaryWorldBounds.size.height > 0
			    && AndarielSanctuaryWorldBounds.contains(monster.position.tile);
			if (!WalkTowardTileConstrained(monster, andPos, [&](Point next) {
			        const int nextDist = ChebyshevDistance(next, andPos);
			        if (nextDist >= distFromAndariel && nextDist > 9)
			            return false;
			        if (inSanctuary && IsSanctuaryDoorwayTile(next))
			            return false;
			        return true;
			    })) {
				if (!WalkTowardTileConstrained(monster, andPos, [&](Point next) {
				        const int nextDist = ChebyshevDistance(next, andPos);
				        return nextDist < distFromAndariel || nextDist <= 9;
				    })) {
					RandomWalk(monster, GetDirection(monster.position.tile, andPos));
				}
			}
			if (monster.mode == MonsterMode::Stand) {
				AiDelay(monster, GenerateRnd(5) + 3);
			}
			return;
		}
	}

	if (monster.activeForTicks == UINT8_MAX || (monster.flags & MFLAG_TARGETS_MONSTER) != 0) {
		Direction md = GetMonsterDirection(monster);
		if (monster.activeForTicks < UINT8_MAX)
			MonstCheckDoors(monster);
		monster.direction = md;
		if (static_cast<MonsterMode>(monster.var1) == MonsterMode::RangedAttack) {
			AiDelay(monster, GenerateRnd(20));
		} else if (monster.distanceToEnemy() < 4) {
			if (GenerateRnd(100) < 10 * (monster.intelligence + 7))
				RandomWalk(monster, Opposite(md));
		}
		if (monster.mode == MonsterMode::Stand) {
			if (LineClearMissile(monster.position.tile, monster.enemyPosition)) {
				MissileID missileType = monster.isVenomfletchGuard() ? MissileID::FireArrow : GetMissileType(monster.ai);
				if (monster.ai == MonsterAIID::AcidUnique)
					StartRangedSpecialAttack(monster, missileType, 0);
				else
					StartRangedAttack(monster, missileType, 0);
			} else {
				monster.checkStandAnimationIsLoaded(md);
			}
		}
		return;
	}

	if (monster.activeForTicks != 0) {
		Direction md = GetDirection(monster.position.tile, monster.position.last);
		RandomWalk(monster, md);
	}
}

void AiRangedAvoidance(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	Direction md = GetDirection(monster.position.tile, monster.position.last);
	if (IsAnyOf(monster.ai, MonsterAIID::Magma, MonsterAIID::Storm, MonsterAIID::BoneDemon, MonsterAIID::Psychorb, MonsterAIID::Necromorb) && monster.activeForTicks < UINT8_MAX)
		MonstCheckDoors(monster);
	int lessmissiles = (monster.ai == MonsterAIID::Acid) ? 1 : 0;
	int dam = (monster.ai == MonsterAIID::Diablo) ? 40 : 0;
	MissileID missileType = GetMissileType(monster.ai);
	int v = GenerateRnd(10000);
	unsigned distanceToEnemy = monster.distanceToEnemy();
	if (distanceToEnemy >= 2 && monster.activeForTicks == UINT8_MAX && dTransVal[monster.position.tile.x][monster.position.tile.y] == dTransVal[monster.enemyPosition.x][monster.enemyPosition.y]) {
		if (monster.goal == MonsterGoal::Move || (distanceToEnemy >= 3 && FlipCoin(4 << lessmissiles))) {
			if (monster.goal != MonsterGoal::Move) {
				monster.goalVar1 = 0;
				monster.goalVar2 = GenerateRnd(2);
			}
			monster.goal = MonsterGoal::Move;
			if (monster.goalVar1++ >= static_cast<int>(2 * distanceToEnemy) && DirOK(monster, md)) {
				monster.goal = MonsterGoal::Normal;
			} else if (v < (500 * (monster.intelligence + 1) >> lessmissiles)
			    && (LineClearMissile(monster.position.tile, monster.enemyPosition))) {
				StartRangedSpecialAttack(monster, missileType, dam);
			} else {
				RoundWalk(monster, md, &monster.goalVar2);
			}
		}
	} else {
		monster.goal = MonsterGoal::Normal;
	}
	if (monster.goal == MonsterGoal::Normal) {
		if (((distanceToEnemy >= 3 && v < ((500 * (monster.intelligence + 2)) >> lessmissiles))
		        || v < ((500 * (monster.intelligence + 1)) >> lessmissiles))
		    && LineClearMissile(monster.position.tile, monster.enemyPosition)) {
			StartRangedSpecialAttack(monster, missileType, dam);
		} else if (distanceToEnemy >= 2) {
			v = GenerateRnd(100);
			if (v < 1000 * (monster.intelligence + 5)
			    || (IsMonsterModeMove(static_cast<MonsterMode>(monster.var1))
			        && monster.var2 == 0
			        && v < 1000 * (monster.intelligence + 8))) {
				RandomWalk(monster, md);
			}
		} else if (v < 1000 * (monster.intelligence + 6)) {
			monster.direction = md;
			StartAttack(monster);
		}
	}
	if (monster.mode == MonsterMode::Stand) {
		AiDelay(monster, GenerateRnd(10) + 5);
	}
}

int RollDiabloFireBoneSpiritDamage()
{
	switch (sgGameInitInfo.nDifficulty) {
	case DIFF_NORMAL:
		return 24 + GenerateRnd(13); // 24..36
	case DIFF_NIGHTMARE:
		return 40 + GenerateRnd(19); // 40..58
	case DIFF_HELL:
		return 60 + GenerateRnd(25); // 60..84
	case DIFF_TORMENT:
		return 80 + GenerateRnd(31); // 80..110
	default:
		return 24 + GenerateRnd(13);
	}
}

int RollDiabloGuardianFireboltDamage()
{
	switch (sgGameInitInfo.nDifficulty) {
	case DIFF_NORMAL:
		return 14 + GenerateRnd(9); // 14..22
	case DIFF_NIGHTMARE:
		return 24 + GenerateRnd(13); // 24..36
	case DIFF_HELL:
		return 36 + GenerateRnd(17); // 36..52
	case DIFF_TORMENT:
		return 48 + GenerateRnd(21); // 48..68
	default:
		return 14 + GenerateRnd(9);
	}
}

void AiDiablo(Monster &monster)
{
	if (monster.boneSpiritCooldown > 0)
		monster.boneSpiritCooldown--;
	if (monster.guardianCooldown > 0)
		monster.guardianCooldown--;

	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	if (monster.activeForTicks == UINT8_MAX) {
		// Distance-based ranged prioritization for Fire Bone Spirit (never class-based).
		if (monster.boneSpiritCooldown == 0) {
			const Player *bestTarget = nullptr;
			int bestDist = -1;
			for (size_t i = 0; i < Players.size() && i < MAX_PLRS; i++) {
				const Player &player = Players[i];
				if (!player.plractive || player.plrlevel != currlevel || (player._pHitPoints >> 6) <= 0 || player._pInvincible) {
					continue;
				}
				const int dist = monster.position.tile.WalkingDistance(player.position.tile);
				if (dist < 4 || dist > 15) {
					continue;
				}
				if (!LineClearMissile(monster.position.tile, player.position.tile)) {
					continue;
				}
				if (dist > bestDist) {
					bestDist = dist;
					bestTarget = &player;
				}
			}

			if (bestTarget != nullptr) {
				const Direction targetDir = GetDirection(monster.position.tile, bestTarget->position.tile);
				const int fireDam = RollDiabloFireBoneSpiritDamage();
				Missile *spirit = AddMissile(
				    monster.position.tile,
				    bestTarget->position.tile,
				    targetDir,
				    MissileID::BoneSpirit,
				    TARGET_PLAYERS,
				    static_cast<int>(monster.getId()),
				    fireDam,
				    0);
				if (spirit != nullptr) {
					StartRangedAttack(monster, MissileID::Null, 0);
					if (monster.direction != targetDir) {
						NewMonsterAnim(monster, MonsterGraphic::Attack, targetDir, AnimationDistributionFlags::ProcessAnimationPending);
					}
					monster.boneSpiritCooldown = static_cast<uint16_t>(100 + GenerateRnd(40));
					return;
				}
			}
		}

		// Capped Monster Guardian casting (hard cap <= 2 active monster Guardians).
		if (monster.guardianCooldown == 0
		    && CountActiveMonsterGuardians() < 2
		    && LineClearMissile(monster.position.tile, monster.enemyPosition)) {
			const Point guardDst {
				(monster.position.tile.x + monster.enemyPosition.x * 2) / 3,
				(monster.position.tile.y + monster.enemyPosition.y * 2) / 3,
			};
			const Direction guardDir = GetDirection(monster.position.tile, monster.enemyPosition);
			const int boltDam = RollDiabloGuardianFireboltDamage();
			Missile *guardian = AddMissile(
			    monster.position.tile,
			    guardDst,
			    guardDir,
			    MissileID::Guardian,
			    TARGET_PLAYERS,
			    static_cast<int>(monster.getId()),
			    boltDam,
			    0);
			if (guardian != nullptr) {
				StartRangedAttack(monster, MissileID::Null, 0);
				monster.guardianCooldown = static_cast<uint16_t>(180 + GenerateRnd(60));
				return;
			}
		}
	}

	// Preserve Diablo's existing melee, movement, and DiabloApocalypse (dam = 40) cadence.
	AiRangedAvoidance(monster);
}

void ZombieAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand) {
		return;
	}

	if (!IsTileVisible(monster.position.tile)) {
		return;
	}

	if (GenerateRnd(100) < 2 * monster.intelligence + 10) {
		int dist = monster.enemyPosition.WalkingDistance(monster.position.tile);
		if (dist >= 2) {
			if (dist >= 2 * monster.intelligence + 4) {
				Direction md = monster.direction;
				if (GenerateRnd(100) < 2 * monster.intelligence + 20) {
					md = static_cast<Direction>(GenerateRnd(8));
				}
				Walk(monster, md);
			} else {
				RandomWalk(monster, GetMonsterDirection(monster));
			}
		} else {
			StartAttack(monster);
		}
	}

	monster.checkStandAnimationIsLoaded(monster.direction);
}

void OverlordAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	Direction md = GetMonsterDirection(monster);
	monster.direction = md;
	int v = GenerateRnd(100);
	if (monster.distanceToEnemy() >= 2) {
		if ((monster.var2 > 20 && v < 4 * monster.intelligence + 20)
		    || (IsMonsterModeMove(static_cast<MonsterMode>(monster.var1))
		        && monster.var2 == 0
		        && v < 4 * monster.intelligence + 70)) {
			RandomWalk(monster, md);
		}
	} else if (v < 4 * monster.intelligence + 15) {
		StartAttack(monster);
	} else if (v < 4 * monster.intelligence + 20) {
		StartSpecialAttack(monster);
	}

	monster.checkStandAnimationIsLoaded(md);
}

// --- Defiler's Lair (B6) isolated helpers ---

constexpr int kDefilerMinStairSpawnDistance = 21;
constexpr int kDefilerWakeProximityTiles = 17;

int FindClosestLivingPlayerForDefiler(Point from, int &outDist)
{
	int bestPlayer = -1;
	int bestDist = INT_MAX;
	for (size_t pnum = 0; pnum < Players.size() && pnum < MAX_PLRS; ++pnum) {
		const Player &player = Players[pnum];
		if (!player.plractive || !player.isOnActiveLevel() || player._pLvlChanging || (player._pHitPoints >> 6) <= 0) {
			continue;
		}
		const int dist = from.WalkingDistance(player.position.tile);
		if (dist < bestDist) {
			bestDist = dist;
			bestPlayer = static_cast<int>(pnum);
		}
	}
	outDist = bestDist;
	return bestPlayer;
}

void ApplyDefilerBossStats(Monster &monster)
{
	int spHp = 1000;
	uint16_t ac = 80;
	uint16_t minDmg = 28;
	uint16_t maxDmg = 45;

	switch (sgGameInitInfo.nDifficulty) {
	case DIFF_NORMAL:
		spHp = 1000;
		ac = 80;
		minDmg = 28;
		maxDmg = 45;
		break;
	case DIFF_NIGHTMARE:
		spHp = 3000;
		ac = 125;
		minDmg = 60;
		maxDmg = 92;
		break;
	case DIFF_HELL:
		spHp = 4200;
		ac = 155;
		minDmg = 120;
		maxDmg = 185;
		break;
	case DIFF_TORMENT:
		spHp = 5400;
		ac = 200;
		minDmg = 155;
		maxDmg = 240;
		break;
	}

	const int hp = gbIsMultiplayer ? (spHp * 2) : spHp;
	monster.maxHitPoints = hp << 6;
	monster.hitPoints = monster.maxHitPoints;
	monster.armorClass = ac;
	monster.minDamage = minDmg;
	monster.maxDamage = maxDmg;
	monster.minDamageSpecial = minDmg;
	monster.maxDamageSpecial = maxDmg;
	monster.resistance = RESIST_FIRE;
	monster.flags |= MFLAG_SEARCH;
	monster.defilerFirePuddleCooldown = 0;
	monster.guardianCooldown = 0;
	monster.defilerAwakened = false;
	monster.activeForTicks = 0;
}

std::optional<Point> GetDefilerSpawnPosition()
{
	Point stairsPos { -1, -1 };
	bool hasStairs = false;

	for (int i = 0; i < numtrigs; ++i) {
		if (trigs[i]._tmsg == WM_DIABTWARPUP) {
			stairsPos = trigs[i].position;
			hasStairs = true;
			break;
		}
	}
	if (!hasStairs) {
		for (int y = 16; y < 96 && !hasStairs; ++y) {
			for (int x = 16; x < 96; ++x) {
				if (dPiece[x][y] == 79) {
					stairsPos = { x, y };
					hasStairs = true;
					break;
				}
			}
		}
	}
	if (!hasStairs && InDungeonBounds(ViewPosition)) {
		stairsPos = ViewPosition;
		hasStairs = true;
	}

	const auto isFarFromStairs = [&](Point pt) {
		return !hasStairs || pt.WalkingDistance(stairsPos) >= kDefilerMinStairSpawnDistance;
	};
	const auto countOpenNeighbors = [](Point pt) {
		int open = 0;
		for (int x = pt.x - 3; x < pt.x + 3; ++x) {
			for (int y = pt.y - 3; y < pt.y + 3; ++y) {
				if (InDungeonBounds({ x, y }) && CanPlaceMonster({ x, y })) {
					++open;
				}
			}
		}
		return open;
	};

	for (int attempt = 0; attempt < 1000; ++attempt) {
		const Point candidate = Point { GenerateRnd(80), GenerateRnd(80) } + Displacement { 16, 16 };
		if (!CanPlaceMonster(candidate) || !isFarFromStairs(candidate)) {
			continue;
		}
		if (countOpenNeighbors(candidate) >= 9) {
			return candidate;
		}
	}

	std::optional<Point> bestOpenFar;
	int bestOpenDist = -1;
	std::optional<Point> bestAnyFar;
	int bestAnyFarDist = -1;
	std::optional<Point> bestFarthest;
	int bestFarthestDist = -1;

	for (int y = 16; y < 96; ++y) {
		for (int x = 16; x < 96; ++x) {
			const Point pt { x, y };
			if (!CanPlaceMonster(pt)) {
				continue;
			}
			const int dist = hasStairs ? pt.WalkingDistance(stairsPos) : 0;
			if (dist > bestFarthestDist) {
				bestFarthestDist = dist;
				bestFarthest = pt;
			}
			if (!isFarFromStairs(pt)) {
				continue;
			}
			if (dist > bestAnyFarDist) {
				bestAnyFarDist = dist;
				bestAnyFar = pt;
			}
			if (countOpenNeighbors(pt) >= 9 && dist > bestOpenDist) {
				bestOpenDist = dist;
				bestOpenFar = pt;
			}
		}
	}

	if (bestOpenFar)
		return bestOpenFar;
	if (bestAnyFar)
		return bestAnyFar;
	return bestFarthest;
}

bool RetargetDefilerToClosestLivingPlayer(Monster &monster)
{
	if ((monster.flags & MFLAG_BERSERK) != 0) {
		return false;
	}
	int dist = INT_MAX;
	const int pnum = FindClosestLivingPlayerForDefiler(monster.position.tile, dist);
	if (pnum < 0) {
		return false;
	}
	const Player &player = Players[static_cast<size_t>(pnum)];
	monster.flags &= ~(MFLAG_TARGETS_MONSTER | MFLAG_NO_ENEMY);
	monster.enemy = static_cast<uint8_t>(pnum);
	monster.enemyPosition = player.position.future;
	monster.position.last = player.position.future;
	return true;
}

void WakeDefiler(Monster &monster)
{
	monster.defilerAwakened = true;
	monster.activeForTicks = UINT8_MAX;
	RetargetDefilerToClosestLivingPlayer(monster);
}

void UpdateDefilerAwareness(Monster &monster)
{
	if ((monster.hitPoints >> 6) <= 0) {
		return;
	}

	if (!monster.defilerAwakened) {
		bool shouldWake = (monster.hitPoints < monster.maxHitPoints) || (monster.activeForTicks != 0);
		if (!shouldWake) {
			int closestDist = INT_MAX;
			if (FindClosestLivingPlayerForDefiler(monster.position.tile, closestDist) >= 0
			    && closestDist <= kDefilerWakeProximityTiles) {
				shouldWake = true;
			}
		}
		if (!shouldWake) {
			monster.activeForTicks = 0;
			return;
		}
		WakeDefiler(monster);
		return;
	}

	monster.activeForTicks = UINT8_MAX;
	RetargetDefilerToClosestLivingPlayer(monster);
}

int RollDefilerGuardianFireboltDamage()
{
	switch (sgGameInitInfo.nDifficulty) {
	case DIFF_NORMAL:
		return 12 + GenerateRnd(7); // 12..18
	case DIFF_NIGHTMARE:
		return 20 + GenerateRnd(11); // 20..30
	case DIFF_HELL:
		return 30 + GenerateRnd(15); // 30..44
	case DIFF_TORMENT:
		return 40 + GenerateRnd(19); // 40..58
	default:
		return 12 + GenerateRnd(7);
	}
}

void AiDefiler(Monster &monster)
{
	if (!monster.defilerAwakened || monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	RetargetDefilerToClosestLivingPlayer(monster);

	const Direction md = GetMonsterDirection(monster);
	monster.direction = md;
	const unsigned dist = monster.distanceToEnemy();
	const bool hasLine = LineClearMissile(monster.position.tile, monster.enemyPosition);

	// Fiery puddle pressure on BOTH melee (dist <= 1) and ranged (dist <= 12) before melee/Guardian.
	if (dist <= 12
	    && monster.defilerFirePuddleCooldown == 0
	    && (dist <= 1 || hasLine)) {
		Missile *fieryCast = nullptr;
		if (dist <= 1) {
			fieryCast = AddMissile(
			    monster.enemyPosition,
			    { 0, 0 },
			    md,
			    MissileID::AcidSplat,
			    TARGET_PLAYERS,
			    static_cast<int>(monster.getId()),
			    0,
			    0);
		} else {
			fieryCast = AddMissile(
			    monster.position.tile,
			    monster.enemyPosition,
			    md,
			    MissileID::Acid,
			    TARGET_PLAYERS,
			    static_cast<int>(monster.getId()),
			    0,
			    0);
		}
		if (fieryCast != nullptr) {
			fieryCast->isDefilerFirePuddle = true;
			StartRangedAttack(monster, MissileID::Null, 0);
			monster.defilerFirePuddleCooldown = static_cast<uint16_t>(75 + GenerateRnd(35));
			return;
		}
	}

	// Aggressive melee when adjacent.
	if (dist <= 1) {
		StartAttack(monster);
		return;
	}

	// Anti-ranged Guardian casting (reuses PR #24 CountActiveMonsterGuardiansExcluding hard cap <= 2).
	if (dist >= 3
	    && monster.guardianCooldown == 0
	    && CountActiveMonsterGuardians() < 2
	    && hasLine) {
		const Point guardDst {
			(monster.position.tile.x + monster.enemyPosition.x * 2) / 3,
			(monster.position.tile.y + monster.enemyPosition.y * 2) / 3,
		};
		const int boltDam = RollDefilerGuardianFireboltDamage();
		Missile *guardian = AddMissile(
		    monster.position.tile,
		    guardDst,
		    md,
		    MissileID::Guardian,
		    TARGET_PLAYERS,
		    static_cast<int>(monster.getId()),
		    boltDam,
		    0);
		if (guardian != nullptr) {
			StartRangedAttack(monster, MissileID::Null, 0);
			monster.guardianCooldown = static_cast<uint16_t>(180 + GenerateRnd(60));
			return;
		}
	}

	// Relentless pursuit around walls/corners without LOS aggro drop.
	if (!hasLine) {
		MonstCheckDoors(monster);
		if (AiPlanWalk(monster)) {
			return;
		}
	}
	if (RandomWalk(monster, md)) {
		return;
	}
	if (AiPlanWalk(monster)) {
		return;
	}

	monster.checkStandAnimationIsLoaded(md);
}

// --- End Defiler's Lair (B6) isolated helpers ---

void SkeletonAi(Monster &monster)
{
	if (monster.uniqueType == UniqueMonsterType::Defiler) {
		AiDefiler(monster);
		return;
	}

	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	Direction md = GetDirection(monster.position.tile, monster.position.last);
	monster.direction = md;
	if (monster.distanceToEnemy() >= 2) {
		if (static_cast<MonsterMode>(monster.var1) == MonsterMode::Delay || (GenerateRnd(100) >= 35 - 4 * monster.intelligence)) {
			RandomWalk(monster, md);
		} else {
			AiDelay(monster, 15 - 2 * monster.intelligence + GenerateRnd(10));
		}
	} else {
		if (static_cast<MonsterMode>(monster.var1) == MonsterMode::Delay || (GenerateRnd(100) < 2 * monster.intelligence + 20)) {
			StartAttack(monster);
		} else {
			AiDelay(monster, 2 * (5 - monster.intelligence) + GenerateRnd(10));
		}
	}

	monster.checkStandAnimationIsLoaded(md);
}

void SkeletonBowAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	Direction md = GetMonsterDirection(monster);
	monster.direction = md;
	int v = GenerateRnd(100);

	bool walking = false;

	if (monster.distanceToEnemy() < 4) {
		if ((monster.var2 > 20 && v < 2 * monster.intelligence + 13)
		    || (IsMonsterModeMove(static_cast<MonsterMode>(monster.var1))
		        && monster.var2 == 0
		        && v < 2 * monster.intelligence + 63)) {
			walking = Walk(monster, Opposite(md));
		}
	}

	if (!walking) {
		if (GenerateRnd(100) < 2 * monster.intelligence + 3) {
			if (LineClearMissile(monster.position.tile, monster.enemyPosition))
				StartRangedAttack(monster, MissileID::Arrow, 4);
		}
	}

	monster.checkStandAnimationIsLoaded(md);
}

std::optional<Point> ScavengerFindCorpse(const Monster &scavenger)
{
	bool reverseSearch = FlipCoin();
	int first = reverseSearch ? 4 : -4;
	int last = reverseSearch ? -4 : 4;
	int increment = reverseSearch ? -1 : 1;

	for (int y = first; y <= last; y += increment) {
		for (int x = first; x <= last; x += increment) {
			Point position = scavenger.position.tile + Displacement { x, y };
			if (!InDungeonBounds(position))
				continue;
			if (dCorpse[position.x][position.y] == 0)
				continue;
			if (!IsLineNotSolid(scavenger.position.tile, position))
				continue;
			return position;
		}
	}
	return {};
}

void ScavengerAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand)
		return;
	if (monster.hitPoints < (monster.maxHitPoints / 2) && monster.goal != MonsterGoal::Healing) {
		if (monster.leaderRelation != LeaderRelation::None) {
			ShrinkLeaderPacksize(monster);
			monster.leaderRelation = LeaderRelation::None;
		}
		monster.goal = MonsterGoal::Healing;
		monster.goalVar3 = 10;
	}
	if (monster.goal == MonsterGoal::Healing && monster.goalVar3 != 0) {
		monster.goalVar3--;
		if (dCorpse[monster.position.tile.x][monster.position.tile.y] != 0) {
			StartEating(monster);
			if (gbIsHellfire) {
				int mMaxHP = monster.maxHitPoints;
				monster.hitPoints += mMaxHP / 8;
				if (monster.hitPoints > monster.maxHitPoints)
					monster.hitPoints = monster.maxHitPoints;
				if (monster.goalVar3 <= 0 || monster.hitPoints == monster.maxHitPoints)
					dCorpse[monster.position.tile.x][monster.position.tile.y] = 0;
			} else {
				monster.hitPoints += 64;
			}
			int targetHealth = monster.maxHitPoints;
			if (!gbIsHellfire)
				targetHealth = (monster.maxHitPoints / 2) + (monster.maxHitPoints / 4);
			if (monster.hitPoints >= targetHealth) {
				monster.goal = MonsterGoal::Normal;
				monster.goalVar1 = 0;
				monster.goalVar2 = 0;
			}
		} else {
			if (monster.goalVar1 == 0) {
				std::optional<Point> position = ScavengerFindCorpse(monster);
				if (position) {
					monster.goalVar1 = position->x + 1;
					monster.goalVar2 = position->y + 1;
				}
			}
			if (monster.goalVar1 != 0) {
				int x = monster.goalVar1 - 1;
				int y = monster.goalVar2 - 1;
				monster.direction = GetDirection(monster.position.tile, { x, y });
				RandomWalk(monster, monster.direction);
			}
		}
	}

	if (monster.mode == MonsterMode::Stand)
		SkeletonAi(monster);
}

void RhinoAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	Direction md = GetDirection(monster.position.tile, monster.position.last);
	if (monster.activeForTicks < UINT8_MAX)
		MonstCheckDoors(monster);
	int v = GenerateRnd(100);
	unsigned distanceToEnemy = monster.distanceToEnemy();
	if (distanceToEnemy >= 2) {
		if (monster.goal == MonsterGoal::Move || (distanceToEnemy >= 5 && !FlipCoin(4))) {
			if (monster.goal != MonsterGoal::Move) {
				monster.goalVar1 = 0;
				monster.goalVar2 = GenerateRnd(2);
			}
			monster.goal = MonsterGoal::Move;
			if (monster.goalVar1++ >= static_cast<int>(2 * distanceToEnemy) || dTransVal[monster.position.tile.x][monster.position.tile.y] != dTransVal[monster.enemyPosition.x][monster.enemyPosition.y]) {
				monster.goal = MonsterGoal::Normal;
			} else if (!RoundWalk(monster, md, &monster.goalVar2)) {
				AiDelay(monster, GenerateRnd(10) + 10);
			}
		}
	} else {
		monster.goal = MonsterGoal::Normal;
	}
	if (monster.goal == MonsterGoal::Normal) {
		if (distanceToEnemy >= 5
		    && v < 2 * monster.intelligence + 43
		    && LineClear([&monster](Point position) { return IsTileAvailable(monster, position); }, monster.position.tile, monster.enemyPosition)) {
			size_t monsterId = monster.getId();
			if (AddMissile(monster.position.tile, monster.enemyPosition, md, MissileID::Rhino, TARGET_PLAYERS, monsterId, 0, 0) != nullptr) {
				if (monster.data().hasSpecialSound)
					PlayEffect(monster, MonsterSound::Special);
				dMonster[monster.position.tile.x][monster.position.tile.y] = -(monsterId + 1);
				monster.mode = MonsterMode::Charge;
			}
		} else {
			if (distanceToEnemy >= 2) {
				v = GenerateRnd(100);
				if (v >= 2 * monster.intelligence + 33
				    && (IsNoneOf(static_cast<MonsterMode>(monster.var1), MonsterMode::MoveNorthwards, MonsterMode::MoveSouthwards, MonsterMode::MoveSideways)
				        || monster.var2 != 0
				        || v >= 2 * monster.intelligence + 83)) {
					AiDelay(monster, GenerateRnd(10) + 10);
				} else {
					RandomWalk(monster, md);
				}
			} else if (v < 2 * monster.intelligence + 28) {
				monster.direction = md;
				StartAttack(monster);
			}
		}
	}

	monster.checkStandAnimationIsLoaded(monster.direction);
}

void FallenAi(Monster &monster)
{
	if (monster.goal == MonsterGoal::Attack) {
		if (monster.goalVar1 != 0)
			monster.goalVar1--;
		else
			monster.goal = MonsterGoal::Normal;
	}
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	if (monster.goal == MonsterGoal::Retreat) {
		if (monster.goalVar1-- == 0) {
			monster.goal = MonsterGoal::Normal;
			M_StartStand(monster, Opposite(static_cast<Direction>(monster.goalVar2)));
		}
	}

	if (monster.animInfo.isLastFrame()) {
		if (!FlipCoin(4)) {
			return;
		}
		StartSpecialStand(monster, monster.direction);
		if (monster.maxHitPoints - (2 * monster.intelligence + 2) >= monster.hitPoints)
			monster.hitPoints += 2 * monster.intelligence + 2;
		else
			monster.hitPoints = monster.maxHitPoints;
		int rad = 2 * monster.intelligence + 4;
		for (int y = -rad; y <= rad; y++) {
			for (int x = -rad; x <= rad; x++) {
				int xpos = monster.position.tile.x + x;
				int ypos = monster.position.tile.y + y;
				if (InDungeonBounds({ xpos, ypos })) {
					int m = dMonster[xpos][ypos];
					if (m <= 0)
						continue;

					auto &otherMonster = Monsters[m - 1];
					if (otherMonster.ai != MonsterAIID::Fallen)
						continue;

					otherMonster.goal = MonsterGoal::Attack;
					otherMonster.goalVar1 = 30 * monster.intelligence + 105;
				}
			}
		}
	} else if (monster.goal == MonsterGoal::Retreat) {
		monster.direction = static_cast<Direction>(monster.goalVar2);
		RandomWalk(monster, monster.direction);
	} else if (monster.goal == MonsterGoal::Attack) {
		if (monster.distanceToEnemy() < 2)
			StartAttack(monster);
		else
			RandomWalk(monster, GetMonsterDirection(monster));
	} else
		SkeletonAi(monster);
}

void LeoricAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	Direction md = GetDirection(monster.position.tile, monster.position.last);
	if (monster.activeForTicks < UINT8_MAX)
		MonstCheckDoors(monster);
	int v = GenerateRnd(100);
	unsigned distanceToEnemy = monster.distanceToEnemy();
	if (monster.uniqueType == UniqueMonsterType::ArchWardenKellas && monster.maxHitPoints > 0) {
		constexpr uint16_t kKellasWave70Mask = 1U << 0;
		constexpr uint16_t kKellasWave35Mask = 1U << 1;
		constexpr uint16_t kKellasMaxSummons = 6U;
		uint16_t waveMask = monster.acidWallCooldown & 0xFFU;
		uint16_t summonedTotal = static_cast<uint16_t>(monster.acidWallCooldown >> 8);
		const int64_t hp = monster.hitPoints;
		const int64_t maxHp = monster.maxHitPoints;
		const bool triggerWave70 = (waveMask & kKellasWave70Mask) == 0 && hp * 10 <= maxHp * 7;
		const bool triggerWave35 = (waveMask & kKellasWave35Mask) == 0 && hp * 20 <= maxHp * 7;
		if ((triggerWave70 || triggerWave35) && summonedTotal < kKellasMaxSummons) {
			if (triggerWave70)
				waveMask |= kKellasWave70Mask;
			else
				waveMask |= kKellasWave35Mask;
			const size_t templarType = GetMonsterTypeIndex(MT_UDEDBLRG);
			const int want = 2 + GenerateRnd(2);
			int spawned = 0;
			if (templarType < LevelMonsterTypeCount) {
				const ReliquarySanctumAnchor &anchor = GetReliquarySanctumAnchor();
				for (int radius = 1; radius <= 5 && spawned < want && summonedTotal < kKellasMaxSummons && ActiveMonsterCount < MaxMonsters; ++radius) {
					for (int dy = -radius; dy <= radius && spawned < want && summonedTotal < kKellasMaxSummons && ActiveMonsterCount < MaxMonsters; ++dy) {
						for (int dx = -radius; dx <= radius && spawned < want && summonedTotal < kKellasMaxSummons && ActiveMonsterCount < MaxMonsters; ++dx) {
							if (std::max(std::abs(dx), std::abs(dy)) != radius)
								continue;
							const Point cand = monster.position.tile + Displacement { dx, dy };
							if (!InDungeonBounds(cand) || IsTileSolid(cand) || IsTileOccupied(cand))
								continue;
							if (dMonster[cand.x][cand.y] != 0 || dPlayer[cand.x][cand.y] != 0 || dObject[cand.x][cand.y] != 0)
								continue;
							if (IsReliquaryAstralPitOrHavenTile(cand))
								continue;
							if (anchor.valid && (cand.x < anchor.boundsMin.x || cand.x > anchor.boundsMax.x || cand.y < anchor.boundsMin.y || cand.y > anchor.boundsMax.y))
								continue;
							const Direction gdir = GetDirection(cand, monster.enemyPosition);
							if (Monster *guard = AddMonster(cand, gdir, templarType, true); guard != nullptr) {
								guard->activeForTicks = UINT8_MAX;
								guard->enemy = monster.enemy;
								guard->enemyPosition = monster.enemyPosition;
								guard->position.last = monster.enemyPosition;
								spawned++;
								summonedTotal++;
							}
						}
					}
				}
			}
			monster.acidWallCooldown = static_cast<uint16_t>((summonedTotal << 8) | waveMask);
			if (spawned > 0) {
				StartSpecialStand(monster, md);
				monster.checkStandAnimationIsLoaded(md);
				return;
			}
		}

		// Phase-2 Chain Lightning (<= 50% HP, ~6-7s cooldown at 20 Hz).
		if (hp * 2 <= maxHp && monster.acidNovaCooldown == 0 && distanceToEnemy >= 2 && distanceToEnemy <= 9
		    && LineClearMissile(monster.position.tile, monster.enemyPosition)) {
			const Direction castDir = GetDirection(monster.position.tile, monster.enemyPosition);
			const int clDam = static_cast<int>(monster.minDamage) + GenerateRnd(std::max<int>(1, static_cast<int>(monster.maxDamage - monster.minDamage) + 1));
			if (AddMissile(monster.position.tile, monster.enemyPosition, castDir, MissileID::ChainLightning, TARGET_PLAYERS, static_cast<int>(monster.getId()), clDam, 4) != nullptr) {
				StartSpecialStand(monster, castDir);
				monster.acidNovaCooldown = static_cast<uint16_t>(120 + GenerateRnd(21));
				monster.checkStandAnimationIsLoaded(castDir);
				return;
			}
		}

		// Bone Spirit anti-kite ranged cast (~4-5s cooldown at 20 Hz).
		if (monster.boneSpiritCooldown == 0 && distanceToEnemy >= 3 && distanceToEnemy <= 10
		    && LineClearMissile(monster.position.tile, monster.enemyPosition)) {
			const Direction castDir = GetDirection(monster.position.tile, monster.enemyPosition);
			const int bsDam = static_cast<int>(monster.minDamage) + GenerateRnd(std::max<int>(1, static_cast<int>(monster.maxDamage - monster.minDamage) + 1));
			if (AddMissile(monster.position.tile, monster.enemyPosition, castDir, MissileID::BoneSpirit, TARGET_PLAYERS, static_cast<int>(monster.getId()), bsDam, 0) != nullptr) {
				StartSpecialStand(monster, castDir);
				monster.boneSpiritCooldown = static_cast<uint16_t>(80 + GenerateRnd(21));
				monster.checkStandAnimationIsLoaded(castDir);
				return;
			}
		}
	}
	if (distanceToEnemy >= 2 && monster.activeForTicks == UINT8_MAX && dTransVal[monster.position.tile.x][monster.position.tile.y] == dTransVal[monster.enemyPosition.x][monster.enemyPosition.y]) {
		if (monster.goal == MonsterGoal::Move || (distanceToEnemy >= 3 && FlipCoin(4))) {
			if (monster.goal != MonsterGoal::Move) {
				monster.goalVar1 = 0;
				monster.goalVar2 = GenerateRnd(2);
			}
			monster.goal = MonsterGoal::Move;
			if ((monster.goalVar1++ >= static_cast<int>(2 * distanceToEnemy) && DirOK(monster, md)) || dTransVal[monster.position.tile.x][monster.position.tile.y] != dTransVal[monster.enemyPosition.x][monster.enemyPosition.y]) {
				monster.goal = MonsterGoal::Normal;
			} else if (!RoundWalk(monster, md, &monster.goalVar2)) {
				AiDelay(monster, GenerateRnd(10) + 10);
			}
		}
	} else {
		monster.goal = MonsterGoal::Normal;
	}
	if (monster.goal == MonsterGoal::Normal) {
		if (!gbIsMultiplayer
		    && monster.uniqueType != UniqueMonsterType::ArchWardenKellas
		    && ((distanceToEnemy >= 3 && v < 4 * monster.intelligence + 35) || v < 6)
		    && LineClearMissile(monster.position.tile, monster.enemyPosition)) {
			Point newPosition = monster.position.tile + md;
			if (IsTileAvailable(monster, newPosition) && ActiveMonsterCount < MaxMonsters) {
				SpawnSkeleton(newPosition, md);
				StartSpecialStand(monster, md);
			}
		} else {
			if (distanceToEnemy >= 2) {
				v = GenerateRnd(100);
				if (v >= monster.intelligence + 25
				    && (IsNoneOf(static_cast<MonsterMode>(monster.var1), MonsterMode::MoveNorthwards, MonsterMode::MoveSouthwards, MonsterMode::MoveSideways) || monster.var2 != 0 || (v >= monster.intelligence + 75))) {
					AiDelay(monster, GenerateRnd(10) + 10);
				} else {
					RandomWalk(monster, md);
				}
			} else if (v < monster.intelligence + 20) {
				monster.direction = md;
				StartAttack(monster);
			}
		}
	}

	monster.checkStandAnimationIsLoaded(md);
}

void BatAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	Direction md = GetDirection(monster.position.tile, monster.position.last);
	monster.direction = md;
	int v = GenerateRnd(100);
	if (monster.goal == MonsterGoal::Retreat) {
		if (monster.goalVar1 == 0) {
			RandomWalk(monster, Opposite(md));
			monster.goalVar1++;
		} else {
			RandomWalk(monster, PickRandomlyAmong({ Right(md), Left(md) }));
			monster.goal = MonsterGoal::Normal;
		}
		return;
	}

	unsigned distanceToEnemy = monster.distanceToEnemy();
	if (monster.type().type == MT_GLOOM
	    && distanceToEnemy >= 5
	    && v < 4 * monster.intelligence + 33
	    && LineClear([&monster](Point position) { return IsTileAvailable(monster, position); }, monster.position.tile, monster.enemyPosition)) {
		size_t monsterId = monster.getId();
		if (AddMissile(monster.position.tile, monster.enemyPosition, md, MissileID::Rhino, TARGET_PLAYERS, monsterId, 0, 0) != nullptr) {
			dMonster[monster.position.tile.x][monster.position.tile.y] = -(monsterId + 1);
			monster.mode = MonsterMode::Charge;
		}
	} else if (distanceToEnemy >= 2) {
		if ((monster.var2 > 20 && v < monster.intelligence + 13)
		    || (IsMonsterModeMove(static_cast<MonsterMode>(monster.var1))
		        && monster.var2 == 0
		        && v < monster.intelligence + 63)) {
			RandomWalk(monster, md);
		}
	} else if (v < 4 * monster.intelligence + 8) {
		StartAttack(monster);
		monster.goal = MonsterGoal::Retreat;
		monster.goalVar1 = 0;
		if (monster.type().type == MT_FAMILIAR) {
			AddMissile(monster.enemyPosition, { monster.enemyPosition.x + 1, 0 }, Direction::South, MissileID::Lightning, TARGET_PLAYERS, monster.getId(), GenerateRnd(10) + 1, 0);
		}
	}

	monster.checkStandAnimationIsLoaded(md);
}

void GargoyleAi(Monster &monster)
{
	Direction md = GetMonsterDirection(monster);
	unsigned distanceToEnemy = monster.distanceToEnemy();
	if (monster.activeForTicks != 0 && (monster.flags & MFLAG_ALLOW_SPECIAL) != 0) {
		UpdateEnemy(monster);
		if (distanceToEnemy < monster.intelligence + 2u) {
			monster.flags &= ~MFLAG_ALLOW_SPECIAL;
		}
		return;
	}

	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	if (monster.hitPoints < (monster.maxHitPoints / 2))
		monster.goal = MonsterGoal::Retreat;
	if (monster.goal == MonsterGoal::Retreat) {
		if (distanceToEnemy >= monster.intelligence + 2u) {
			monster.goal = MonsterGoal::Normal;
			StartHeal(monster);
		} else if (!RandomWalk(monster, Opposite(md))) {
			monster.goal = MonsterGoal::Normal;
		}
	}
	AiAvoidance(monster);
}

void ButcherAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	Direction md = GetDirection(monster.position.tile, monster.position.last);
	monster.direction = md;

	if (monster.distanceToEnemy() >= 2)
		RandomWalk(monster, md);
	else
		StartAttack(monster);

	monster.checkStandAnimationIsLoaded(md);
}

void SneakAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand) {
		return;
	}
	if (dLight[monster.position.tile.x][monster.position.tile.y] == LightsMax) {
		return;
	}

	unsigned dist = 5 - monster.intelligence;
	unsigned distanceToEnemy = monster.distanceToEnemy();
	if (static_cast<MonsterMode>(monster.var1) == MonsterMode::HitRecovery) {
		monster.goal = MonsterGoal::Retreat;
		monster.goalVar1 = 0;
	} else if (distanceToEnemy >= dist + 3 || monster.goalVar1 > 8) {
		monster.goal = MonsterGoal::Normal;
		monster.goalVar1 = 0;
	}
	Direction md = GetMonsterDirection(monster);
	if (monster.goal == MonsterGoal::Retreat && (monster.flags & MFLAG_NO_ENEMY) == 0) {
		if ((monster.flags & MFLAG_TARGETS_MONSTER) != 0)
			md = GetDirection(monster.position.tile, Monsters[monster.enemy].position.tile);
		else
			md = GetDirection(monster.position.tile, Players[monster.enemy].position.last);
		md = Opposite(md);
		if (monster.type().type == MT_UNSEEN) {
			md = PickRandomlyAmong({ Right(md), Left(md) });
		}
	}
	monster.direction = md;
	int v = GenerateRnd(100);
	if (distanceToEnemy < dist && (monster.flags & MFLAG_HIDDEN) != 0) {
		StartFadein(monster, md, false);
	} else {
		if ((distanceToEnemy >= dist + 1) && (monster.flags & MFLAG_HIDDEN) == 0) {
			StartFadeout(monster, md, true);
		} else {
			if (monster.goal == MonsterGoal::Retreat
			    || (distanceToEnemy >= 2
			        && ((monster.var2 > 20 && v < 4 * monster.intelligence + 14)
			            || (IsMonsterModeMove(static_cast<MonsterMode>(monster.var1))
			                && monster.var2 == 0 && v < 4 * monster.intelligence + 64)))) {
				monster.goalVar1++;
				RandomWalk(monster, md);
			}
		}
	}
	if (monster.mode == MonsterMode::Stand) {
		if (distanceToEnemy >= 2 || v >= 4 * monster.intelligence + 10)
			monster.changeAnimationData(MonsterGraphic::Stand);
		else
			StartAttack(monster);
	}
}

void GharbadAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand) {
		return;
	}

	Direction md = GetMonsterDirection(monster);

	if (monster.talkMsg >= TEXT_GARBUD1
	    && monster.talkMsg <= TEXT_GARBUD3
	    && !IsTileVisible(monster.position.tile)
	    && monster.goal == MonsterGoal::Talking) {
		monster.goal = MonsterGoal::Inquiring;
		switch (monster.talkMsg) {
		case TEXT_GARBUD1:
			monster.talkMsg = TEXT_GARBUD2;
			Quests[Q_GARBUD]._qvar1 = QS_GHARBAD_FIRST_ITEM_READY;
			NetSendCmdQuest(true, Quests[Q_GARBUD]);
			break;
		case TEXT_GARBUD2:
			monster.talkMsg = TEXT_GARBUD3;
			Quests[Q_GARBUD]._qvar1 = QS_GHARBAD_SECOND_ITEM_NEARLY_DONE;
			NetSendCmdQuest(true, Quests[Q_GARBUD]);
			break;
		case TEXT_GARBUD3:
			monster.talkMsg = TEXT_GARBUD4;
			Quests[Q_GARBUD]._qvar1 = QS_GHARBAD_SECOND_ITEM_READY;
			NetSendCmdQuest(true, Quests[Q_GARBUD]);
			break;
		default:
			break;
		}
	}

	if (IsTileVisible(monster.position.tile)) {
		if (monster.talkMsg == TEXT_GARBUD4) {
			if (!effect_is_playing(USFX_GARBUD4) && monster.goal == MonsterGoal::Talking) {
				monster.goal = MonsterGoal::Normal;
				monster.activeForTicks = UINT8_MAX;
				monster.talkMsg = TEXT_NONE;
				Quests[Q_GARBUD]._qvar1 = QS_GHARBAD_ATTACKING;
				NetSendCmdQuest(true, Quests[Q_GARBUD]);
			}
		}
	}

	if (IsAnyOf(monster.goal, MonsterGoal::Normal, MonsterGoal::Move))
		AiAvoidance(monster);

	monster.checkStandAnimationIsLoaded(md);
}

void SnotSpilAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand) {
		return;
	}

	Direction md = GetMonsterDirection(monster);

	if (monster.talkMsg == TEXT_BANNER10 && !IsTileVisible(monster.position.tile) && monster.goal == MonsterGoal::Talking) {
		monster.talkMsg = TEXT_BANNER11;
		monster.goal = MonsterGoal::Inquiring;
	}

	if (monster.talkMsg == TEXT_BANNER11 && Quests[Q_LTBANNER]._qvar1 == 3) {
		monster.talkMsg = TEXT_NONE;
		monster.goal = MonsterGoal::Normal;
	}

	if (IsTileVisible(monster.position.tile)) {
		if (monster.talkMsg == TEXT_BANNER12) {
			if (!effect_is_playing(USFX_SNOT3) && monster.goal == MonsterGoal::Talking) {
				ObjChangeMap(SetPiece.position.x, SetPiece.position.y, SetPiece.position.x + SetPiece.size.width + 1, SetPiece.position.y + SetPiece.size.height + 1);
				Quests[Q_LTBANNER]._qvar1 = 3;
				NetSendCmdQuest(true, Quests[Q_LTBANNER]);
				RedoPlayerVision();
				monster.activeForTicks = UINT8_MAX;
				monster.talkMsg = TEXT_NONE;
				monster.goal = MonsterGoal::Normal;
			}
		}
		if (Quests[Q_LTBANNER]._qvar1 == 3) {
			if (IsAnyOf(monster.goal, MonsterGoal::Normal, MonsterGoal::Attack))
				FallenAi(monster);
		}
	}

	monster.checkStandAnimationIsLoaded(md);
}

void SnakeAi(Monster &monster)
{
	int8_t pattern[6] = { 1, 1, 0, -1, -1, 0 };
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0)
		return;
	Direction md = GetDirection(monster.position.tile, monster.position.last);
	monster.direction = md;
	unsigned distanceToEnemy = monster.distanceToEnemy();
	if (distanceToEnemy >= 2) {
		if (distanceToEnemy < 3 && LineClear([&monster](Point position) { return IsTileAvailable(monster, position); }, monster.position.tile, monster.enemyPosition) && static_cast<MonsterMode>(monster.var1) != MonsterMode::Charge) {
			size_t monsterId = monster.getId();
			if (AddMissile(monster.position.tile, monster.enemyPosition, md, MissileID::Rhino, TARGET_PLAYERS, monsterId, 0, 0) != nullptr) {
				PlayEffect(monster, MonsterSound::Attack);
				dMonster[monster.position.tile.x][monster.position.tile.y] = -(monsterId + 1);
				monster.mode = MonsterMode::Charge;
			}
		} else if (static_cast<MonsterMode>(monster.var1) == MonsterMode::Delay || GenerateRnd(100) >= 35 - 2 * monster.intelligence) {
			if (pattern[monster.goalVar1] == -1)
				md = Left(md);
			else if (pattern[monster.goalVar1] == 1)
				md = Right(md);

			monster.goalVar1++;
			if (monster.goalVar1 > 5)
				monster.goalVar1 = 0;

			Direction targetDirection = static_cast<Direction>(monster.goalVar2);
			if (md != targetDirection) {
				int drift = static_cast<int>(md) - monster.goalVar2;
				if (drift < 0)
					drift += 8;

				if (drift < 4)
					md = Right(targetDirection);
				else if (drift > 4)
					md = Left(targetDirection);
				monster.goalVar2 = static_cast<int>(md);
			}

			if (!Walk(monster, md))
				RandomWalk2(monster, monster.direction);
		} else {
			AiDelay(monster, 15 - monster.intelligence + GenerateRnd(10));
		}
	} else {
		if (IsAnyOf(static_cast<MonsterMode>(monster.var1), MonsterMode::Delay, MonsterMode::Charge)
		    || (GenerateRnd(100) < monster.intelligence + 20)) {
			StartAttack(monster);
		} else
			AiDelay(monster, 10 - monster.intelligence + GenerateRnd(10));
	}

	monster.checkStandAnimationIsLoaded(monster.direction);
}

void CounselorAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}
	Direction md = GetDirection(monster.position.tile, monster.position.last);
	if (monster.activeForTicks < UINT8_MAX)
		MonstCheckDoors(monster);
	int v = GenerateRnd(100);
	unsigned distanceToEnemy = monster.distanceToEnemy();
	if (monster.goal == MonsterGoal::Retreat) {
		if (monster.goalVar1++ <= 3)
			RandomWalk(monster, Opposite(md));
		else {
			monster.goal = MonsterGoal::Normal;
			StartFadein(monster, md, true);
		}
	} else if (monster.goal == MonsterGoal::Move) {
		if (distanceToEnemy >= 2 && monster.activeForTicks == UINT8_MAX && dTransVal[monster.position.tile.x][monster.position.tile.y] == dTransVal[monster.enemyPosition.x][monster.enemyPosition.y]) {
			if (monster.goalVar1++ < static_cast<int>(2 * distanceToEnemy) || !DirOK(monster, md)) {
				RoundWalk(monster, md, &monster.goalVar2);
			} else {
				monster.goal = MonsterGoal::Normal;
				StartFadein(monster, md, true);
			}
		} else {
			monster.goal = MonsterGoal::Normal;
			StartFadein(monster, md, true);
		}
	} else if (monster.goal == MonsterGoal::Normal) {
		if (distanceToEnemy >= 2) {
			if (v < 5 * (monster.intelligence + 10) && LineClearMissile(monster.position.tile, monster.enemyPosition)) {
				constexpr MissileID MissileTypes[4] = { MissileID::Firebolt, MissileID::ChargedBolt, MissileID::LightningControl, MissileID::Fireball };
				MissileID missileType = MissileTypes[monster.intelligence];
				if (IsAnyOf(monster.ai, MonsterAIID::Psychorb, MonsterAIID::Necromorb, MonsterAIID::Lich, MonsterAIID::ArchLich))
					missileType = GetMissileType(monster.ai);
				StartRangedAttack(monster, missileType, monster.minDamage + GenerateRnd(monster.maxDamage - monster.minDamage + 1));
			} else if (GenerateRnd(100) < 30) {
				monster.goal = MonsterGoal::Move;
				monster.goalVar1 = 0;
				StartFadeout(monster, md, false);
			} else
				AiDelay(monster, GenerateRnd(10) + 2 * (5 - monster.intelligence));
		} else {
			monster.direction = md;
			if (monster.hitPoints < (monster.maxHitPoints / 2)) {
				monster.goal = MonsterGoal::Retreat;
				monster.goalVar1 = 0;
				StartFadeout(monster, md, false);
			} else if (static_cast<MonsterMode>(monster.var1) == MonsterMode::Delay
			    || GenerateRnd(100) < 2 * monster.intelligence + 20) {
				StartRangedAttack(monster, MissileID::Null, 0);
				size_t monsterId = monster.getId();
				AddMissile(monster.position.tile, { 0, 0 }, monster.direction, MissileID::FlashBottom, TARGET_PLAYERS, monsterId, 4, 0);
				AddMissile(monster.position.tile, { 0, 0 }, monster.direction, MissileID::FlashTop, TARGET_PLAYERS, monsterId, 4, 0);
			} else
				AiDelay(monster, GenerateRnd(10) + 2 * (5 - monster.intelligence));
		}
	}
	if (monster.mode == MonsterMode::Stand) {
		AiDelay(monster, GenerateRnd(10) + 5);
	}
}

void ZharAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand) {
		return;
	}

	Direction md = GetMonsterDirection(monster);
	if (monster.talkMsg == TEXT_ZHAR1 && !IsTileVisible(monster.position.tile) && monster.goal == MonsterGoal::Talking) {
		monster.talkMsg = TEXT_ZHAR2;
		monster.goal = MonsterGoal::Inquiring;
		Quests[Q_ZHAR]._qvar1 = QS_ZHAR_ANGRY;
		NetSendCmdQuest(true, Quests[Q_ZHAR]);
	}

	if (IsTileVisible(monster.position.tile)) {
		if (monster.talkMsg == TEXT_ZHAR2) {
			if (!effect_is_playing(USFX_ZHAR2) && monster.goal == MonsterGoal::Talking) {
				monster.activeForTicks = UINT8_MAX;
				monster.talkMsg = TEXT_NONE;
				monster.goal = MonsterGoal::Normal;
				Quests[Q_ZHAR]._qvar1 = QS_ZHAR_ATTACKING;
				NetSendCmdQuest(true, Quests[Q_ZHAR]);
			}
		}
	}

	if (IsAnyOf(monster.goal, MonsterGoal::Normal, MonsterGoal::Retreat, MonsterGoal::Move))
		CounselorAi(monster);

	monster.checkStandAnimationIsLoaded(md);
}

void MegaAi(Monster &monster)
{
	if (monster.isObsidianBalrogGuard() && currlevel == 24 && !setlevel) {
		const Monster *andariel = FindLivingAndarielOnCrypt4();
		bool hasTier1Threat = false;
		const bool hasTarget = ApplyMalakorBodyguardTarget(monster, andariel, hasTier1Threat);
		if (andariel != nullptr && !hasTier1Threat && hasTarget && monster.mode == MonsterMode::Stand && monster.activeForTicks != 0) {
			const Point andPos = andariel->position.tile;
			const int distFromAndariel = ChebyshevDistance(monster.position.tile, andPos);
			const int enemyDistFromAndariel = ChebyshevDistance(monster.enemyPosition, andPos);
			if (distFromAndariel > 6) {
				const Point flankTile = FindMalakorFlankTile(monster, andPos, monster.enemyPosition);
				if (!WalkTowardTileConstrained(monster, flankTile, [&](Point next) {
				        return ChebyshevDistance(next, andPos) < distFromAndariel || ChebyshevDistance(next, andPos) <= 4;
				    })) {
					RandomWalk(monster, GetDirection(monster.position.tile, flankTile));
				}
				if (monster.mode == MonsterMode::Stand) {
					AiDelay(monster, GenerateRnd(5) + 3);
				}
				return;
			}
			if (distFromAndariel == 6 && enemyDistFromAndariel > 6) {
				if (monster.distanceToEnemy() <= 4
				    && LineClearMissile(monster.position.tile, monster.enemyPosition)
				    && GenerateRnd(100) < 5 * (monster.intelligence + 2)) {
					monster.direction = GetDirection(monster.position.tile, monster.enemyPosition);
					StartRangedSpecialAttack(monster, MissileID::InfernoControl, 0);
					return;
				}
				const Point flankTile = FindMalakorFlankTile(monster, andPos, monster.enemyPosition);
				WalkTowardTileConstrained(monster, flankTile, [&](Point next) {
					return ChebyshevDistance(next, andPos) <= 6 && !IsSanctuaryDoorwayTile(next);
				});
				if (monster.mode == MonsterMode::Stand) {
					AiDelay(monster, GenerateRnd(5) + 3);
				}
				return;
			}
		}
	}

	unsigned distanceToEnemy = monster.distanceToEnemy();
	if (IsReliquaryLevel(currlevel) && currlevel == kReliquaryLevel2 && monster.type().type == MT_BALROG
	    && monster.mode == MonsterMode::Stand && monster.activeForTicks != 0
	    && distanceToEnemy >= 2 && distanceToEnemy <= 9 && monster.acidWallCooldown == 0
	    && LineClearMissile(monster.position.tile, monster.enemyPosition)) {
		const Direction md = GetDirection(monster.position.tile, monster.enemyPosition);
		const int minD = static_cast<int>(monster.minDamageSpecial > 0 ? monster.minDamageSpecial : monster.minDamage);
		const int maxD = std::max(minD, static_cast<int>(monster.maxDamageSpecial > 0 ? monster.maxDamageSpecial : monster.maxDamage));
		const int flameDam = minD + GenerateRnd(maxD - minD + 1);
		if (AddMissile(monster.position.tile, monster.enemyPosition, md, MissileID::FlameWaveControl, TARGET_PLAYERS, static_cast<int>(monster.getId()), flameDam, 0) != nullptr) {
			monster.direction = md;
			StartRangedAttack(monster, MissileID::Null, 0);
			monster.acidWallCooldown = static_cast<uint16_t>(100 + GenerateRnd(21)); // ~5-6s at 20 Hz
			return;
		}
	}
	if (distanceToEnemy >= 5) {
		SkeletonAi(monster);
		return;
	}

	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	Direction md = GetDirection(monster.position.tile, monster.position.last);
	if (monster.activeForTicks < UINT8_MAX)
		MonstCheckDoors(monster);
	int v = GenerateRnd(100);
	if (distanceToEnemy >= 2 && monster.activeForTicks == UINT8_MAX && dTransVal[monster.position.tile.x][monster.position.tile.y] == dTransVal[monster.enemyPosition.x][monster.enemyPosition.y]) {
		if (monster.goal == MonsterGoal::Move || distanceToEnemy >= 3) {
			if (monster.goal != MonsterGoal::Move) {
				monster.goalVar1 = 0;
				monster.goalVar2 = GenerateRnd(2);
			}
			monster.goal = MonsterGoal::Move;
			monster.goalVar3 = 4;
			if (monster.goalVar1++ < static_cast<int>(2 * distanceToEnemy) || !DirOK(monster, md)) {
				if (v < 5 * (monster.intelligence + 16))
					RoundWalk(monster, md, &monster.goalVar2);
			} else
				monster.goal = MonsterGoal::Normal;
		}
	} else {
		monster.goal = MonsterGoal::Normal;
	}
	if (monster.goal == MonsterGoal::Normal) {
		if (((distanceToEnemy >= 3 && v < 5 * (monster.intelligence + 2)) || v < 5 * (monster.intelligence + 1) || monster.goalVar3 == 4) && LineClearMissile(monster.position.tile, monster.enemyPosition)) {
			StartRangedSpecialAttack(monster, MissileID::InfernoControl, 0);
		} else if (distanceToEnemy >= 2) {
			v = GenerateRnd(100);
			if (v < 2 * (5 * monster.intelligence + 25)
			    || (IsMonsterModeMove(static_cast<MonsterMode>(monster.var1))
			        && monster.var2 == 0
			        && v < 2 * (5 * monster.intelligence + 40))) {
				RandomWalk(monster, md);
			}
		} else {
			if (GenerateRnd(100) < 10 * (monster.intelligence + 4)) {
				monster.direction = md;
				if (FlipCoin())
					StartRangedSpecialAttack(monster, MissileID::InfernoControl, 0);
				else
					StartAttack(monster);
			}
		}
		monster.goalVar3 = 1;
	}
	if (monster.mode == MonsterMode::Stand) {
		AiDelay(monster, GenerateRnd(10) + 5);
	}
}

void LazarusAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand) {
		return;
	}

	Direction md = GetMonsterDirection(monster);
	if (IsTileVisible(monster.position.tile)) {
		if (!UseMultiplayerQuests()) {
			Player &myPlayer = *MyPlayer;
			if (monster.talkMsg == TEXT_VILE13 && monster.goal == MonsterGoal::Inquiring && myPlayer.position.tile == Point { 35, 46 }) {
				if (!gbIsMultiplayer) {
					// Playing ingame movies is currently not supported in multiplayer
					PlayInGameMovie("gendata\\fprst3.smk");
				}
				monster.mode = MonsterMode::Talk;
				Quests[Q_BETRAYER]._qvar1 = 5;
				NetSendCmdQuest(true, Quests[Q_BETRAYER]);
			}

			if (monster.talkMsg == TEXT_VILE13 && !effect_is_playing(USFX_LAZ1) && monster.goal == MonsterGoal::Talking) {
				ObjChangeMap(1, 18, 20, 24);
				RedoPlayerVision();
				Quests[Q_BETRAYER]._qvar1 = 6;
				monster.goal = MonsterGoal::Normal;
				monster.activeForTicks = UINT8_MAX;
				monster.talkMsg = TEXT_NONE;
				NetSendCmdQuest(true, Quests[Q_BETRAYER]);
			}
		}

		if (UseMultiplayerQuests() && monster.talkMsg == TEXT_VILE13 && monster.goal == MonsterGoal::Inquiring && Quests[Q_BETRAYER]._qvar1 <= 3) {
			monster.mode = MonsterMode::Talk;
		}
	}

	if (IsAnyOf(monster.goal, MonsterGoal::Normal, MonsterGoal::Retreat, MonsterGoal::Move)) {
		if (!UseMultiplayerQuests() && Quests[Q_BETRAYER]._qvar1 == 4 && monster.talkMsg == TEXT_NONE) { // Fix save games affected by teleport bug
			ObjChangeMapResync(1, 18, 20, 24);
			RedoPlayerVision();
			Quests[Q_BETRAYER]._qvar1 = 6;
		}
		monster.talkMsg = TEXT_NONE;
		CounselorAi(monster);
	}

	monster.checkStandAnimationIsLoaded(md);
}

void LazarusMinionAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand)
		return;

	Direction md = GetMonsterDirection(monster);

	if (IsTileVisible(monster.position.tile)) {
		if (!UseMultiplayerQuests()) {
			if (Quests[Q_BETRAYER]._qvar1 <= 5) {
				monster.goal = MonsterGoal::Inquiring;
			} else {
				monster.goal = MonsterGoal::Normal;
				monster.talkMsg = TEXT_NONE;
			}
		} else
			monster.goal = MonsterGoal::Normal;
	}
	if (monster.goal == MonsterGoal::Normal)
		AiRanged(monster);

	monster.checkStandAnimationIsLoaded(md);
}

void LachdananAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand) {
		return;
	}

	Direction md = GetMonsterDirection(monster);

	if (monster.talkMsg == TEXT_VEIL9 && !IsTileVisible(monster.position.tile) && monster.goal == MonsterGoal::Talking) {
		monster.talkMsg = TEXT_VEIL10;
		monster.goal = MonsterGoal::Inquiring;
		Quests[Q_VEIL]._qvar2 = QS_VEIL_EARLY_RETURN;
		NetSendCmdQuest(true, Quests[Q_VEIL]);
	}

	if (IsTileVisible(monster.position.tile)) {
		if (monster.talkMsg == TEXT_VEIL11) {
			if (!effect_is_playing(USFX_LACH3) && monster.goal == MonsterGoal::Talking) {
				monster.talkMsg = TEXT_NONE;
				Quests[Q_VEIL]._qactive = QUEST_DONE;
				NetSendCmdQuest(true, Quests[Q_VEIL]);
				MonsterDeath(monster, monster.direction, true);
				delta_kill_monster(monster, monster.position.tile, *MyPlayer);
				NetSendCmdLocParam1(false, CMD_MONSTDEATH, monster.position.tile, monster.getId());
			}
		}
	}

	monster.checkStandAnimationIsLoaded(md);
}

void WarlordAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand) {
		return;
	}

	Direction md = GetMonsterDirection(monster);
	if (IsTileVisible(monster.position.tile)) {
		if (monster.talkMsg == TEXT_WARLRD9 && monster.goal == MonsterGoal::Inquiring)
			monster.mode = MonsterMode::Talk;
		if (monster.talkMsg == TEXT_WARLRD9 && !effect_is_playing(USFX_WARLRD1) && monster.goal == MonsterGoal::Talking) {
			monster.activeForTicks = UINT8_MAX;
			monster.talkMsg = TEXT_NONE;
			monster.goal = MonsterGoal::Normal;
			Quests[Q_WARLORD]._qvar1 = QS_WARLORD_ATTACKING;
			NetSendCmdQuest(true, Quests[Q_WARLORD]);
		}
	}

	if (monster.goal == MonsterGoal::Normal)
		SkeletonAi(monster);

	monster.checkStandAnimationIsLoaded(md);
}

void HorkDemonAi(Monster &monster)
{
	if (monster.mode != MonsterMode::Stand || monster.activeForTicks == 0) {
		return;
	}

	Direction md = GetDirection(monster.position.tile, monster.position.last);

	if (monster.activeForTicks < 255) {
		MonstCheckDoors(monster);
	}

	int v = GenerateRnd(100);

	unsigned distanceToEnemy = monster.distanceToEnemy();
	if (distanceToEnemy < 2) {
		monster.goal = MonsterGoal::Normal;
	} else if (monster.goal == MonsterGoal::Move || (distanceToEnemy >= 5 && !FlipCoin(4))) {
		if (monster.goal != MonsterGoal::Move) {
			monster.goalVar1 = 0;
			monster.goalVar2 = GenerateRnd(2);
		}
		monster.goal = MonsterGoal::Move;
		if (monster.goalVar1++ >= static_cast<int>(2 * distanceToEnemy) || dTransVal[monster.position.tile.x][monster.position.tile.y] != dTransVal[monster.enemyPosition.x][monster.enemyPosition.y]) {
			monster.goal = MonsterGoal::Normal;
		} else if (!RoundWalk(monster, md, &monster.goalVar2)) {
			AiDelay(monster, GenerateRnd(10) + 10);
		}
	}

	if (monster.goal == MonsterGoal::Normal) {
		if ((distanceToEnemy >= 3) && v < 2 * monster.intelligence + 43) {
			Point position = monster.position.tile + monster.direction;
			if (IsTileAvailable(monster, position) && ActiveMonsterCount < MaxMonsters) {
				StartRangedSpecialAttack(monster, MissileID::HorkSpawn, 0);
			}
		} else if (distanceToEnemy < 2) {
			if (v < 2 * monster.intelligence + 28) {
				monster.direction = md;
				StartAttack(monster);
			}
		} else {
			v = GenerateRnd(100);
			if (v < 2 * monster.intelligence + 33
			    || (IsMonsterModeMove(static_cast<MonsterMode>(monster.var1))
			        && monster.var2 == 0
			        && v < 2 * monster.intelligence + 83)) {
				RandomWalk(monster, md);
			} else {
				AiDelay(monster, GenerateRnd(10) + 10);
			}
		}
	}

	monster.checkStandAnimationIsLoaded(monster.direction);
}

string_view GetMonsterTypeText(const MonsterData &monsterData)
{
	switch (monsterData.monsterClass) {
	case MonsterClass::Animal:
		return _("Animal");
	case MonsterClass::Demon:
		return _("Demon");
	case MonsterClass::Undead:
		return _("Undead");
	}

	app_fatal(StrCat("Unknown monsterClass ", static_cast<int>(monsterData.monsterClass)));
}

void ActivateSpawn(Monster &monster, Point position, Direction dir)
{
	dMonster[position.x][position.y] = monster.getId() + 1;
	monster.position.tile = position;
	monster.position.future = position;
	monster.position.old = position;
	StartSpecialStand(monster, dir);
}

/** Maps from monster AI ID to monster AI function. */
void (*AiProc[])(Monster &monster) = {
	/*MonsterAIID::Zombie   */ &ZombieAi,
	/*MonsterAIID::Fat      */ &OverlordAi,
	/*MonsterAIID::SkeletonMelee   */ &SkeletonAi,
	/*MonsterAIID::SkeletonRanged  */ &SkeletonBowAi,
	/*MonsterAIID::Scavenger     */ &ScavengerAi,
	/*MonsterAIID::Rhino    */ &RhinoAi,
	/*MonsterAIID::GoatMelee   */ &AiAvoidance,
	/*MonsterAIID::GoatRanged  */ &AiRanged,
	/*MonsterAIID::Fallen   */ &FallenAi,
	/*MonsterAIID::Magma    */ &AiRangedAvoidance,
	/*MonsterAIID::SkeletonKing */ &LeoricAi,
	/*MonsterAIID::Bat      */ &BatAi,
	/*MonsterAIID::Gargoyle     */ &GargoyleAi,
	/*MonsterAIID::Butcher  */ &ButcherAi,
	/*MonsterAIID::Succubus     */ &AiRanged,
	/*MonsterAIID::Sneak    */ &SneakAi,
	/*MonsterAIID::Storm    */ &AiRangedAvoidance,
	/*MonsterAIID::FireMan  */ nullptr,
	/*MonsterAIID::Gharbad   */ &GharbadAi,
	/*MonsterAIID::Acid     */ &AiRangedAvoidance,
	/*MonsterAIID::AcidUnique */ &AiRanged,
	/*MonsterAIID::Golem    */ &GolumAi,
	/*MonsterAIID::Zhar     */ &ZharAi,
	/*MonsterAIID::Snotspill */ &SnotSpilAi,
	/*MonsterAIID::Snake    */ &SnakeAi,
	/*MonsterAIID::Counselor  */ &CounselorAi,
	/*MonsterAIID::Mega     */ &MegaAi,
	/*MonsterAIID::Diablo   */ &AiDiablo,
	/*MonsterAIID::Lazarus  */ &LazarusAi,
	/*MonsterAIID::LazarusSuccubus  */ &LazarusMinionAi,
	/*MonsterAIID::Lachdanan  */ &LachdananAi,
	/*MonsterAIID::Warlord  */ &WarlordAi,
	/*MonsterAIID::FireBat  */ &AiRanged,
	/*MonsterAIID::Torchant */ &AiRanged,
	/*MonsterAIID::HorkDemon  */ &HorkDemonAi,
	/*MonsterAIID::Lich     */ &CounselorAi,
	/*MonsterAIID::ArchLich */ &CounselorAi,
	/*MonsterAIID::Psychorb */ &AiRangedAvoidance,
	/*MonsterAIID::Necromorb*/ &AiRangedAvoidance,
	/*MonsterAIID::BoneDemon*/ &AiRangedAvoidance
};

bool IsRelativeMoveOK(const Monster &monster, Point position, Direction mdir)
{
	Point futurePosition = position + mdir;
	if (!InDungeonBounds(futurePosition) || !IsTileAvailable(monster, futurePosition))
		return false;
	if (mdir == Direction::East) {
		if (IsTileSolid(position + Direction::SouthEast))
			return false;
	} else if (mdir == Direction::West) {
		if (IsTileSolid(position + Direction::SouthWest))
			return false;
	} else if (mdir == Direction::North) {
		if (IsTileSolid(position + Direction::NorthEast) || IsTileSolid(position + Direction::NorthWest))
			return false;
	} else if (mdir == Direction::South)
		if (IsTileSolid(position + Direction::SouthWest) || IsTileSolid(position + Direction::SouthEast))
			return false;
	return true;
}

bool IsMonsterAvalible(const MonsterData &monsterData)
{
	if (monsterData.availability == MonsterAvailability::Never)
		return false;

	if (gbIsSpawn && monsterData.availability == MonsterAvailability::Retail)
		return false;

	const int effectiveLevel = IsReliquaryLevel(currlevel)
	    ? (currlevel == kReliquaryLevel1 ? 14 : 15)
	    : static_cast<int>(currlevel);
	return effectiveLevel >= monsterData.minDunLvl && effectiveLevel <= monsterData.maxDunLvl;
}

bool UpdateModeStance(Monster &monster)
{
	switch (monster.mode) {
	case MonsterMode::Stand:
		MonsterIdle(monster);
		return false;
	case MonsterMode::MoveNorthwards:
	case MonsterMode::MoveSouthwards:
	case MonsterMode::MoveSideways:
		return MonsterWalk(monster, monster.mode);
	case MonsterMode::MeleeAttack:
		return MonsterAttack(monster);
	case MonsterMode::HitRecovery:
		return MonsterGotHit(monster);
	case MonsterMode::Death:
		MonsterDeath(monster);
		return false;
	case MonsterMode::SpecialMeleeAttack:
		return MonsterSpecialAttack(monster);
	case MonsterMode::FadeIn:
		return MonsterFadein(monster);
	case MonsterMode::FadeOut:
		return MonsterFadeout(monster);
	case MonsterMode::RangedAttack:
		return MonsterRangedAttack(monster);
	case MonsterMode::SpecialStand:
		return MonsterSpecialStand(monster);
	case MonsterMode::SpecialRangedAttack:
		return MonsterRangedSpecialAttack(monster);
	case MonsterMode::Delay:
		return MonsterDelay(monster);
	case MonsterMode::Petrified:
		MonsterPetrified(monster);
		return false;
	case MonsterMode::Heal:
		MonsterHeal(monster);
		return false;
	case MonsterMode::Talk:
		MonsterTalk(monster);
		return false;
	default:
		return false;
	}
}

} // namespace

bool IsTileAccessible(const Monster &monster, Point position)
{
	return IsTileAccessibleInternal(monster, position);
}

void PlaceUniqueMonsters()
{
	for (size_t u = 0; UniqueMonstersData[u].mtype != -1; u++) {
		if (UniqueMonstersData[u].mlevel != currlevel)
			continue;

		const size_t minionType = GetMonsterTypeIndex(UniqueMonstersData[u].mtype);
		if (minionType == LevelMonsterTypeCount)
			continue;

		UniqueMonsterType uniqueType = static_cast<UniqueMonsterType>(u);
		if (uniqueType == UniqueMonsterType::Garbud && Quests[Q_GARBUD]._qactive == QUEST_NOTAVAIL)
			continue;
		if (uniqueType == UniqueMonsterType::Zhar && Quests[Q_ZHAR]._qactive == QUEST_NOTAVAIL)
			continue;
		if (uniqueType == UniqueMonsterType::SnotSpill && Quests[Q_LTBANNER]._qactive == QUEST_NOTAVAIL)
			continue;
		if (uniqueType == UniqueMonsterType::Lachdan && Quests[Q_VEIL]._qactive == QUEST_NOTAVAIL)
			continue;
		if (uniqueType == UniqueMonsterType::WarlordOfBlood && Quests[Q_WARLORD]._qactive == QUEST_NOTAVAIL)
			continue;

		PlaceUniqueMonst(uniqueType, minionType, 8);
	}

	if (IsReliquaryLevel(currlevel) && currlevel == kReliquaryLevel2) {
		const size_t kellasType = GetMonsterTypeIndex(MT_SKING);
		if (kellasType < LevelMonsterTypeCount) {
			PlaceUniqueMonst(UniqueMonsterType::ArchWardenKellas, kellasType, 0);
		}
	}
}

void InitTRNForUniqueMonster(Monster &monster)
{
	if (monster.uniqueType == UniqueMonsterType::Andariel) {
		auto trn = std::make_unique<uint8_t[]>(256);
		std::copy_n(GetAndarielTRN(), 256, trn.get());
		monster.uniqueMonsterTRN = std::move(trn);
		return;
	}
	if (monster.uniqueType == UniqueMonsterType::Defiler) {
		auto trn = std::make_unique<uint8_t[]>(256);
		std::copy_n(GetDefilerFireTRN(), 256, trn.get());
		monster.uniqueMonsterTRN = std::move(trn);
		return;
	}
	if (monster.isObsidianBalrogGuard()) {
		auto trn = std::make_unique<uint8_t[]>(256);
		std::copy_n(GetObsidianBalrogTRN(), 256, trn.get());
		monster.uniqueMonsterTRN = std::move(trn);
		return;
	}
	if (monster.isVenomfletchGuard()) {
		auto trn = std::make_unique<uint8_t[]>(256);
		std::copy_n(GetVenomfletchTRN(), 256, trn.get());
		monster.uniqueMonsterTRN = std::move(trn);
		return;
	}
	const char *trnName = UniqueMonstersData[static_cast<size_t>(monster.uniqueType)].mTrnName;
	if (trnName != nullptr) {
		if (const uint8_t *relqTrn = GetReliquaryTRNByName(trnName); relqTrn != nullptr) {
			auto trn = std::make_unique<uint8_t[]>(256);
			std::copy_n(relqTrn, 256, trn.get());
			monster.uniqueMonsterTRN = std::move(trn);
			return;
		}
	}
	char filestr[64];
	*BufCopy(filestr, R"(monsters\monsters\)", UniqueMonstersData[static_cast<size_t>(monster.uniqueType)].mTrnName, ".trn") = '\0';
	monster.uniqueMonsterTRN = LoadFileInMem<uint8_t>(filestr);
}

void PrepareUniqueMonst(Monster &monster, UniqueMonsterType monsterType, size_t minionType, int bosspacksize, const UniqueMonsterData &uniqueMonsterData)
{
	monster.uniqueType = monsterType;
	monster.acidNovaCooldown = 0;
	monster.acidWallCooldown = 0;
	monster.boneSpiritCooldown = 0;
	monster.guardianCooldown = 0;
	monster.defilerFirePuddleCooldown = 0;
	monster.defilerAwakened = false;
	monster.maxHitPoints = uniqueMonsterData.mmaxhp << 6;

	if (!gbIsMultiplayer)
		monster.maxHitPoints = std::max(monster.maxHitPoints / 2, 64);

	monster.hitPoints = monster.maxHitPoints;
	monster.ai = uniqueMonsterData.mAi;
	monster.intelligence = uniqueMonsterData.mint;
	monster.minDamage = uniqueMonsterData.mMinDamage;
	monster.maxDamage = uniqueMonsterData.mMaxDamage;
	monster.minDamageSpecial = uniqueMonsterData.mMinDamage;
	monster.maxDamageSpecial = uniqueMonsterData.mMaxDamage;
	monster.resistance = uniqueMonsterData.mMagicRes;
	monster.talkMsg = uniqueMonsterData.mtalkmsg;
	if (monsterType == UniqueMonsterType::HorkDemon)
		monster.lightId = NO_LIGHT;
	else
		monster.lightId = AddLight(monster.position.tile, 3);

	if (UseMultiplayerQuests()) {
		if (monster.ai == MonsterAIID::LazarusSuccubus)
			monster.talkMsg = TEXT_NONE;
		if (monster.ai == MonsterAIID::Lazarus && Quests[Q_BETRAYER]._qvar1 > 3) {
			monster.goal = MonsterGoal::Normal;
		} else if (monster.talkMsg != TEXT_NONE) {
			monster.goal = MonsterGoal::Inquiring;
		}
	} else if (monster.talkMsg != TEXT_NONE) {
		monster.goal = MonsterGoal::Inquiring;
	}

	if (sgGameInitInfo.nDifficulty == DIFF_NIGHTMARE) {
		monster.maxHitPoints = 3 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 100 : 50) << 6;
		else
			monster.maxHitPoints += 100 << 6;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = 2 * (monster.minDamage + 2);
		monster.maxDamage = 2 * (monster.maxDamage + 2);
		monster.minDamageSpecial = 2 * (monster.minDamageSpecial + 2);
		monster.maxDamageSpecial = 2 * (monster.maxDamageSpecial + 2);
	} else if (sgGameInitInfo.nDifficulty == DIFF_HELL) {
		monster.maxHitPoints = 4 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 200 : 100) << 6;
		else
			monster.maxHitPoints += 200 << 6;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = 4 * monster.minDamage + 6;
		monster.maxDamage = 4 * monster.maxDamage + 6;
		monster.minDamageSpecial = 4 * monster.minDamageSpecial + 6;
		monster.maxDamageSpecial = 4 * monster.maxDamageSpecial + 6;
	} else if (sgGameInitInfo.nDifficulty == DIFF_TORMENT) {
		monster.maxHitPoints = 4 * monster.maxHitPoints;
		if (gbIsHellfire)
			monster.maxHitPoints += (gbIsMultiplayer ? 200 : 100) << 6;
		else
			monster.maxHitPoints += 200 << 6;
		monster.maxHitPoints = (monster.maxHitPoints * 130) / 100;
		monster.hitPoints = monster.maxHitPoints;
		monster.minDamage = ((4 * monster.minDamage + 6) * 130) / 100;
		monster.maxDamage = ((4 * monster.maxDamage + 6) * 130) / 100;
		monster.minDamageSpecial = ((4 * monster.minDamageSpecial + 6) * 130) / 100;
		monster.maxDamageSpecial = ((4 * monster.maxDamageSpecial + 6) * 130) / 100;
	}

	InitTRNForUniqueMonster(monster);
	monster.uniqTrans = uniquetrans++;

	if (uniqueMonsterData.customArmorClass != 0) {
		monster.armorClass = uniqueMonsterData.customArmorClass;

		if (sgGameInitInfo.nDifficulty == DIFF_NIGHTMARE) {
			monster.armorClass += NightmareAcBonus;
		} else if (sgGameInitInfo.nDifficulty == DIFF_HELL) {
			monster.armorClass += HellAcBonus;
		} else if (sgGameInitInfo.nDifficulty == DIFF_TORMENT) {
			monster.armorClass = ((monster.armorClass + HellAcBonus) * 130) / 100;
		}
	}

	if (monsterType == UniqueMonsterType::Defiler) {
		ApplyDefilerBossStats(monster);
	}

	if (uniqueMonsterData.monsterPack != UniqueMonsterPack::None) {
		PlaceGroup(minionType, bosspacksize, &monster, uniqueMonsterData.monsterPack == UniqueMonsterPack::Leashed);
	}

	if (monster.ai != MonsterAIID::Gargoyle) {
		monster.changeAnimationData(MonsterGraphic::Stand);
		monster.animInfo.currentFrame = GenerateRnd(monster.animInfo.numberOfFrames - 1);
		monster.flags &= ~MFLAG_ALLOW_SPECIAL;
		monster.mode = MonsterMode::Stand;
	}
}

void InitLevelMonsters()
{
	LevelMonsterTypeCount = 0;
	monstimgtot = 0;

	for (CMonster &levelMonsterType : LevelMonsterTypes) {
		levelMonsterType.placeFlags = 0;
	}

	ClrAllMonsters();
	ActiveMonsterCount = 0;
	totalmonsters = MaxMonsters;

	for (size_t i = 0; i < MaxMonsters; i++) {
		ActiveMonsters[i] = i;
	}

	uniquetrans = 0;
}

void GetLevelMTypes()
{
	AddMonsterType(MT_GOLEM, PLACE_SPECIAL);
	if (currlevel == 16) {
		AddMonsterType(MT_ADVOCATE, PLACE_SCATTER);
		AddMonsterType(MT_RBLACK, PLACE_SCATTER);
		AddMonsterType(MT_DIABLO, PLACE_SPECIAL);
		return;
	}

	if (IsReliquaryLevel(currlevel)) {
		uint32_t mix = static_cast<uint32_t>(glSeedTbl[currlevel])
		    ^ (currlevel == kReliquaryLevel1 ? 0x52454C17U : 0x52454C18U);
		auto nextMix = [&mix]() -> uint32_t {
			mix ^= mix >> 16;
			mix *= 0x7FEB352DU;
			mix ^= mix >> 15;
			mix *= 0x846CA68BU;
			mix ^= mix >> 16;
			return mix;
		};
		constexpr size_t kExtraCount = 2U; // Exact 3 PLACE_SCATTER types per run (MT_DARKMAGE + 2 distinct randoms).

		if (currlevel == kReliquaryLevel1) {
			AddMonsterType(MT_DARKMAGE, PLACE_SCATTER);
			std::array<_monster_id, 4> extras = { MT_HOLOWONE, MT_PAINMSTR, MT_REALWEAV, MT_REDDTH };
			for (size_t i = extras.size(); i > 1; --i) {
				std::swap(extras[i - 1], extras[nextMix() % i]);
			}
			for (size_t i = 0; i < kExtraCount; ++i) {
				AddMonsterType(extras[i], PLACE_SCATTER);
			}
		} else {
			AddMonsterType(MT_DARKMAGE, PLACE_SCATTER);
			std::array<_monster_id, 3> extras = { MT_UDEDBLRG, MT_REDDTH, MT_LTCHDMN };
			for (size_t i = extras.size(); i > 1; --i) {
				std::swap(extras[i - 1], extras[nextMix() % i]);
			}
			bool templarRolledInScatter = false;
			for (size_t i = 0; i < kExtraCount; ++i) {
				if (extras[i] == MT_UDEDBLRG)
					templarRolledInScatter = true;
				AddMonsterType(extras[i], PLACE_SCATTER);
			}
			if (!templarRolledInScatter) {
				// Preload MT_UDEDBLRG as PLACE_UNIQUE (zero scatter spawns) for Kellas Honor Guard & Pit Knight corpse.
				AddMonsterType(MT_UDEDBLRG, PLACE_UNIQUE);
			}
			AddMonsterType(MT_SKING, PLACE_UNIQUE);
			AddMonsterType(MT_BALROG, PLACE_UNIQUE);
			if (!HeadlessMode) {
				GetMissileSpriteData(MissileGraphicID::FireWall).LoadGFX();
				GetMissileSpriteData(MissileGraphicID::BoneSpirit).LoadGFX();
				GetMissileSpriteData(MissileGraphicID::Lightning).LoadGFX();
			}
		}
		return;
	}

	if (currlevel == 18 && !IsReliquaryLevel(currlevel))
		AddMonsterType(MT_HORKSPWN, PLACE_SCATTER);
	if (currlevel == 19) {
		AddMonsterType(MT_HORKSPWN, PLACE_SCATTER);
		AddMonsterType(MT_HORKDMN, PLACE_UNIQUE);
	}
	if (currlevel == 20) {
		AddMonsterType(MT_DEFILER, PLACE_UNIQUE);
		if (!HeadlessMode) {
			GetMissileSpriteData(MissileGraphicID::Acid).LoadGFX();
			GetMissileSpriteData(MissileGraphicID::AcidSplat).LoadGFX();
			GetMissileSpriteData(MissileGraphicID::AcidPuddle).LoadGFX();
			GetMissileSpriteData(MissileGraphicID::Guardian).LoadGFX();
			GetMissileSpriteData(MissileGraphicID::Fireball).LoadGFX();
		}
	}
	if (currlevel == 24) {
		AddMonsterType(UniqueMonsterType::Andariel, PLACE_UNIQUE);
		AddMonsterType(MT_BALROG, PLACE_UNIQUE);
		AddMonsterType(MT_GGOATBW, PLACE_UNIQUE);
		if (!HeadlessMode) {
			GetMissileSpriteData(MissileGraphicID::Acid).LoadGFX();
			GetMissileSpriteData(MissileGraphicID::AcidSplat).LoadGFX();
			GetMissileSpriteData(MissileGraphicID::AcidPuddle).LoadGFX();
			GetMissileSpriteData(MissileGraphicID::FireArrow).LoadGFX();
			GetMissileSpriteData(MissileGraphicID::MagmaBallExplosion).LoadGFX();
		}
	}

	if (!setlevel) {
		if (Quests[Q_BUTCHER].IsAvailable())
			AddMonsterType(MT_CLEAVER, PLACE_SPECIAL);
		if (Quests[Q_GARBUD].IsAvailable())
			AddMonsterType(UniqueMonsterType::Garbud, PLACE_UNIQUE);
		if (Quests[Q_ZHAR].IsAvailable())
			AddMonsterType(UniqueMonsterType::Zhar, PLACE_UNIQUE);
		if (Quests[Q_LTBANNER].IsAvailable())
			AddMonsterType(UniqueMonsterType::SnotSpill, PLACE_UNIQUE);
		if (Quests[Q_VEIL].IsAvailable())
			AddMonsterType(UniqueMonsterType::Lachdan, PLACE_UNIQUE);
		if (Quests[Q_WARLORD].IsAvailable())
			AddMonsterType(UniqueMonsterType::WarlordOfBlood, PLACE_UNIQUE);

		if (UseMultiplayerQuests() && currlevel == Quests[Q_SKELKING]._qlevel) {

			AddMonsterType(MT_SKING, PLACE_UNIQUE);

			int skeletonTypeCount = 0;
			_monster_id skeltypes[NUM_MTYPES];
			for (_monster_id skeletonType : SkeletonTypes) {
				if (!IsMonsterAvalible(MonstersData[skeletonType]))
					continue;

				skeltypes[skeletonTypeCount++] = skeletonType;
			}
			AddMonsterType(skeltypes[GenerateRnd(skeletonTypeCount)], PLACE_SCATTER);
		}

		_monster_id typelist[MaxMonsters];

		int nt = 0;
		for (int i = MT_NZOMBIE; i < NUM_MTYPES; i++) {
			if (!IsMonsterAvalible(MonstersData[i]))
				continue;

			typelist[nt++] = (_monster_id)i;
		}

		const bool isCryptFloor = (currlevel >= 21 && currlevel <= 24 && leveltype == DTYPE_CRYPT);
		const auto isCryptRangedScatterType = [](_monster_id type) {
			return IsAnyOf(type, MT_FIREBAT, MT_HELLBAT, MT_LICH, MT_ARCHLICH, MT_CRYPTDMN, MT_BONEDEMN);
		};
		// Crypt 4 pre-registers MT_GOLEM (386) + Andariel/MT_SOLBRNR (980) + Malakor/MT_BALROG (2220)
		// + Venomfletch/MT_GGOATBW (1040) = 4626; 9760 preserves the exact same 5134 scatter budget
		// so MT_ARCHLICH (2000) + MT_REAPER (2120) still leaves room for >=2 melee types with 0 evictions.
		// Crypt 1-3 pre-register MT_GOLEM (386); 5520 grants the matching 5134 scatter budget so
		// capping ranged scatter at <= 1 type never starves Crypt 2/3 below 2 melee types.
		const int imgCap = (currlevel == 24) ? 9760 : (isCryptFloor ? 5520 : 4000);
		int cryptRangedCount = 0;

		while (nt > 0 && LevelMonsterTypeCount < MaxLvlMTypes && monstimgtot < imgCap) {
			for (int i = 0; i < nt;) {
				if (MonstersData[typelist[i]].image > imgCap - monstimgtot
				    || (isCryptFloor && cryptRangedCount >= 1 && isCryptRangedScatterType(typelist[i]))) {
					typelist[i] = typelist[--nt];
					continue;
				}

				i++;
			}

			if (nt != 0) {
				int i = GenerateRnd(nt);
				const _monster_id picked = typelist[i];
				AddMonsterType(picked, PLACE_SCATTER);
				if (isCryptFloor && isCryptRangedScatterType(picked))
					cryptRangedCount++;
				typelist[i] = typelist[--nt];
			}
		}
	} else {
		if (setlvlnum == SL_SKELKING) {
			AddMonsterType(MT_SKING, PLACE_UNIQUE);
		}
	}
}

void InitMonsterSND(CMonster &monsterType)
{
	if (!gbSndInited)
		return;

	const char *prefixes[] {
		"a", // Attack
		"h", // Hit
		"d", // Death
		"s", // Special
	};

	const MonsterData &data = MonstersData[monsterType.type];
	string_view soundSuffix = data.soundSuffix != nullptr ? data.soundSuffix : data.assetsSuffix;

	for (int i = 0; i < 4; i++) {
		string_view prefix = prefixes[i];
		if (prefix == "s" && !data.hasSpecialSound)
			continue;

		for (int j = 0; j < 2; j++) {
			char path[64];
			*BufCopy(path, "monsters\\", soundSuffix, prefix, j + 1, ".wav") = '\0';
			monsterType.sounds[i][j] = sound_file_load(path);
		}
	}
}

int MeasureClxFrameBottomTransparentRows(ClxSprite sprite)
{
	const uint16_t width = sprite.width();
	if (width == 0)
		return -1;

	const uint8_t *src = sprite.pixelData();
	const uint8_t *const end = src + sprite.pixelDataSize();
	size_t transparentPixels = 0;
	bool foundOpaque = false;
	while (src < end) {
		const BlitCommand cmd = ClxGetBlitCommand(src);
		if (cmd.srcEnd > end)
			return -1;
		if (cmd.type != BlitType::Transparent) {
			foundOpaque = true;
			break;
		}
		transparentPixels += cmd.length;
		src = cmd.srcEnd;
	}
	if (!foundOpaque)
		return -1;

	return static_cast<int>(transparentPixels / width);
}

void NormalizeElevatedDeathClxSheet(std::vector<uint8_t> &clxData)
{
	constexpr size_t FrameHeaderSize = 10;
	constexpr int FloatingThresholdPx = 16;

	if (clxData.size() < 8)
		return;

	const uint32_t maybeNumFrames = LoadLE32(clxData.data());
	const uint64_t listEndOffset = static_cast<uint64_t>(maybeNumFrames) * 4ULL + 4ULL;
	if (listEndOffset + 4ULL <= clxData.size()
	    && LoadLE32(&clxData[static_cast<size_t>(listEndOffset)]) == clxData.size()) {
		return; // Single sprite list, not a multi-direction sheet.
	}
	if (maybeNumFrames == 0 || (maybeNumFrames % 4U) != 0)
		return;

	const size_t numGroups = maybeNumFrames / 4U;
	if (numGroups < 5 || static_cast<size_t>(maybeNumFrames) >= clxData.size())
		return;

	struct FrameInfo {
		size_t begin = 0;
		size_t end = 0;
		size_t firstOpaqueOffset = 0;
		size_t leadingTransparentPixels = 0;
		uint16_t width = 0;
		uint16_t height = 0;
		int bottomRows = -1;
		int stripRows = 0;
	};

	std::vector<std::vector<FrameInfo>> groups(numGroups);
	size_t maxFrames = 0;

	for (size_t g = 0; g < numGroups; ++g) {
		const size_t groupOffset = LoadLE32(&clxData[g * 4]);
		const size_t groupLimit = (g + 1 < numGroups)
		    ? static_cast<size_t>(LoadLE32(&clxData[(g + 1) * 4]))
		    : clxData.size();
		if (groupOffset >= groupLimit || groupLimit > clxData.size() || groupLimit - groupOffset < 8)
			return;

		const uint32_t numFrames = LoadLE32(&clxData[groupOffset]);
		if (numFrames == 0 || static_cast<uint64_t>(numFrames) * 4ULL + 8ULL > groupLimit - groupOffset)
			return;

		auto &frames = groups[g];
		frames.resize(numFrames);
		maxFrames = std::max<size_t>(maxFrames, numFrames);

		for (uint32_t f = 0; f < numFrames; ++f) {
			const uint32_t relBegin = LoadLE32(&clxData[groupOffset + 4 * (f + 1)]);
			const uint32_t relEnd = LoadLE32(&clxData[groupOffset + 4 * (f + 2)]);
			if (relBegin > relEnd || static_cast<uint64_t>(groupOffset) + relEnd > groupLimit)
				return;
			if (relEnd - relBegin < FrameHeaderSize)
				return;

			FrameInfo &info = frames[f];
			info.begin = groupOffset + relBegin;
			info.end = groupOffset + relEnd;
			info.width = LoadLE16(&clxData[info.begin + 2]);
			info.height = LoadLE16(&clxData[info.begin + 4]);
			if (info.width == 0)
				continue;

			const uint8_t *src = &clxData[info.begin + FrameHeaderSize];
			const uint8_t *const end = &clxData[info.end];
			size_t transparentPixels = 0;
			bool foundOpaque = false;
			bool malformed = false;
			while (src < end) {
				const BlitCommand cmd = ClxGetBlitCommand(src);
				if (cmd.srcEnd > end) {
					malformed = true;
					break;
				}
				if (cmd.type != BlitType::Transparent) {
					foundOpaque = true;
					break;
				}
				transparentPixels += cmd.length;
				src = cmd.srcEnd;
			}
			if (!malformed && foundOpaque) {
				info.firstOpaqueOffset = static_cast<size_t>(src - clxData.data());
				info.leadingTransparentPixels = transparentPixels;
				info.bottomRows = static_cast<int>(transparentPixels / info.width);
			}
		}
	}

	bool anyAdjusted = false;
	std::vector<int> validBottomRows;
	validBottomRows.reserve(numGroups);

	for (size_t f = 0; f < maxFrames; ++f) {
		validBottomRows.clear();
		for (size_t g = 0; g < numGroups; ++g) {
			if (f < groups[g].size() && groups[g][f].bottomRows >= 0) {
				validBottomRows.push_back(groups[g][f].bottomRows);
			}
		}
		if (validBottomRows.size() < 5)
			continue;

		std::sort(validBottomRows.begin(), validBottomRows.end());
		// Median of the 5 most-grounded directions; resilient even if up to 4 of 8 directions hover.
		const int baseline = validBottomRows[2];
		for (size_t g = 0; g < numGroups; ++g) {
			if (f >= groups[g].size())
				continue;
			FrameInfo &info = groups[g][f];
			if (info.bottomRows > baseline + FloatingThresholdPx) {
				info.stripRows = info.bottomRows - baseline;
				anyAdjusted = true;
			}
		}
	}

	if (!anyAdjusted)
		return;

	std::vector<uint8_t> rebuilt;
	rebuilt.reserve(clxData.size());
	rebuilt.resize(numGroups * 4, 0);

	for (size_t g = 0; g < numGroups; ++g) {
		const size_t newGroupOffset = rebuilt.size();
		WriteLE32(&rebuilt[g * 4], static_cast<uint32_t>(newGroupOffset));

		const auto &frames = groups[g];
		const uint32_t numFrames = static_cast<uint32_t>(frames.size());
		rebuilt.resize(newGroupOffset + 4 * (2 + static_cast<size_t>(numFrames)), 0);
		WriteLE32(&rebuilt[newGroupOffset], numFrames);

		for (uint32_t f = 0; f < numFrames; ++f) {
			const FrameInfo &info = frames[f];
			WriteLE32(&rebuilt[newGroupOffset + 4 * (f + 1)],
			    static_cast<uint32_t>(rebuilt.size() - newGroupOffset));

			if (info.stripRows <= 0) {
				rebuilt.insert(rebuilt.end(), clxData.begin() + static_cast<std::ptrdiff_t>(info.begin),
				    clxData.begin() + static_cast<std::ptrdiff_t>(info.end));
				continue;
			}

			const size_t newFrameHeader = rebuilt.size();
			rebuilt.insert(rebuilt.end(), clxData.begin() + static_cast<std::ptrdiff_t>(info.begin),
			    clxData.begin() + static_cast<std::ptrdiff_t>(info.begin + FrameHeaderSize));
			const uint16_t newHeight = (info.height > static_cast<uint16_t>(info.stripRows))
			    ? static_cast<uint16_t>(info.height - static_cast<uint16_t>(info.stripRows))
			    : uint16_t { 1 };
			WriteLE16(&rebuilt[newFrameHeader + 4], newHeight);

			const size_t stripPixels = static_cast<size_t>(info.stripRows) * info.width;
			const size_t remainingTransparent = info.leadingTransparentPixels - stripPixels;
			AppendClxTransparentRun(static_cast<unsigned>(remainingTransparent), rebuilt);
			rebuilt.insert(rebuilt.end(),
			    clxData.begin() + static_cast<std::ptrdiff_t>(info.firstOpaqueOffset),
			    clxData.begin() + static_cast<std::ptrdiff_t>(info.end));
		}

		WriteLE32(&rebuilt[newGroupOffset + 4 * (numFrames + 1)],
		    static_cast<uint32_t>(rebuilt.size() - newGroupOffset));
	}

	clxData.swap(rebuilt);
}

void InitMonsterGFX(CMonster &monsterType)
{
	const _monster_id mtype = monsterType.type;
	const MonsterData &monsterData = MonstersData[mtype];
	const size_t numAnims = GetNumAnims(monsterData);
	const auto hasAnim = [&monsterData](size_t index) {
		return monsterData.frames[index] != 0;
	};
	constexpr size_t MaxAnims = 6;
	std::array<uint32_t, MaxAnims + 1> animOffsets;
	if (!HeadlessMode) {
		monsterType.animData = MultiFileLoader<MaxAnims> {}(
		    numAnims,
		    FileNameWithCharAffixGenerator({ "monsters\\", monsterData.assetsSuffix }, DEVILUTIONX_CL2_EXT, Animletter),
		    animOffsets.data(),
		    hasAnim);
	}

#ifndef UNPACKED_MPQS
	if (!HeadlessMode) {
		// Convert CL2 to CLX:
		std::vector<std::vector<uint8_t>> clxData;
		size_t accumulatedSize = 0;
		for (size_t i = 0, j = 0; i < numAnims; ++i) {
			if (!hasAnim(i))
				continue;
			const uint32_t begin = animOffsets[j];
			const uint32_t end = animOffsets[j + 1];
			clxData.emplace_back();
			Cl2ToClx(reinterpret_cast<uint8_t *>(&monsterType.animData[begin]), end - begin,
			    PointerOrValue<uint16_t> { monsterData.width }, clxData.back());
			if (mtype == MT_LRDSAYTR && i == static_cast<size_t>(MonsterGraphic::Death)) {
				NormalizeElevatedDeathClxSheet(clxData.back());
			}
			animOffsets[j] = accumulatedSize;
			accumulatedSize += clxData.back().size();
			++j;
		}
		animOffsets[clxData.size()] = accumulatedSize;
		monsterType.animData = nullptr;
		monsterType.animData = std::unique_ptr<byte[]>(new byte[accumulatedSize]);
		for (size_t i = 0; i < clxData.size(); ++i) {
			memcpy(&monsterType.animData[animOffsets[i]], clxData[i].data(), clxData[i].size());
		}
	}
#endif

	for (size_t i = 0, j = 0; i < numAnims; ++i) {
		AnimStruct &anim = monsterType.anims[i];
		if (!hasAnim(i)) {
			anim.frames = 0;
			continue;
		}
		anim.frames = monsterData.frames[i];
		anim.rate = monsterData.rate[i];
		anim.width = monsterData.width;
		if (!HeadlessMode) {
			const uint32_t begin = animOffsets[j];
			const uint32_t end = animOffsets[j + 1];
			auto spritesData = reinterpret_cast<uint8_t *>(&monsterType.animData[begin]);
			const uint16_t numLists = GetNumListsFromClxListOrSheetBuffer(spritesData, end - begin);
			anim.sprites = ClxSpriteListOrSheet { spritesData, numLists };
		}
		++j;
	}

	monsterType.data = &monsterData;

	if (HeadlessMode)
		return;

	if (const uint8_t *tormentDiabloTrn = GetTormentDiabloTRN(mtype, sgGameInitInfo.nDifficulty); tormentDiabloTrn != nullptr) {
		ApplyMonsterTRN(monsterType, tormentDiabloTrn);
	} else if (const uint8_t *variantTrn = GetDungeonMonsterVariantTRN(leveltype, mtype); variantTrn != nullptr) {
		ApplyMonsterTRN(monsterType, variantTrn);
	} else if (monsterData.trnFile != nullptr) {
		if (const uint8_t *relqTrn = GetReliquaryTRNByName(monsterData.trnFile); relqTrn != nullptr) {
			ApplyMonsterTRN(monsterType, relqTrn);
		} else {
			InitMonsterTRN(monsterType);
		}
	}

	if (IsAnyOf(mtype, MT_NMAGMA, MT_YMAGMA, MT_BMAGMA, MT_WMAGMA) || monsterData.ai == MonsterAIID::Magma)
		GetMissileSpriteData(MissileGraphicID::MagmaBall).LoadGFX();
	if (IsAnyOf(mtype, MT_STORM, MT_RSTORM, MT_STORML, MT_MAEL) || monsterData.ai == MonsterAIID::Storm)
		GetMissileSpriteData(MissileGraphicID::ThinLightning).LoadGFX();
	if (mtype == MT_SNOWWICH) {
		GetMissileSpriteData(MissileGraphicID::BloodStarBlue).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::BloodStarBlueExplosion).LoadGFX();
	}
	if (mtype == MT_HLSPWN) {
		GetMissileSpriteData(MissileGraphicID::BloodStarRed).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::BloodStarRedExplosion).LoadGFX();
	}
	if (mtype == MT_SOLBRNR) {
		GetMissileSpriteData(MissileGraphicID::BloodStarYellow).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::BloodStarYellowExplosion).LoadGFX();
	}
	if (IsAnyOf(mtype, MT_NACID, MT_RACID, MT_BACID, MT_XACID, MT_SPIDLORD) || monsterData.ai == MonsterAIID::Acid) {
		GetMissileSpriteData(MissileGraphicID::Acid).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::AcidSplat).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::AcidPuddle).LoadGFX();
	}
	if (mtype == MT_LICH) {
		GetMissileSpriteData(MissileGraphicID::OrangeFlare).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::OrangeFlareExplosion).LoadGFX();
	}
	if (mtype == MT_ARCHLICH) {
		GetMissileSpriteData(MissileGraphicID::YellowFlare).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::YellowFlareExplosion).LoadGFX();
	}
	if (IsAnyOf(mtype, MT_PSYCHORB, MT_BONEDEMN))
		GetMissileSpriteData(MissileGraphicID::BlueFlare2).LoadGFX();
	if (mtype == MT_NECRMORB) {
		GetMissileSpriteData(MissileGraphicID::RedFlare).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::RedFlareExplosion).LoadGFX();
	}
	if (mtype == MT_PSYCHORB)
		GetMissileSpriteData(MissileGraphicID::BlueFlareExplosion).LoadGFX();
	if (mtype == MT_BONEDEMN)
		GetMissileSpriteData(MissileGraphicID::BlueFlareExplosion2).LoadGFX();
	if (mtype == MT_DIABLO) {
		GetMissileSpriteData(MissileGraphicID::DiabloApocalypseBoom).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::BoneSpirit).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::Guardian).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::Fireball).LoadGFX();
	}
	if (mtype == MT_DEFILER) {
		GetMissileSpriteData(MissileGraphicID::Acid).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::AcidSplat).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::AcidPuddle).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::Guardian).LoadGFX();
		GetMissileSpriteData(MissileGraphicID::Fireball).LoadGFX();
	}
}

void WeakenNaKrul()
{
	if (currlevel != 24 || static_cast<size_t>(UberDiabloMonsterIndex) >= ActiveMonsterCount)
		return;

	auto &monster = Monsters[UberDiabloMonsterIndex];
	PlayEffect(monster, MonsterSound::Death);
	monster.armorClass -= 50;
	int hp = monster.maxHitPoints / 2;
	monster.resistance = 0;
	monster.hitPoints = hp;
	monster.maxHitPoints = hp;
}

void InitGolems()
{
	if (!setlevel) {
		for (int i = 0; i < MAX_PLRS; i++)
			AddMonster(GolemHoldingCell, Direction::South, 0, false);
	}
}

void InitMonsters()
{
	if (!gbIsSpawn && !setlevel && currlevel == 16)
		LoadDiabMonsts();

	int nt = numtrigs;
	if (currlevel == 15)
		nt = 1;
	for (int i = 0; i < nt; i++) {
		for (int s = -2; s < 2; s++) {
			for (int t = -2; t < 2; t++)
				DoVision(trigs[i].position + Displacement { s, t }, 15, MAP_EXP_NONE, false);
		}
	}
	if (!gbIsSpawn)
		PlaceQuestMonsters();
	if (!setlevel) {
		if (!gbIsSpawn)
			PlaceUniqueMonsters();
		if (IsReliquaryLevel(currlevel) && currlevel == kReliquaryLevel2 && gReliquaryAstralPitAnchor.valid) {
			const size_t demonType = GetMonsterTypeIndex(MT_BALROG);
			if (demonType < LevelMonsterTypeCount) {
				const ReliquaryAstralPitAnchor &pit = GetReliquaryAstralPitAnchor();
				auto isValidPitDemonTile = [&pit](Point p) {
					return InDungeonBounds(p)
					    && p.x >= pit.pitBoundsMin.x && p.x <= pit.pitBoundsMax.x
					    && p.y >= pit.pitBoundsMin.y && p.y <= pit.pitBoundsMax.y
					    && !IsTileSolid(p)
					    && !IsTileOccupied(p)
					    && dMonster[p.x][p.y] == 0
					    && dPlayer[p.x][p.y] == 0
					    && dObject[p.x][p.y] == 0;
				};
				Point spawnTile { -1, -1 };
				if (isValidPitDemonTile(pit.guardianSpawnTile)) {
					spawnTile = pit.guardianSpawnTile;
				} else {
					for (int radius = 1; radius <= 8 && !InDungeonBounds(spawnTile); ++radius) {
						for (int dy = -radius; dy <= radius && !InDungeonBounds(spawnTile); ++dy) {
							for (int dx = -radius; dx <= radius && !InDungeonBounds(spawnTile); ++dx) {
								const Point cand = pit.guardianSpawnTile + Displacement { dx, dy };
								if (isValidPitDemonTile(cand)) {
									spawnTile = cand;
								}
							}
						}
					}
				}
				if (InDungeonBounds(spawnTile)) {
					if (Monster *demon = AddMonster(spawnTile, Direction::South, demonType, true); demon != nullptr) {
						demon->flags &= ~MFLAG_CAN_OPEN_DOOR;
						demon->maxHitPoints = static_cast<int>(std::min<int64_t>(INT32_MAX, static_cast<int64_t>(demon->maxHitPoints) * 5));
						demon->hitPoints = demon->maxHitPoints;
						demon->minDamage = static_cast<uint16_t>(std::min<int>(65535, (static_cast<int>(demon->minDamage) * 145 + 50) / 100));
						demon->maxDamage = static_cast<uint16_t>(std::min<int>(65535, (static_cast<int>(demon->maxDamage) * 145 + 50) / 100));
						demon->minDamageSpecial = static_cast<uint16_t>(std::min<int>(65535, (static_cast<int>(demon->minDamageSpecial) * 145 + 50) / 100));
						demon->maxDamageSpecial = static_cast<uint16_t>(std::min<int>(65535, (static_cast<int>(demon->maxDamageSpecial) * 145 + 50) / 100));
						demon->armorClass = static_cast<uint16_t>(std::min<int>(65535, static_cast<int>(demon->armorClass) + 15));
						demon->resistance = IMMUNE_FIRE | RESIST_MAGIC;
						if (const uint8_t *fiendTrn = GetReliquaryTRNByName("relq_astral_fiend"); fiendTrn != nullptr) {
							auto trn = std::make_unique<uint8_t[]>(256);
							std::copy_n(fiendTrn, 256, trn.get());
							demon->uniqueMonsterTRN = std::move(trn);
						}
					}
				}
			}
		}
		int na = 0;
		for (int s = 16; s < 96; s++) {
			for (int t = 16; t < 96; t++) {
				if (!IsTileSolid({ s, t }))
					na++;
			}
		}
		int numplacemonsters = na / 30;
		if (gbIsMultiplayer)
			numplacemonsters += numplacemonsters / 2;
		if (ActiveMonsterCount + numplacemonsters > MaxMonsters - 10)
			numplacemonsters = MaxMonsters - 10 - ActiveMonsterCount;
		totalmonsters = ActiveMonsterCount + numplacemonsters;
		int numscattypes = 0;
		size_t scattertypes[NUM_MTYPES];
		for (size_t i = 0; i < LevelMonsterTypeCount; i++) {
			if ((LevelMonsterTypes[i].placeFlags & PLACE_SCATTER) != 0) {
				scattertypes[numscattypes] = i;
				numscattypes++;
			}
		}
		while (ActiveMonsterCount < totalmonsters) {
			const size_t typeIndex = scattertypes[GenerateRnd(numscattypes)];
			if (currlevel == 1 || FlipCoin())
				na = 1;
			else if (currlevel == 2 || leveltype == DTYPE_CRYPT)
				na = GenerateRnd(2) + 2;
			else
				na = GenerateRnd(3) + 3;
			PlaceGroup(typeIndex, na);
		}
	}
	for (int i = 0; i < nt; i++) {
		for (int s = -2; s < 2; s++) {
			for (int t = -2; t < 2; t++)
				DoUnVision(trigs[i].position + Displacement { s, t }, 15);
		}
	}
}

void StampReliquaryAstralPitCorpses()
{
	if (!IsReliquaryLevel(currlevel) || currlevel != kReliquaryLevel2 || !gReliquaryAstralPitAnchor.valid)
		return;

	const ReliquaryAstralPitAnchor &pit = GetReliquaryAstralPitAnchor();

	// Corpse #1: Fallen Knight (MT_UDEDBLRG — guaranteed loaded on every L2 run).
	// Corpse #2: Second rolled L2 PLACE_SCATTER monster type (zero extra sprite budget!).
	int8_t knightCorpseId = 0;
	int8_t secondCorpseId = 0;
	for (size_t i = 0; i < LevelMonsterTypeCount; ++i) {
		const CMonster &mt = LevelMonsterTypes[i];
		if (mt.corpseId <= 0)
			continue;
		if (mt.type == MT_UDEDBLRG && knightCorpseId == 0) {
			knightCorpseId = mt.corpseId;
		} else if ((mt.placeFlags & PLACE_SCATTER) != 0 && mt.type != MT_UDEDBLRG && secondCorpseId == 0) {
			secondCorpseId = mt.corpseId;
		}
	}

	const std::array<int8_t, 2> corpseIds = { knightCorpseId, secondCorpseId };
	const std::array<Direction, 2> corpseDirs = { Direction::SouthEast, Direction::SouthWest };
	const std::array<Point, 2> preferredOffsets = {
		pit.guardianSpawnTile + Displacement { -2, -1 },
		pit.guardianSpawnTile + Displacement { 2, 1 },
	};

	auto isValidCorpseTile = [&pit](Point p) {
		return InDungeonBounds(p)
		    && p.x >= pit.pitBoundsMin.x && p.x <= pit.pitBoundsMax.x
		    && p.y >= pit.pitBoundsMin.y && p.y <= pit.pitBoundsMax.y
		    && p != pit.guardianSpawnTile
		    && !IsTileSolid(p)
		    && dObject[p.x][p.y] == 0
		    && dMonster[p.x][p.y] == 0
		    && dCorpse[p.x][p.y] == 0;
	};

	for (size_t idx = 0; idx < corpseIds.size(); ++idx) {
		if (corpseIds[idx] <= 0)
			continue;
		Point target { -1, -1 };
		if (isValidCorpseTile(preferredOffsets[idx])) {
			target = preferredOffsets[idx];
		} else {
			for (int r = 1; r <= 6 && !InDungeonBounds(target); ++r) {
				for (int dy = -r; dy <= r && !InDungeonBounds(target); ++dy) {
					for (int dx = -r; dx <= r && !InDungeonBounds(target); ++dx) {
						const Point cand = preferredOffsets[idx] + Displacement { dx, dy };
						if (isValidCorpseTile(cand)) {
							target = cand;
						}
					}
				}
			}
		}
		if (InDungeonBounds(target)) {
			AddCorpse(target, corpseIds[idx], corpseDirs[idx]);
		}
	}
}

void SetMapMonsters(const uint16_t *dunData, Point startPosition)
{
	AddMonsterType(MT_GOLEM, PLACE_SPECIAL);
	if (setlevel)
		for (int i = 0; i < MAX_PLRS; i++)
			AddMonster(GolemHoldingCell, Direction::South, 0, false);

	int width = SDL_SwapLE16(dunData[0]);
	int height = SDL_SwapLE16(dunData[1]);

	int layer2Offset = 2 + width * height;

	// The rest of the layers are at dPiece scale
	width *= 2;
	height *= 2;

	const uint16_t *monsterLayer = &dunData[layer2Offset + width * height];

	for (int j = 0; j < height; j++) {
		for (int i = 0; i < width; i++) {
			auto monsterId = static_cast<uint8_t>(SDL_SwapLE16(monsterLayer[j * width + i]));
			if (monsterId != 0) {
				const size_t typeIndex = AddMonsterType(MonstConvTbl[monsterId - 1], PLACE_SPECIAL);
				PlaceMonster(ActiveMonsterCount++, typeIndex, startPosition + Displacement { i, j });
			}
		}
	}
}

Monster *AddMonster(Point position, Direction dir, size_t typeIndex, bool inMap)
{
	if (ActiveMonsterCount < MaxMonsters) {
		Monster &monster = Monsters[ActiveMonsters[ActiveMonsterCount++]];
		if (inMap)
			dMonster[position.x][position.y] = monster.getId() + 1;
		InitMonster(monster, dir, typeIndex, position);
		if (gbIsClosedRealm)
			GetRealmClient().ResetMonsterCombatSlot(monster.getId());
		return &monster;
	}

	return nullptr;
}

void AddDoppelganger(Monster &monster)
{
	Point target = { 0, 0 };
	for (int d = 0; d < 8; d++) {
		const Point position = monster.position.tile + static_cast<Direction>(d);
		if (!IsTileAvailable(position))
			continue;
		target = position;
	}
	if (target != Point { 0, 0 }) {
		const size_t typeIndex = GetMonsterTypeIndex(monster.type().type);
		AddMonster(target, monster.direction, typeIndex, true);
	}
}

void ApplyMonsterDamage(DamageType damageType, Monster &monster, int damage, bool isLocalPlayerAttribution)
{
	AddFloatingNumber(damageType, monster, damage);

	if (gbIsClosedRealm && damage > 0)
		GetRealmClient().RecordMonsterDamage(monster, damage, isLocalPlayerAttribution);

	monster.hitPoints -= damage;
	if (damage > 0 && IsCrypt4SanctuaryTrioMember(monster)) {
		WakeCrypt4SanctuaryTrio(monster, -1);
	}
	if (damage > 0 && monster.uniqueType == UniqueMonsterType::Defiler) {
		WakeDefiler(monster);
	}

	if (monster.hitPoints >> 6 <= 0) {
		delta_kill_monster(monster, monster.position.tile, *MyPlayer);
		NetSendCmdLocParam1(false, CMD_MONSTDEATH, monster.position.tile, monster.getId());
		return;
	}

	delta_monster_hp(monster, *MyPlayer);
	NetSendCmdMonDmg(false, monster.getId(), damage);
}

void WakeMonsterFromNonStunHit(Monster &monster, const Player &player)
{
	monster.tag(player);

	if (monster.activeForTicks == 0 || (monster.flags & MFLAG_NO_ENEMY) != 0) {
		monster.activeForTicks = UINT8_MAX;
		monster.flags &= ~(MFLAG_TARGETS_MONSTER | MFLAG_NO_ENEMY);
		monster.enemy = static_cast<uint8_t>(player.getId());
		monster.enemyPosition = player.position.future;
		monster.position.last = player.position.tile;
	}

	if (IsCrypt4SanctuaryTrioMember(monster)) {
		WakeCrypt4SanctuaryTrio(monster, static_cast<int>(player.getId()));
	}
}

bool M_Talker(const Monster &monster)
{
	return IsAnyOf(monster.ai, MonsterAIID::Lazarus, MonsterAIID::Warlord, MonsterAIID::Gharbad, MonsterAIID::Zhar, MonsterAIID::Snotspill, MonsterAIID::Lachdanan, MonsterAIID::LazarusSuccubus);
}

void M_StartStand(Monster &monster, Direction md)
{
	ClearMVars(monster);
	if (monster.type().type == MT_GOLEM)
		NewMonsterAnim(monster, MonsterGraphic::Walk, md);
	else
		NewMonsterAnim(monster, MonsterGraphic::Stand, md);
	monster.var1 = static_cast<int>(monster.mode);
	monster.var2 = 0;
	monster.mode = MonsterMode::Stand;
	monster.position.future = monster.position.tile;
	monster.position.old = monster.position.tile;
	UpdateEnemy(monster);
}

void M_ClearSquares(const Monster &monster)
{
	for (Point searchTile : PointsInRectangle(Rectangle { monster.position.old, 1 })) {
		if (FindMonsterAtPosition(searchTile) == &monster)
			dMonster[searchTile.x][searchTile.y] = 0;
	}
}

void M_GetKnockback(Monster &monster)
{
	Direction dir = Opposite(monster.direction);
	if (!IsRelativeMoveOK(monster, monster.position.old, dir)) {
		return;
	}

	M_ClearSquares(monster);
	monster.position.old += dir;
	StartMonsterGotHit(monster);
}

void M_StartHit(Monster &monster, int dam, bool playSound)
{
	if (gbIsClosedRealm && dam > 0)
		GetRealmClient().RecordMonsterDamage(monster, dam, false);

	if (dam > 0 && IsCrypt4SanctuaryTrioMember(monster)) {
		WakeCrypt4SanctuaryTrio(monster, -1);
	}
	if (dam > 0 && IsMonsterPatrolling(monster.getId())) {
		NotifyReliquaryPatrolAggro(monster.getId(), -1);
	}
	if (dam > 0 && monster.uniqueType == UniqueMonsterType::Defiler) {
		WakeDefiler(monster);
	}

	if (playSound)
		PlayEffect(monster, MonsterSound::Hit);

	if (IsHardHit(monster, dam)) {
		if (monster.type().type == MT_BLINK) {
			Teleport(monster);
		} else if (IsAnyOf(monster.type().type, MT_NSCAV, MT_BSCAV, MT_WSCAV, MT_YSCAV, MT_GRAVEDIG)) {
			monster.goal = MonsterGoal::Normal;
			monster.goalVar1 = 0;
			monster.goalVar2 = 0;
		}
		if (monster.mode != MonsterMode::Petrified) {
			StartMonsterGotHit(monster);
		}
	}
}

void M_StartHit(Monster &monster, const Player &player, int dam, bool playSound)
{
	if (gbIsClosedRealm && dam > 0)
		GetRealmClient().RecordMonsterDamage(monster, dam, &player == MyPlayer);

	monster.tag(player);
	if (dam > 0 && IsCrypt4SanctuaryTrioMember(monster)) {
		WakeCrypt4SanctuaryTrio(monster, static_cast<int>(player.getId()));
	}
	if (dam > 0 && IsMonsterPatrolling(monster.getId())) {
		NotifyReliquaryPatrolAggro(monster.getId(), static_cast<int>(player.getId()));
	}
	if (dam > 0 && monster.uniqueType == UniqueMonsterType::Defiler) {
		WakeDefiler(monster);
	}
	if (IsHardHit(monster, dam)) {
		monster.enemy = player.getId();
		monster.enemyPosition = player.position.future;
		monster.flags &= ~MFLAG_TARGETS_MONSTER;
		if (monster.mode != MonsterMode::Petrified) {
			monster.direction = GetMonsterDirection(monster);
		}
	}

	M_StartHit(monster, dam, playSound);
}

void MonsterDeath(Monster &monster, Direction md, bool sendmsg, const Player *killer)
{
	if (!gbIsClosedRealm && !monster.isPlayerMinion())
		AddPlrMonstExper(monster.level(sgGameInitInfo.nDifficulty), monster.exp(sgGameInitInfo.nDifficulty), monster.whoHit);

	MonsterKillCounts[monster.type().type]++;
	monster.hitPoints = 0;
	monster.flags &= ~MFLAG_HIDDEN;
	SetRndSeed(monster.rndItemSeed);

	if (IsCrypt4SanctuaryTrioMember(monster)) {
		WakeCrypt4SanctuaryTrio(monster, killer != nullptr ? static_cast<int>(killer->getId()) : -1);
	}
	if (IsMonsterPatrolling(monster.getId())) {
		NotifyReliquaryPatrolAggro(monster.getId(), killer != nullptr ? static_cast<int>(killer->getId()) : -1);
	}

	const bool killDispatchedToRealm = SpawnLoot(monster, sendmsg, killer);
	if (gbIsClosedRealm) {
		// Wave 2 Co-Op XP Gate:
		// - When MyPlayer dispatched OP_MONSTER_DROP_REQ (killDispatchedToRealm == true),
		//   local XP is deferred into RealmClient::PumpAsyncRealmReplies() and awarded ONLY
		//   when Server confirms OP_MONSTER_DROP_RESP with status == OK.
		// - In legitimate 2P+ co-op where another active peer on currlevel dealt the killing blow
		//   (single-owner OP_MONSTER_DROP_REQ), award Peer B's split XP only when MyPlayer
		//   genuinely dealt local damage to this monster (localPlayerDamaged && mWhoHit).
		if (!killDispatchedToRealm && !monster.isPlayerMinion()
		    && GetRealmClient().ShouldGrantCoopAssistXp(monster, killer)) {
			AddPlrMonstExper(monster.level(sgGameInitInfo.nDifficulty), monster.exp(sgGameInitInfo.nDifficulty), monster.whoHit);
		}
		GetRealmClient().ResetMonsterCombatSlot(monster.getId());
	}

	if (monster.type().type == MT_DIABLO)
		DiabloDeath(monster, true);
	else
		PlayEffect(monster, MonsterSound::Death);

	if (monster.mode != MonsterMode::Petrified) {
		if (monster.type().type == MT_GOLEM)
			md = Direction::South;
		NewMonsterAnim(monster, MonsterGraphic::Death, md, gGameLogicStep < GameLogicStep::ProcessMonsters ? AnimationDistributionFlags::ProcessAnimationPending : AnimationDistributionFlags::None);
		monster.mode = MonsterMode::Death;
	} else if (monster.isUnique() || monster.isObsidianBalrogGuard() || monster.isVenomfletchGuard()) {
		AddUnLight(monster.lightId);
	}
	monster.goal = MonsterGoal::None;
	monster.var1 = 0;
	monster.position.tile = monster.position.old;
	monster.position.future = monster.position.old;
	M_ClearSquares(monster);
	dMonster[monster.position.tile.x][monster.position.tile.y] = monster.getId() + 1;
	CheckQuestKill(monster, sendmsg);
	M_FallenFear(monster.position.tile);
	if (IsAnyOf(monster.type().type, MT_NACID, MT_RACID, MT_BACID, MT_XACID, MT_SPIDLORD, MT_ARACHNON, MT_HORKSPWN))
		AddMissile(monster.position.tile, { 0, 0 }, Direction::South, MissileID::AcidPuddle, TARGET_PLAYERS, monster.getId(), monster.intelligence + 1, 0);
}

void StartMonsterDeath(Monster &monster, const Player &player, bool sendmsg)
{
	monster.tag(player);
	Direction md = GetDirection(monster.position.tile, player.position.tile);
	MonsterDeath(monster, md, sendmsg, &player);
}

void KillMyGolem()
{
	Monster &golem = Monsters[MyPlayerId];
	delta_kill_monster(golem, golem.position.tile, *MyPlayer);
	NetSendCmdLoc(MyPlayerId, false, CMD_KILLGOLEM, golem.position.tile);
	M_StartKill(golem, *MyPlayer);
}

void M_StartKill(Monster &monster, const Player &player)
{
	StartMonsterDeath(monster, player, true);
}

void M_SyncStartKill(Monster &monster, Point position, const Player &player)
{
	if (monster.hitPoints == 0 || monster.mode == MonsterMode::Death) {
		return;
	}

	if (dMonster[position.x][position.y] == 0) {
		M_ClearSquares(monster);
		monster.position.tile = position;
		monster.position.old = position;
	}

	StartMonsterDeath(monster, player, false);
}

void M_UpdateRelations(const Monster &monster)
{
	if (monster.hasLeashedMinions())
		ReleaseMinions(monster);

	ShrinkLeaderPacksize(monster);
}

void DoEnding()
{
	if (gbIsMultiplayer) {
		SNetLeaveGame(LEAVE_ENDING);
	}

	music_stop();

	if (gbIsMultiplayer) {
		SDL_Delay(1000);
	}

	if (gbIsSpawn)
		return;

	switch (MyPlayer->_pClass) {
	case HeroClass::Sorcerer:
	case HeroClass::Monk:
		play_movie("gendata\\diabvic1.smk", false);
		break;
	case HeroClass::Warrior:
		play_movie("gendata\\diabvic2.smk", false);
		break;
	default:
		play_movie("gendata\\diabvic3.smk", false);
		break;
	}
	play_movie("gendata\\diabend.smk", false);

	bool bMusicOn = gbMusicOn;
	gbMusicOn = true;

	int musicVolume = sound_get_or_set_music_volume(1);
	sound_get_or_set_music_volume(0);

	music_start(TMUSIC_CATACOMBS);
	loop_movie = true;
	play_movie("gendata\\loopdend.smk", true);
	loop_movie = false;
	music_stop();

	sound_get_or_set_music_volume(musicVolume);
	gbMusicOn = bMusicOn;
}

void PrepDoEnding()
{
	gbSoundOn = sgbSaveSoundOn;
	gbRunGame = false;
	MyPlayerIsDead = false;
	cineflag = true;

	Player &myPlayer = *MyPlayer;

	myPlayer.pDiabloKillLevel = std::max(myPlayer.pDiabloKillLevel, static_cast<uint8_t>(sgGameInitInfo.nDifficulty + 1));
	if (gbIsClosedRealm) {
		GetRealmClient().SealLocalPlayerGuardStats();
	}

	for (Player &player : Players) {
		player._pmode = PM_QUIT;
		player._pInvincible = true;
		if (gbIsMultiplayer) {
			if (player._pHitPoints >> 6 == 0)
				player._pHitPoints = 64;
			if (player._pMana >> 6 == 0)
				player._pMana = 64;
		}
	}
}

bool Walk(Monster &monster, Direction md)
{
	if (!DirOK(monster, md)) {
		return false;
	}

	switch (md) {
	case Direction::North:
		WalkNorthwards(monster, -1, -1, Direction::North);
		break;
	case Direction::NorthEast:
		WalkNorthwards(monster, 0, -1, Direction::NorthEast);
		break;
	case Direction::East:
		WalkSideways(monster, -32, -16, 1, -1, 1, 0, Direction::East);
		break;
	case Direction::SouthEast:
		WalkSouthwards(monster, -32, -16, 1, 0, Direction::SouthEast);
		break;
	case Direction::South:
		WalkSouthwards(monster, 0, -32, 1, 1, Direction::South);
		break;
	case Direction::SouthWest:
		WalkSouthwards(monster, 32, -16, 0, 1, Direction::SouthWest);
		break;
	case Direction::West:
		WalkSideways(monster, 32, -16, -1, 1, 0, 1, Direction::West);
		break;
	case Direction::NorthWest:
		WalkNorthwards(monster, -1, 0, Direction::NorthWest);
		break;
	case Direction::NoDirection:
		break;
	}
	return true;
}

void GolumAi(Monster &golem)
{
	if (golem.position.tile.x == 1 && golem.position.tile.y == 0) {
		return;
	}

	if (IsAnyOf(golem.mode, MonsterMode::Death, MonsterMode::SpecialStand) || golem.isWalking()) {
		return;
	}

	if ((golem.flags & MFLAG_TARGETS_MONSTER) == 0)
		UpdateEnemy(golem);

	if (golem.mode == MonsterMode::MeleeAttack) {
		return;
	}

	if ((golem.flags & MFLAG_NO_ENEMY) == 0) {
		auto &enemy = Monsters[golem.enemy];
		int mex = golem.position.tile.x - enemy.position.future.x;
		int mey = golem.position.tile.y - enemy.position.future.y;
		golem.direction = GetDirection(golem.position.tile, enemy.position.tile);
		if (abs(mex) < 2 && abs(mey) < 2) {
			golem.enemyPosition = enemy.position.tile;
			if (enemy.activeForTicks == 0) {
				enemy.activeForTicks = UINT8_MAX;
				enemy.position.last = golem.position.tile;
				for (int j = 0; j < 5; j++) {
					for (int k = 0; k < 5; k++) {
						int mx = golem.position.tile.x + k - 2;
						int my = golem.position.tile.y + j - 2;
						if (!InDungeonBounds({ mx, my }))
							continue;
						int enemyId = dMonster[mx][my];
						if (enemyId > 0)
							Monsters[enemyId - 1].activeForTicks = UINT8_MAX;
					}
				}
			}
			StartAttack(golem);
			return;
		}
		if (AiPlanPath(golem))
			return;
	}

	golem.pathCount++;
	if (golem.pathCount > 8)
		golem.pathCount = 5;

	if (RandomWalk(golem, Players[golem.getId()]._pdir))
		return;

	Direction md = Left(golem.direction);
	for (int j = 0; j < 8; j++) {
		md = Right(md);
		if (Walk(golem, md)) {
			break;
		}
	}
}

void DeleteMonsterList()
{
	for (int i = 0; i < MAX_PLRS; i++) {
		auto &golem = Monsters[i];
		if (!golem.isInvalid)
			continue;

		golem.position.tile = GolemHoldingCell;
		golem.position.future = { 0, 0 };
		golem.position.old = { 0, 0 };
		golem.isInvalid = false;
	}

	for (size_t i = MAX_PLRS; i < ActiveMonsterCount;) {
		if (Monsters[ActiveMonsters[i]].isInvalid) {
			if (pcursmonst == ActiveMonsters[i]) // Unselect monster if player highlighted it
				pcursmonst = -1;
			DeleteMonster(i);
		} else {
			i++;
		}
	}
}

void ProcessMonsters()
{
	DeleteMonsterList();
	ProcessReliquaryPatrols();

	assert(ActiveMonsterCount <= MaxMonsters);
	for (size_t i = 0; i < ActiveMonsterCount; i++) {
		Monster &monster = Monsters[ActiveMonsters[i]];
		FollowTheLeader(monster);
		if (gbIsMultiplayer) {
			SetRndSeed(monster.aiSeed);
			monster.aiSeed = AdvanceRndSeed();
		}
		if (monster.hitPoints < monster.maxHitPoints && monster.hitPoints >> 6 > 0) {
			if (monster.level(sgGameInitInfo.nDifficulty) > 1) {
				monster.hitPoints += monster.level(sgGameInitInfo.nDifficulty) / 2;
			} else {
				monster.hitPoints += monster.level(sgGameInitInfo.nDifficulty);
			}
			monster.hitPoints = std::min(monster.hitPoints, monster.maxHitPoints); // prevent going over max HP with part of a single regen tick
		}

		if (IsTileVisible(monster.position.tile) && monster.activeForTicks == 0) {
			if (monster.type().type == MT_CLEAVER) {
				PlaySfxLoc(USFX_CLEAVER, monster.position.tile);
			}
			if (monster.type().type == MT_NAKRUL) {
				if (sgGameInitInfo.bCowQuest != 0) {
					PlaySfxLoc(USFX_NAKRUL6, monster.position.tile);
				} else {
					if (IsUberRoomOpened)
						PlaySfxLoc(USFX_NAKRUL4, monster.position.tile);
					else
						PlaySfxLoc(USFX_NAKRUL5, monster.position.tile);
				}
			}
			UpdateEnemy(monster);
		}

		if ((monster.flags & MFLAG_TARGETS_MONSTER) != 0) {
			assert(monster.enemy >= 0 && monster.enemy < MaxMonsters);
			// BUGFIX: enemy target may be dead at time of access, thus reading garbage data from `Monsters[monster.enemy].position.future`.
			monster.position.last = Monsters[monster.enemy].position.future;
			monster.enemyPosition = monster.position.last;
		} else {
			assert(monster.enemy >= 0 && monster.enemy < MAX_PLRS);
			Player &player = Players[monster.enemy];
			monster.enemyPosition = player.position.future;
			if (IsTileVisible(monster.position.tile)) {
				monster.activeForTicks = UINT8_MAX;
				monster.position.last = player.position.future;
			} else if (monster.activeForTicks != 0 && monster.type().type != MT_DIABLO && !monster.defilerAwakened) {
				monster.activeForTicks--;
			}
		}
		if (monster.uniqueType == UniqueMonsterType::Defiler) {
			UpdateDefilerAwareness(monster);
			if (monster.hitPoints > 0) {
				if (monster.defilerFirePuddleCooldown > 0)
					monster.defilerFirePuddleCooldown--;
				if (monster.guardianCooldown > 0)
					monster.guardianCooldown--;
			}
		}
		if (monster.hitPoints > 0) {
			if (monster.uniqueType == UniqueMonsterType::ArchWardenKellas) {
				if (monster.boneSpiritCooldown > 0)
					monster.boneSpiritCooldown--;
				if (monster.acidNovaCooldown > 0)
					monster.acidNovaCooldown--;
			} else if (IsReliquaryLevel(currlevel) && currlevel == kReliquaryLevel2 && monster.type().type == MT_BALROG) {
				if (monster.acidWallCooldown > 0)
					monster.acidWallCooldown--;
			}
		}
		if (IsCrypt4SanctuaryTrioMember(monster) && monster.activeForTicks == UINT8_MAX) {
			const int preferredPlayerId = ((monster.flags & MFLAG_TARGETS_MONSTER) == 0 && monster.enemy < Players.size())
			    ? static_cast<int>(monster.enemy)
			    : -1;
			WakeCrypt4SanctuaryTrio(monster, preferredPlayerId);
		}
		bool skipPlanPath = false;
		if (currlevel == 24 && !setlevel) {
			if (monster.isObsidianBalrogGuard() || monster.isVenomfletchGuard()) {
				const Monster *andariel = FindLivingAndarielOnCrypt4();
				if (andariel != nullptr
				    && andariel->activeForTicks > 0
				    && !monster.isInvalid
				    && (monster.hitPoints >> 6) > 0
				    && monster.mode != MonsterMode::Death
				    && monster.mode != MonsterMode::Petrified) {
					monster.activeForTicks = UINT8_MAX;
					if ((monster.flags & MFLAG_NO_ENEMY) != 0) {
						int targetPlayerId = -1;
						if ((andariel->flags & (MFLAG_TARGETS_MONSTER | MFLAG_NO_ENEMY)) == 0
						    && andariel->enemy < Players.size()
						    && IsLivingPlayerOnActiveLevel(Players[andariel->enemy])) {
							targetPlayerId = static_cast<int>(andariel->enemy);
						} else {
							targetPlayerId = FindClosestLivingPlayerOnActiveLevel(monster.position.tile);
						}
						if (targetPlayerId >= 0) {
							const Player &targetPlayer = Players[targetPlayerId];
							monster.flags &= ~(MFLAG_TARGETS_MONSTER | MFLAG_NO_ENEMY);
							monster.enemy = static_cast<uint8_t>(targetPlayerId);
							monster.enemyPosition = targetPlayer.position.future;
							monster.position.last = targetPlayer.position.future;
						}
					}
				}
				if (monster.isObsidianBalrogGuard()) {
					bool hasTier1Threat = false;
					ApplyMalakorBodyguardTarget(monster, andariel, hasTier1Threat);
					if (andariel != nullptr && !hasTier1Threat
					    && ChebyshevDistance(monster.position.tile, andariel->position.tile) >= 6
					    && ChebyshevDistance(monster.enemyPosition, andariel->position.tile) > 6) {
						skipPlanPath = true;
					}
				} else {
					ApplyVenomfletchBacklineTarget(monster, andariel);
					if (andariel != nullptr
					    && ChebyshevDistance(monster.position.tile, andariel->position.tile) > 9) {
						skipPlanPath = true;
					}
				}
			}
		}
		if (IsMonsterPatrolling(ActiveMonsters[i])) {
			UpdateModeStance(monster);
		} else {
			while (true) {
				if (skipPlanPath || (monster.flags & MFLAG_SEARCH) == 0 || !AiPlanPath(monster)) {
					AiProc[static_cast<int8_t>(monster.ai)](monster);
				}

				if (!UpdateModeStance(monster))
					break;

				GroupUnity(monster);
			}
		}
		if (monster.mode != MonsterMode::Petrified && (monster.flags & MFLAG_ALLOW_SPECIAL) == 0) {
			monster.animInfo.processAnimation((monster.flags & MFLAG_LOCK_ANIMATION) != 0);
		}
	}

	DeleteMonsterList();
}

void FreeMonsters()
{
	for (CMonster &monsterType : LevelMonsterTypes) {
		monsterType.animData = nullptr;
		for (AnimStruct &animData : monsterType.anims) {
			animData.sprites = std::nullopt;
		}

		for (auto &variants : monsterType.sounds) {
			for (auto &sound : variants) {
				sound = nullptr;
			}
		}
	}
}

bool DirOK(const Monster &monster, Direction mdir)
{
	Point position = monster.position.tile;
	Point futurePosition = position + mdir;
	if (!IsRelativeMoveOK(monster, position, mdir))
		return false;
	if (currlevel == 24 && !setlevel) {
		if (monster.isObsidianBalrogGuard()) {
			if (const Monster *andariel = FindLivingAndarielOnCrypt4();
			    andariel != nullptr && !HasTier1MeleeThreatOnAndariel(andariel->position.tile)) {
				const int curDist = ChebyshevDistance(position, andariel->position.tile);
				const int nextDist = ChebyshevDistance(futurePosition, andariel->position.tile);
				if (nextDist > 6 && nextDist >= curDist)
					return false;
			}
		} else if (monster.isVenomfletchGuard()) {
			if (const Monster *andariel = FindLivingAndarielOnCrypt4(); andariel != nullptr) {
				const int curDist = ChebyshevDistance(position, andariel->position.tile);
				const int nextDist = ChebyshevDistance(futurePosition, andariel->position.tile);
				if (nextDist > 10 && nextDist >= curDist)
					return false;
			}
		}
	}
	if (IsReliquaryLevel(currlevel) && currlevel == kReliquaryLevel2 && monster.type().type == MT_BALROG
	    && gReliquaryAstralPitAnchor.valid && !gReliquaryAstralPitAnchor.unlocked) {
		const ReliquaryAstralPitAnchor &pit = gReliquaryAstralPitAnchor;
		if (futurePosition.x < pit.pitBoundsMin.x || futurePosition.x > pit.pitBoundsMax.x
		    || futurePosition.y < pit.pitBoundsMin.y || futurePosition.y > pit.pitBoundsMax.y) {
			return false;
		}
	}
	if (monster.leaderRelation == LeaderRelation::Leashed) {
		return futurePosition.WalkingDistance(monster.getLeader()->position.future) < 4;
	}
	if (!monster.hasLeashedMinions())
		return true;
	int mcount = 0;
	for (int x = futurePosition.x - 3; x <= futurePosition.x + 3; x++) {
		for (int y = futurePosition.y - 3; y <= futurePosition.y + 3; y++) {
			if (!InDungeonBounds({ x, y }))
				continue;
			Monster *minion = FindMonsterAtPosition({ x, y }, true);
			if (minion == nullptr)
				continue;

			if (minion->leaderRelation == LeaderRelation::Leashed && minion->getLeader() == &monster) {
				mcount++;
			}
		}
	}
	return mcount == monster.packSize;
}

bool PosOkMissile(Point position)
{
	return !TileHasAny(dPiece[position.x][position.y], TileProperties::BlockMissile);
}

bool LineClearMissile(Point startPoint, Point endPoint)
{
	return LineClear(PosOkMissile, startPoint, endPoint);
}

bool LineClear(tl::function_ref<bool(Point)> clear, Point startPoint, Point endPoint)
{
	Point position = startPoint;

	int dx = endPoint.x - position.x;
	int dy = endPoint.y - position.y;
	if (abs(dx) > abs(dy)) {
		if (dx < 0) {
			std::swap(position, endPoint);
			dx = -dx;
			dy = -dy;
		}
		int d;
		int yincD;
		int dincD;
		int dincH;
		if (dy > 0) {
			d = 2 * dy - dx;
			dincD = 2 * dy;
			dincH = 2 * (dy - dx);
			yincD = 1;
		} else {
			d = 2 * dy + dx;
			dincD = 2 * dy;
			dincH = 2 * (dx + dy);
			yincD = -1;
		}
		bool done = false;
		while (!done && position != endPoint) {
			if ((d <= 0) ^ (yincD < 0)) {
				d += dincD;
			} else {
				d += dincH;
				position.y += yincD;
			}
			position.x++;
			done = position != startPoint && !clear(position);
		}
	} else {
		if (dy < 0) {
			std::swap(position, endPoint);
			dy = -dy;
			dx = -dx;
		}
		int d;
		int xincD;
		int dincD;
		int dincH;
		if (dx > 0) {
			d = 2 * dx - dy;
			dincD = 2 * dx;
			dincH = 2 * (dx - dy);
			xincD = 1;
		} else {
			d = 2 * dx + dy;
			dincD = 2 * dx;
			dincH = 2 * (dy + dx);
			xincD = -1;
		}
		bool done = false;
		while (!done && position != endPoint) {
			if ((d <= 0) ^ (xincD < 0)) {
				d += dincD;
			} else {
				d += dincH;
				position.x += xincD;
			}
			position.y++;
			done = position != startPoint && !clear(position);
		}
	}
	return position == endPoint;
}

void SyncMonsterAnim(Monster &monster)
{
#ifdef _DEBUG
	// fix for saves with debug monsters having type originally not on the level
	CMonster &monsterType = LevelMonsterTypes[monster.levelType];
	if (monsterType.data == nullptr) {
		InitMonsterGFX(monsterType);
		monsterType.corpseId = 1;
	}
#endif
	if (monster.isUnique() || monster.isObsidianBalrogGuard() || monster.isVenomfletchGuard()) {
		InitTRNForUniqueMonster(monster);
	}
	MonsterGraphic graphic = MonsterGraphic::Stand;

	switch (monster.getVisualMonsterMode()) {
	case MonsterMode::Stand:
	case MonsterMode::Delay:
	case MonsterMode::Talk:
		break;
	case MonsterMode::MoveNorthwards:
	case MonsterMode::MoveSouthwards:
	case MonsterMode::MoveSideways:
		graphic = MonsterGraphic::Walk;
		break;
	case MonsterMode::MeleeAttack:
	case MonsterMode::RangedAttack:
		graphic = MonsterGraphic::Attack;
		break;
	case MonsterMode::HitRecovery:
		graphic = MonsterGraphic::GotHit;
		break;
	case MonsterMode::Death:
		graphic = MonsterGraphic::Death;
		break;
	case MonsterMode::SpecialMeleeAttack:
	case MonsterMode::FadeIn:
	case MonsterMode::FadeOut:
	case MonsterMode::SpecialStand:
	case MonsterMode::SpecialRangedAttack:
	case MonsterMode::Heal:
		graphic = MonsterGraphic::Special;
		break;
	case MonsterMode::Charge:
		graphic = MonsterGraphic::Attack;
		monster.animInfo.currentFrame = 0;
		break;
	default:
		monster.animInfo.currentFrame = 0;
		break;
	}

	monster.changeAnimationData(graphic);
}

void M_FallenFear(Point position)
{
	const Rectangle fearArea = Rectangle { position, 4 };
	for (const Point tile : PointsInRectangle(fearArea)) {
		if (!InDungeonBounds(tile))
			continue;
		int m = dMonster[tile.x][tile.y];
		if (m == 0)
			continue;
		Monster &monster = Monsters[abs(m) - 1];
		if (monster.ai != MonsterAIID::Fallen || monster.hitPoints >> 6 <= 0)
			continue;

		int runDistance = std::max((8 - monster.data().level), 2);
		monster.goal = MonsterGoal::Retreat;
		monster.goalVar1 = runDistance;
		monster.goalVar2 = static_cast<int>(GetDirection(position, monster.position.tile));
	}
}

void PrintMonstHistory(int mt)
{
	if (*sgOptions.Gameplay.showMonsterType) {
		AddPanelString(fmt::format(fmt::runtime(_("Type: {:s}  Kills: {:d}")), GetMonsterTypeText(MonstersData[mt]), MonsterKillCounts[mt]));
	} else {
		AddPanelString(fmt::format(fmt::runtime(_("Total kills: {:d}")), MonsterKillCounts[mt]));
	}

	if (MonsterKillCounts[mt] >= 30) {
		int minHP = MonstersData[mt].hitPointsMinimum;
		int maxHP = MonstersData[mt].hitPointsMaximum;
		if (!gbIsHellfire && mt == MT_DIABLO) {
			minHP /= 2;
			maxHP /= 2;
		}
		if (!gbIsMultiplayer) {
			minHP /= 2;
			maxHP /= 2;
		}
		if (minHP < 1)
			minHP = 1;
		if (maxHP < 1)
			maxHP = 1;

		int hpBonusNightmare = 100;
		int hpBonusHell = 200;
		if (gbIsHellfire) {
			hpBonusNightmare = (!gbIsMultiplayer ? 50 : 100);
			hpBonusHell = (!gbIsMultiplayer ? 100 : 200);
		}
		if (sgGameInitInfo.nDifficulty == DIFF_NIGHTMARE) {
			minHP = 3 * minHP + hpBonusNightmare;
			maxHP = 3 * maxHP + hpBonusNightmare;
		} else if (sgGameInitInfo.nDifficulty == DIFF_HELL) {
			minHP = 4 * minHP + hpBonusHell;
			maxHP = 4 * maxHP + hpBonusHell;
		} else if (sgGameInitInfo.nDifficulty == DIFF_TORMENT) {
			minHP = ((4 * minHP + hpBonusHell) * 130) / 100;
			maxHP = ((4 * maxHP + hpBonusHell) * 130) / 100;
		}
		AddPanelString(fmt::format(fmt::runtime(_("Hit Points: {:d}-{:d}")), minHP, maxHP));
	}
	if (MonsterKillCounts[mt] >= 15) {
		int res = IsNoneOf(sgGameInitInfo.nDifficulty, DIFF_HELL, DIFF_TORMENT) ? MonstersData[mt].resistance : MonstersData[mt].resistanceHell;
		if ((res & (RESIST_MAGIC | RESIST_FIRE | RESIST_LIGHTNING | IMMUNE_MAGIC | IMMUNE_FIRE | IMMUNE_LIGHTNING)) == 0) {
			AddPanelString(_("No magic resistance"));
		} else {
			if ((res & (RESIST_MAGIC | RESIST_FIRE | RESIST_LIGHTNING)) != 0) {
				std::string resists = std::string(_("Resists:"));
				if ((res & RESIST_MAGIC) != 0)
					AppendStrView(resists, _(" Magic"));
				if ((res & RESIST_FIRE) != 0)
					AppendStrView(resists, _(" Fire"));
				if ((res & RESIST_LIGHTNING) != 0)
					AppendStrView(resists, _(" Lightning"));
				AddPanelString(resists);
			}
			if ((res & (IMMUNE_MAGIC | IMMUNE_FIRE | IMMUNE_LIGHTNING)) != 0) {
				std::string immune = std::string(_("Immune:"));
				if ((res & IMMUNE_MAGIC) != 0)
					AppendStrView(immune, _(" Magic"));
				if ((res & IMMUNE_FIRE) != 0)
					AppendStrView(immune, _(" Fire"));
				if ((res & IMMUNE_LIGHTNING) != 0)
					AppendStrView(immune, _(" Lightning"));
				AddPanelString(immune);
			}
		}
	}
}

void PrintUniqueHistory()
{
	auto &monster = Monsters[pcursmonst];
	if (*sgOptions.Gameplay.showMonsterType) {
		AddPanelString(fmt::format(fmt::runtime(_("Type: {:s}")), GetMonsterTypeText(monster.data())));
	}

	int res = monster.resistance & (RESIST_MAGIC | RESIST_FIRE | RESIST_LIGHTNING | IMMUNE_MAGIC | IMMUNE_FIRE | IMMUNE_LIGHTNING);
	if (res == 0) {
		AddPanelString(_("No resistances"));
		AddPanelString(_("No Immunities"));
	} else {
		if ((res & (RESIST_MAGIC | RESIST_FIRE | RESIST_LIGHTNING)) != 0)
			AddPanelString(_("Some Magic Resistances"));
		else
			AddPanelString(_("No resistances"));
		if ((res & (IMMUNE_MAGIC | IMMUNE_FIRE | IMMUNE_LIGHTNING)) != 0) {
			AddPanelString(_("Some Magic Immunities"));
		} else {
			AddPanelString(_("No Immunities"));
		}
	}
}

void PlayEffect(Monster &monster, MonsterSound mode)
{
	if (MyPlayer->pLvlLoad != 0) {
		return;
	}

	int sndIdx = GenerateRnd(2);
	if (!gbSndInited || !gbSoundOn || gbBufferMsgs != 0) {
		return;
	}

	TSnd *snd = monster.type().sounds[static_cast<size_t>(mode)][sndIdx].get();
	if (snd == nullptr || (mode == MonsterSound::Special && snd->isPlaying())) {
		return;
	}

	int lVolume = 0;
	int lPan = 0;
	if (!CalculateSoundPosition(monster.position.tile, &lVolume, &lPan))
		return;

	if (mode == MonsterSound::Attack
	    && monster.mode == MonsterMode::RangedAttack
	    && static_cast<MissileID>(monster.var1) == MissileID::Arrow) {
		bool throttled = false;
		TSnd *bowSnd = TryAcquireMonsterBowSfx(lVolume, throttled);
		if (throttled) {
			return;
		}
		if (bowSnd != nullptr) {
			snd = bowSnd;
		}
	}

	if (gbRunGame) {
		UpdateSoundEnvironment(currlevel == 0 ? DTYPE_TOWN : leveltype);
	}

	const Point playerPos = (gbRunGame && MyPlayer != nullptr) ? Point { MyPlayer->position.tile } : Point { 0, 0 };
	const Point monsterPos { monster.position.tile };
	const Displacement delta = (gbRunGame && MyPlayer != nullptr) ? (monsterPos - playerPos) : Displacement { 0, 0 };
	const bool applyReverb = gbRunGame && currlevel != 0;
	const int tileDist = std::max(std::abs(delta.deltaX), std::abs(delta.deltaY));
	const bool isOccluded = gbRunGame && currlevel != 0 && leveltype != DTYPE_TOWN && MyPlayer != nullptr
	    && tileDist > 4
	    && !LineClear([playerPos, monsterPos](Point pt) {
		       if (pt == playerPos || pt == monsterPos || !InDungeonBounds(pt))
			       return true;
		       return !TileHasAny(dPiece[pt.x][pt.y], TileProperties::BlockLight);
	       },
	        playerPos, monsterPos);

	snd_play_snd_ex(snd, lVolume, lPan, delta.deltaX, delta.deltaY, true, applyReverb, isOccluded, monsterPos.x, monsterPos.y);
}

void MissToMonst(Missile &missile, Point position)
{
	int monsterId = missile._misource;

	assert(static_cast<size_t>(monsterId) < MaxMonsters);
	auto &monster = Monsters[monsterId];

	Point oldPosition = missile.position.tile;
	dMonster[position.x][position.y] = monsterId + 1;
	monster.direction = static_cast<Direction>(missile._mimfnum);
	monster.position.tile = position;
	M_StartStand(monster, monster.direction);
	M_StartHit(monster, 0);

	if (monster.type().type == MT_GLOOM)
		return;

	if ((monster.flags & MFLAG_TARGETS_MONSTER) == 0) {
		if (dPlayer[oldPosition.x][oldPosition.y] <= 0)
			return;

		int pnum = dPlayer[oldPosition.x][oldPosition.y] - 1;
		Player &player = Players[pnum];
		MonsterAttackPlayer(monster, player, 500, monster.minDamageSpecial, monster.maxDamageSpecial);

		if (IsAnyOf(monster.type().type, MT_NSNAKE, MT_RSNAKE, MT_BSNAKE, MT_GSNAKE))
			return;

		if (player._pmode != PM_GOTHIT && player._pmode != PM_DEATH)
			StartPlrHit(player, 0, true);
		Point newPosition = oldPosition + monster.direction;
		if (PosOkPlayer(player, newPosition)) {
			player.position.tile = newPosition;
			FixPlayerLocation(player, player._pdir);
			FixPlrWalkTags(player);
			dPlayer[newPosition.x][newPosition.y] = pnum + 1;
			SetPlayerOld(player);
		}
		return;
	}

	Monster *target = FindMonsterAtPosition(oldPosition, true);

	if (target == nullptr)
		return;

	MonsterAttackMonster(monster, *target, 500, monster.minDamageSpecial, monster.maxDamageSpecial);

	if (IsAnyOf(monster.type().type, MT_NSNAKE, MT_RSNAKE, MT_BSNAKE, MT_GSNAKE))
		return;

	Point newPosition = oldPosition + monster.direction;
	if (IsTileAvailable(*target, newPosition)) {
		monsterId = dMonster[oldPosition.x][oldPosition.y];
		dMonster[newPosition.x][newPosition.y] = monsterId;
		dMonster[oldPosition.x][oldPosition.y] = 0;
		monsterId--;
		monster.position.tile = newPosition;
		monster.position.future = newPosition;
	}
}

Monster *FindMonsterAtPosition(Point position, bool ignoreMovingMonsters)
{
	if (!InDungeonBounds(position)) {
		return nullptr;
	}

	auto monsterId = dMonster[position.x][position.y];

	if (monsterId == 0 || (ignoreMovingMonsters && monsterId < 0)) {
		// nothing at this position, return a nullptr
		return nullptr;
	}

	return &Monsters[abs(monsterId) - 1];
}

Monster *FindUniqueMonster(UniqueMonsterType monsterType)
{
	for (size_t i = 0; i < ActiveMonsterCount; i++) {
		int monsterId = ActiveMonsters[i];
		auto &monster = Monsters[monsterId];
		if (monster.uniqueType == monsterType)
			return &monster;
	}
	return nullptr;
}

bool IsTileAvailable(const Monster &monster, Point position)
{
	if (!IsTileAvailable(position))
		return false;

	return IsTileSafe(monster, position);
}

bool IsSkel(_monster_id mt)
{
	return std::find(std::begin(SkeletonTypes), std::end(SkeletonTypes), mt) != std::end(SkeletonTypes);
}

bool IsGoat(_monster_id mt)
{
	return IsAnyOf(mt,
	    MT_NGOATMC, MT_BGOATMC, MT_RGOATMC, MT_GGOATMC,
	    MT_NGOATBW, MT_BGOATBW, MT_RGOATBW, MT_GGOATBW);
}

void ActivateSkeleton(Monster &monster, Point position)
{
	if (IsTileAvailable(position)) {
		ActivateSpawn(monster, position, Direction::SouthWest);
		return;
	}

	constexpr std::array<Direction, 8> spawnDirections {
		Direction::North, Direction::NorthEast, Direction::East, Direction::NorthWest, Direction::SouthEast, Direction::West, Direction::SouthWest, Direction::South
	};
	std::bitset<8> spawnOk;

	for (size_t i = 0; i < spawnDirections.size(); i++) {
		if (IsTileAvailable(position + spawnDirections[i]))
			spawnOk.set(i);
	}
	if (spawnOk.none())
		return;

	// this is used in the following loop to find the nth set bit.
	int spawnChoice = GenerateRnd(15) % spawnOk.count();

	for (size_t i = 0; i < spawnOk.size(); i++) {
		if (!spawnOk.test(i))
			continue;

		if (spawnChoice > 0) {
			spawnChoice--;
			continue;
		}

		ActivateSpawn(monster, position + spawnDirections[i], Opposite(spawnDirections[i]));
		return;
	}
}

Monster *PreSpawnSkeleton()
{
	Monster *skeleton = AddSkeleton({ 0, 0 }, Direction::South, false);
	if (skeleton != nullptr)
		M_StartStand(*skeleton, Direction::South);

	return skeleton;
}

void TalktoMonster(Player &player, Monster &monster)
{
	if (&player == MyPlayer)
		monster.mode = MonsterMode::Talk;

	if (monster.uniqueType == UniqueMonsterType::SnotSpill
	    && Quests[Q_LTBANNER].IsAvailable() && Quests[Q_LTBANNER]._qvar1 == 2) {
		if (RemoveInventoryItemById(player, IDI_BANNER)) {
			Quests[Q_LTBANNER]._qactive = QUEST_DONE;
			monster.talkMsg = TEXT_BANNER12;
			monster.goal = MonsterGoal::Inquiring;
			NetSendCmdQuest(true, Quests[Q_LTBANNER]);
		}
	}
	if (monster.uniqueType == UniqueMonsterType::Lachdan
	    && Quests[Q_VEIL].IsAvailable() && monster.talkMsg >= TEXT_VEIL9) {
		if (RemoveInventoryItemById(player, IDI_GLDNELIX) && (monster.flags & MFLAG_QUEST_COMPLETE) == 0) {
			monster.talkMsg = TEXT_VEIL11;
			monster.goal = MonsterGoal::Inquiring;
			monster.flags |= MFLAG_QUEST_COMPLETE;
			if (MyPlayer == &player) {
				if (!gbIsClosedRealm)
					SpawnUnique(UITEM_STEELVEIL, monster.position.tile + Direction::South);
				Quests[Q_VEIL]._qvar2 = QS_VEIL_ITEM_SPAWNED;
				NetSendCmdQuest(true, Quests[Q_VEIL]);
			}
		}
	}
	if (monster.uniqueType == UniqueMonsterType::Zhar
	    && monster.talkMsg == TEXT_ZHAR1
	    && (monster.flags & MFLAG_QUEST_COMPLETE) == 0) {
		if (MyPlayer == &player) {
			Quests[Q_ZHAR]._qactive = QUEST_ACTIVE;
			Quests[Q_ZHAR]._qlog = true;
			Quests[Q_ZHAR]._qvar1 = QS_ZHAR_ITEM_SPAWNED;
			if (!gbIsClosedRealm)
				CreateTypeItem(monster.position.tile + Displacement { 1, 1 }, false, ItemType::Misc, IMISC_BOOK, false, false, true);
			monster.flags |= MFLAG_QUEST_COMPLETE;
			NetSendCmdQuest(true, Quests[Q_ZHAR]);
		}
	}

	if (monster.uniqueType == UniqueMonsterType::Garbud && MyPlayer == &player) {
		if (monster.talkMsg == TEXT_GARBUD1) {
			Quests[Q_GARBUD]._qactive = QUEST_ACTIVE;
			Quests[Q_GARBUD]._qlog = true;
			NetSendCmdQuest(true, Quests[Q_GARBUD]);
		}
		if (monster.talkMsg == TEXT_GARBUD2 && (monster.flags & MFLAG_QUEST_COMPLETE) == 0) {
			if (!gbIsClosedRealm)
				SpawnItem(monster, monster.position.tile + Displacement { 1, 1 }, false, true);
			monster.flags |= MFLAG_QUEST_COMPLETE;
			Quests[Q_GARBUD]._qvar1 = QS_GHARBAD_FIRST_ITEM_SPAWNED;
			NetSendCmdQuest(true, Quests[Q_GARBUD]);
		}
	}
}

void SpawnGolem(Player &player, Monster &golem, Point position, Missile &missile)
{
	dMonster[position.x][position.y] = golem.getId() + 1;
	golem.position.tile = position;
	golem.position.future = position;
	golem.position.old = position;
	golem.pathCount = 0;
	golem.maxHitPoints = 2 * (320 * missile._mispllvl + player._pMaxMana / 3);
	golem.hitPoints = golem.maxHitPoints;
	golem.armorClass = 25;
	golem.golemToHit = 5 * (missile._mispllvl + 8) + 2 * player._pLevel;
	golem.minDamage = 2 * (missile._mispllvl + 4);
	golem.maxDamage = 2 * (missile._mispllvl + 8);
	golem.flags |= MFLAG_GOLEM;
	StartSpecialStand(golem, Direction::South);
	UpdateEnemy(golem);
	if (&player == MyPlayer) {
		NetSendCmdGolem(
		    golem.position.tile.x,
		    golem.position.tile.y,
		    golem.direction,
		    golem.enemy,
		    golem.hitPoints,
		    GetLevelForMultiplayer(player));
	}
}

bool CanTalkToMonst(const Monster &monster)
{
	return IsAnyOf(monster.goal, MonsterGoal::Inquiring, MonsterGoal::Talking);
}

int encode_enemy(Monster &monster)
{
	if ((monster.flags & MFLAG_TARGETS_MONSTER) != 0)
		return monster.enemy + MAX_PLRS;

	return monster.enemy;
}

void decode_enemy(Monster &monster, int enemyId)
{
	if (enemyId < MAX_PLRS) {
		monster.flags &= ~MFLAG_TARGETS_MONSTER;
		monster.enemy = enemyId;
		monster.enemyPosition = Players[enemyId].position.future;
	} else {
		monster.flags |= MFLAG_TARGETS_MONSTER;
		enemyId -= MAX_PLRS;
		monster.enemy = enemyId;
		monster.enemyPosition = Monsters[enemyId].position.future;
	}
}

[[nodiscard]] size_t Monster::getId() const
{
	return std::distance<const Monster *>(&Monsters[0], this);
}

Monster *Monster::getLeader() const
{
	if (leader == Monster::NoLeader)
		return nullptr;

	return &Monsters[leader];
}

void Monster::setLeader(const Monster *leader)
{
	if (leader == nullptr) {
		// really we should update this->leader to NoLeader to avoid leaving a dangling reference to a dead monster
		// when passed nullptr. So that buffed minions are drawn with a distinct colour in monhealthbar we leave the
		// reference and hope that no code tries to modify the leader through this instance later.
		leaderRelation = LeaderRelation::None;
		return;
	}

	this->leader = leader->getId();
	leaderRelation = LeaderRelation::Leashed;
	ai = leader->ai;
}

[[nodiscard]] unsigned Monster::distanceToEnemy() const
{
	int mx = position.tile.x - enemyPosition.x;
	int my = position.tile.y - enemyPosition.y;
	return std::max(std::abs(mx), std::abs(my));
}

void Monster::checkStandAnimationIsLoaded(Direction mdir)
{
	if (IsAnyOf(mode, MonsterMode::Stand, MonsterMode::Talk)) {
		direction = mdir;
		changeAnimationData(MonsterGraphic::Stand);
	}
}

void Monster::petrify()
{
	mode = MonsterMode::Petrified;
	animInfo.isPetrified = true;
}

bool Monster::isWalking() const
{
	switch (getVisualMonsterMode()) {
	case MonsterMode::MoveNorthwards:
	case MonsterMode::MoveSouthwards:
	case MonsterMode::MoveSideways:
		return true;
	default:
		return false;
	}
}

bool Monster::isImmune(MissileID missileType, DamageType missileElement) const
{
	if (((resistance & IMMUNE_MAGIC) != 0 && missileElement == DamageType::Magic)
	    || ((resistance & IMMUNE_FIRE) != 0 && missileElement == DamageType::Fire)
	    || ((resistance & IMMUNE_LIGHTNING) != 0 && missileElement == DamageType::Lightning)
	    || ((resistance & IMMUNE_ACID) != 0 && missileElement == DamageType::Acid))
		return true;
	if (missileType == MissileID::HolyBolt && type().type != MT_DIABLO && data().monsterClass != MonsterClass::Undead)
		return true;
	return false;
}

bool Monster::isResistant(MissileID missileType, DamageType missileElement) const
{
	if (((resistance & RESIST_MAGIC) != 0 && missileElement == DamageType::Magic)
	    || ((resistance & RESIST_FIRE) != 0 && missileElement == DamageType::Fire)
	    || ((resistance & RESIST_LIGHTNING) != 0 && missileElement == DamageType::Lightning))
		return true;
	if (gbIsHellfire && missileType == MissileID::HolyBolt && IsAnyOf(type().type, MT_DIABLO, MT_BONEDEMN))
		return true;
	return false;
}

bool Monster::isPlayerMinion() const
{
	return (flags & MFLAG_GOLEM) != 0 && (flags & MFLAG_BERSERK) == 0;
}

bool Monster::isPossibleToHit() const
{
	return !(hitPoints >> 6 <= 0
	    || talkMsg != TEXT_NONE
	    || (type().type == MT_ILLWEAV && goal == MonsterGoal::Retreat)
	    || (IsAnyOf(mode, MonsterMode::Charge, MonsterMode::Death))
	    || (IsAnyOf(type().type, MT_COUNSLR, MT_MAGISTR, MT_CABALIST, MT_ADVOCATE) && goal != MonsterGoal::Normal));
}

void Monster::tag(const Player &tagger)
{
	whoHit |= 1 << tagger.getId();
}

bool Monster::tryLiftGargoyle()
{
	if (ai == MonsterAIID::Gargoyle && (flags & MFLAG_ALLOW_SPECIAL) != 0) {
		flags &= ~MFLAG_ALLOW_SPECIAL;
		mode = MonsterMode::SpecialMeleeAttack;
		return true;
	}
	return false;
}

MonsterMode Monster::getVisualMonsterMode() const
{
	if (mode != MonsterMode::Petrified)
		return mode;
	size_t monsterId = this->getId();
	for (auto &missile : Missiles) {
		// Search the missile that will restore the original monster mode and use the saved/original monster mode from it
		if (missile._mitype == MissileID::StoneCurse && static_cast<size_t>(missile.var2) == monsterId) {
			return static_cast<MonsterMode>(missile.var1);
		}
	}
	return MonsterMode::Petrified;
}

string_view Monster::name() const
{
	if (isObsidianBalrogGuard())
		return pgettext("monster", "Malakor");
	if (isVenomfletchGuard())
		return pgettext("monster", "Venomfletch the Blighted");
	if (IsReliquaryLevel(currlevel) && currlevel == kReliquaryLevel2 && type().type == MT_BALROG)
		return _("Bound Astral Fiend");

	if (uniqueType != UniqueMonsterType::None)
		return pgettext("monster", UniqueMonstersData[static_cast<int8_t>(uniqueType)].mName);

	if (const string_view variantName = GetDungeonMonsterVariantName(leveltype, type().type); !variantName.empty())
		return variantName;

	return pgettext("monster", data().name);
}

unsigned int Monster::toHit(_difficulty difficulty) const
{
	if (isPlayerMinion())
		return golemToHit;

	unsigned int baseToHit = data().toHit;
	if (isUnique() && UniqueMonstersData[static_cast<size_t>(uniqueType)].customToHit != 0) {
		baseToHit = UniqueMonstersData[static_cast<size_t>(uniqueType)].customToHit;
	} else if (isVenomfletchGuard()) {
		baseToHit = 95;
	}

	if (difficulty == DIFF_NIGHTMARE) {
		baseToHit += NightmareToHitBonus;
	} else if (difficulty == DIFF_HELL) {
		baseToHit += HellToHitBonus;
	} else if (difficulty == DIFF_TORMENT) {
		baseToHit = ((baseToHit + HellToHitBonus) * 130) / 100;
	}

	return baseToHit;
}

unsigned int Monster::toHitSpecial(_difficulty difficulty) const
{
	unsigned int baseToHitSpecial = data().toHitSpecial;
	if (isUnique() && UniqueMonstersData[static_cast<size_t>(uniqueType)].customToHit != 0) {
		baseToHitSpecial = UniqueMonstersData[static_cast<size_t>(uniqueType)].customToHit;
	}

	if (difficulty == DIFF_NIGHTMARE) {
		baseToHitSpecial += NightmareToHitBonus;
	} else if (difficulty == DIFF_HELL) {
		baseToHitSpecial += HellToHitBonus;
	} else if (difficulty == DIFF_TORMENT) {
		baseToHitSpecial = ((baseToHitSpecial + HellToHitBonus) * 130) / 100;
	}

	return baseToHitSpecial;
}

bool IsReliquaryReprieveDropper(const Monster &monster)
{
	return IsAnyOf(monster.uniqueType,
	    UniqueMonsterType::ReliquaryAldric,
	    UniqueMonsterType::ReliquaryMalen,
	    UniqueMonsterType::ReliquaryGrimspire,
	    UniqueMonsterType::ReliquaryVane,
	    UniqueMonsterType::ReliquaryOren,
	    UniqueMonsterType::ReliquaryPaleShroud,
	    UniqueMonsterType::ArchWardenKellas);
}

bool TryRollReliquaryReprieveDrop(const Monster &monster, bool sendmsg)
{
	if (gbIsClosedRealm)
		return false;
	if (!IsReliquaryLevel(currlevel))
		return false;
	if (!IsAnyOf(sgGameInitInfo.nDifficulty, DIFF_HELL, DIFF_TORMENT))
		return false;
	if (!IsReliquaryReprieveDropper(monster))
		return false;
	if (GenerateRnd(10000) >= 225)
		return false;
	return SpawnUnique(UITEM_REPRIEVE, monster.position.tile, std::nullopt, sendmsg) != nullptr;
}

} // namespace devilution
