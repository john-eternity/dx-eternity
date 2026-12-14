#include <cstring>
#include <optional>

#include <gtest/gtest.h>

#include "controls/plrctrls.h"
#include "diablo.h"
#include "engine/direction.hpp"
#include "engine/point.hpp"
#include "levels/gendung.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "objects.h"
#include "player.h"

namespace devilution {

void ResetGamepadWalkAvoidanceState();
std::optional<Point> ResolveGamepadWalkTarget(
    const Player &player,
    Point pos,
    Direction dir,
    float stickX,
    float stickY,
    uint32_t nowMs);

namespace {

constexpr uint16_t kWalkablePiece = 1;
constexpr uint16_t kSolidPiece = 2;

class GamepadWalkAvoidanceTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevCurrLevel_ = currlevel;
		prevLevelType_ = leveltype;
		prevSetLevel_ = setlevel;
		prevNumTrigs_ = numtrigs;

		HeadlessMode = true;
		currlevel = 1;
		leveltype = DTYPE_CATHEDRAL;
		setlevel = false;
		numtrigs = 0;

		Players.resize(MAX_PLRS);
		for (auto &plr : Players) {
			plr = {};
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		CreatePlayer(*MyPlayer, HeroClass::Warrior);
		MyPlayer->plractive = true;
		MyPlayer->_pHitPoints = 100 << 6;
		MyPlayer->_pMaxHP = 100 << 6;
		MyPlayer->position.tile = { 40, 40 };
		MyPlayer->position.future = { 40, 40 };

		InitLighting();
		InitMissiles();
		InitLevelMonsters();
		ResetOpenArena();
		ResetGamepadWalkAvoidanceState();
	}

	void TearDown() override
	{
		ResetGamepadWalkAvoidanceState();
		InitMissiles();
		FreeMonsters();
		numtrigs = prevNumTrigs_;
		HeadlessMode = prevHeadless_;
		currlevel = prevCurrLevel_;
		leveltype = prevLevelType_;
		setlevel = prevSetLevel_;
	}

	void ResetOpenArena()
	{
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dMonster, 0, sizeof(dMonster));
		std::memset(dPlayer, 0, sizeof(dPlayer));
		std::memset(dObject, 0, sizeof(dObject));
		std::memset(dFlags, 0, sizeof(dFlags));
		numtrigs = 0;

		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[kSolidPiece] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;

		for (int x = 0; x < MAXDUNX; ++x) {
			for (int y = 0; y < MAXDUNY; ++y) {
				dPiece[x][y] = kSolidPiece;
			}
		}
		for (int x = 16; x < 96; ++x) {
			for (int y = 16; y < 96; ++y) {
				dPiece[x][y] = kWalkablePiece;
			}
		}

		dPlayer[MyPlayer->position.tile.x][MyPlayer->position.tile.y] = 1;
	}

	void SetSolid(Point p)
	{
		dPiece[p.x][p.y] = kSolidPiece;
	}

	void PlaceTestObject(Point p, _object_id otype, bool solid, int8_t selFlag)
	{
		Object &obj = Objects[0];
		obj = {};
		obj._otype = otype;
		obj.position = p;
		obj._oSolidFlag = solid;
		obj._oSelFlag = selFlag;
		dObject[p.x][p.y] = 1;
		if (solid) {
			SetSolid(p);
		}
	}

	void PlaceHostileMissile(Point p, MissileID mitype, mienemy_type caster = TARGET_PLAYERS)
	{
		Missiles.emplace_back(Missile {});
		Missile &m = Missiles.back();
		m._mitype = mitype;
		m._micaster = caster;
		m._miDelFlag = false;
		m.position.tile = p;
		m.position.start = p;
	}

	Monster &PlaceLivingMonster(Point p)
	{
		size_t typeIdx = LevelMonsterTypeCount;
		LevelMonsterTypes[typeIdx] = {};
		LevelMonsterTypes[typeIdx].type = MT_SKING;
		LevelMonsterTypes[typeIdx].data = &MonstersData[MT_SKING];
		LevelMonsterTypeCount++;

		Monster *monster = AddMonster(p, Direction::South, typeIdx, true);
		EXPECT_NE(monster, nullptr);
		monster->hitPoints = 100 << 6;
		monster->maxHitPoints = 100 << 6;
		monster->mode = MonsterMode::Stand;
		return *monster;
	}

	bool prevHeadless_ = false;
	uint8_t prevCurrLevel_ = 0;
	dungeon_type prevLevelType_ = DTYPE_TOWN;
	bool prevSetLevel_ = false;
	int prevNumTrigs_ = 0;
};

TEST_F(GamepadWalkAvoidanceTest, OpenPrimaryTileWalksStraight)
{
	const Point pos = MyPlayer->position.future;
	const std::optional<Point> target = ResolveGamepadWalkTarget(*MyPlayer, pos, Direction::North, 0.0f, 1.0f, 1000);
	ASSERT_TRUE(target.has_value());
	EXPECT_EQ(*target, pos + Direction::North);
}

TEST_F(GamepadWalkAvoidanceTest, BlockedPrimaryTakesCornerSlideWithAnalogTieBreak)
{
	const Point pos = MyPlayer->position.future;
	const Direction dir = Direction::North;
	SetSolid(pos + dir);

	// Stick biased slightly right (+X, +Y) toward NorthEast = Right(North).
	ResetGamepadWalkAvoidanceState();
	const std::optional<Point> rightSlide = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.45f, 0.90f, 1000);
	ASSERT_TRUE(rightSlide.has_value());
	EXPECT_EQ(*rightSlide, pos + Right(dir));

	// Stick biased slightly left (-X, +Y) toward NorthWest = Left(North).
	ResetGamepadWalkAvoidanceState();
	const std::optional<Point> leftSlide = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, -0.45f, 0.90f, 1020);
	ASSERT_TRUE(leftSlide.has_value());
	EXPECT_EQ(*leftSlide, pos + Left(dir));
}

TEST_F(GamepadWalkAvoidanceTest, OneTilePillarTriggersLateralNudgeOnlyWhenLookaheadOpen)
{
	const Point pos = MyPlayer->position.future;
	const Direction dir = Direction::North;

	// Block primary and both ±45° corners so Step 1 and Step 2 fail.
	SetSolid(pos + dir);
	SetSolid(pos + Left(dir));
	SetSolid(pos + Right(dir));

	// Both lateral step1 and step2 are open -> lateral nudge succeeds (dir ± 2).
	const Direction latLeft = Left(Left(dir));
	const Direction latRight = Right(Right(dir));
	const std::optional<Point> nudge = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1000);
	ASSERT_TRUE(nudge.has_value());
	EXPECT_EQ(*nudge, pos + latLeft);

	// Now block the 2-tile lookahead on BOTH sides (flat solid wall) -> must NOT slide sideways.
	ResetGamepadWalkAvoidanceState();
	SetSolid((pos + latLeft) + dir);
	SetSolid((pos + latRight) + dir);
	const std::optional<Point> flatWall = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1050);
	EXPECT_FALSE(flatWall.has_value()) << "Flat solid wall (blocked lookahead) must not trigger lateral sidestep";
}

TEST_F(GamepadWalkAvoidanceTest, PrimaryBlockerGuardrailsAbortSidestep)
{
	const Point pos = MyPlayer->position.future;
	const Direction dir = Direction::North;
	const Point primary = pos + dir;

	// 1. Living monster on primary tile -> abort (no sidestep).
	ResetOpenArena();
	ResetGamepadWalkAvoidanceState();
	PlaceLivingMonster(primary);
	EXPECT_FALSE(ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1000).has_value())
	    << "Primary blocked by living monster must abort sidestep";

	// 2. Closed door on primary tile -> abort (no sidestep).
	ResetOpenArena();
	ResetGamepadWalkAvoidanceState();
	PlaceTestObject(primary, OBJ_L1LDOOR, true, 1);
	EXPECT_FALSE(ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1100).has_value())
	    << "Primary blocked by closed door must abort sidestep";

	// 3. Town NPC on primary tile -> abort (no sidestep).
	ResetOpenArena();
	ResetGamepadWalkAvoidanceState();
	leveltype = DTYPE_TOWN;
	dMonster[primary.x][primary.y] = 1;
	EXPECT_FALSE(ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1200).has_value())
	    << "Primary blocked by Town NPC must abort sidestep";
	leveltype = DTYPE_CATHEDRAL;

	// 4. Stair/warp trigger on primary tile -> abort (no sidestep).
	ResetOpenArena();
	ResetGamepadWalkAvoidanceState();
	SetSolid(primary);
	trigs[0] = {};
	trigs[0].position = primary;
	numtrigs = 1;
	EXPECT_FALSE(ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1300).has_value())
	    << "Primary blocked by stair/warp trigger must abort sidestep";
}

TEST_F(GamepadWalkAvoidanceTest, SlidesCleanlyAroundUnopenedAndOpenedChests)
{
	const Point pos = MyPlayer->position.future;
	const Direction dir = Direction::North;
	const Point primary = pos + dir;

	// 1. Unopened chest in open space -> slides around (never returns nullopt).
	ResetOpenArena();
	ResetGamepadWalkAvoidanceState();
	PlaceTestObject(primary, OBJ_CHEST1, true, 1);
	const std::optional<Point> unopenedOpen = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1000);
	ASSERT_TRUE(unopenedOpen.has_value()) << "Unopened chest in open space must slide cleanly";
	EXPECT_EQ(*unopenedOpen, pos + Left(dir));

	// 2. Opened chest in open space -> slides around (never returns nullopt).
	ResetOpenArena();
	ResetGamepadWalkAvoidanceState();
	PlaceTestObject(primary, OBJ_CHEST1, true, 0);
	const std::optional<Point> openedOpen = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1100);
	ASSERT_TRUE(openedOpen.has_value()) << "Opened chest in open space must slide cleanly";
	EXPECT_EQ(*openedOpen, pos + Left(dir));

	// 3. Unopened chest flush against a wall on Left(dir) -> slides cleanly to Right(dir).
	ResetOpenArena();
	ResetGamepadWalkAvoidanceState();
	PlaceTestObject(primary, OBJ_CHEST1, true, 1);
	SetSolid(pos + Left(dir));
	const std::optional<Point> unopenedWall = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1200);
	ASSERT_TRUE(unopenedWall.has_value()) << "Unopened chest flush against wall must slide cleanly";
	EXPECT_EQ(*unopenedWall, pos + Right(dir));

	// 4. Opened chest flush against a wall on Left(dir) -> slides cleanly to Right(dir).
	ResetOpenArena();
	ResetGamepadWalkAvoidanceState();
	PlaceTestObject(primary, OBJ_CHEST1, true, 0);
	SetSolid(pos + Left(dir));
	const std::optional<Point> openedWall = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1300);
	ASSERT_TRUE(openedWall.has_value()) << "Opened chest flush against wall must slide cleanly";
	EXPECT_EQ(*openedWall, pos + Right(dir));
}

TEST_F(GamepadWalkAvoidanceTest, SlidesCleanlyAroundBarrelAndShrine)
{
	const Point pos = MyPlayer->position.future;
	const Direction dir = Direction::North;
	const Point primary = pos + dir;

	// 1. Barrel on primary tile -> slides around cleanly.
	ResetOpenArena();
	ResetGamepadWalkAvoidanceState();
	PlaceTestObject(primary, OBJ_BARREL, true, 1);
	const std::optional<Point> barrelSlide = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1000);
	ASSERT_TRUE(barrelSlide.has_value()) << "Barrel on primary tile must slide cleanly";
	EXPECT_EQ(*barrelSlide, pos + Left(dir));

	// 2. Shrine on primary tile -> slides around cleanly.
	ResetOpenArena();
	ResetGamepadWalkAvoidanceState();
	PlaceTestObject(primary, OBJ_SHRINEL, true, 1);
	const std::optional<Point> shrineSlide = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1100);
	ASSERT_TRUE(shrineSlide.has_value()) << "Shrine on primary tile must slide cleanly";
	EXPECT_EQ(*shrineSlide, pos + Left(dir));
}

TEST_F(GamepadWalkAvoidanceTest, HazardGuardrailRejectsHostileAcidPuddleAndFireWall)
{
	const Point pos = MyPlayer->position.future;
	const Direction dir = Direction::North;
	const Direction latLeft = Left(Left(dir));
	const Direction latRight = Right(Right(dir));

	// Force Step 3 lateral nudge by blocking primary and both ±45° corners.
	SetSolid(pos + dir);
	SetSolid(pos + Left(dir));
	SetSolid(pos + Right(dir));

	// Place hostile Defiler AcidPuddle on left lateral tile -> must pick safe right lateral tile.
	PlaceHostileMissile(pos + latLeft, MissileID::AcidPuddle, TARGET_PLAYERS);
	const std::optional<Point> safeRight = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1000);
	ASSERT_TRUE(safeRight.has_value());
	EXPECT_EQ(*safeRight, pos + latRight);

	// Now also place hostile FireWall on right lateral lookahead -> both sides hazardous -> abort.
	PlaceHostileMissile((pos + latRight) + dir, MissileID::FireWall, TARGET_BOTH);
	const std::optional<Point> bothHazardous = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1050);
	EXPECT_FALSE(bothHazardous.has_value()) << "Must abort lateral nudge when both sides contain hostile hazards";
}

TEST_F(GamepadWalkAvoidanceTest, DpadHysteresisHoldsSideWithinWindowAndResetsCleanly)
{
	const Point pos = MyPlayer->position.future;
	const Direction dir = Direction::North;
	const Direction latLeft = Left(Left(dir));
	const Direction latRight = Right(Right(dir));

	// Force Step 3 lateral nudge.
	SetSolid(pos + dir);
	SetSolid(pos + Left(dir));
	SetSolid(pos + Right(dir));

	// Block left lateral initially so D-pad locks onto right at t = 1000 ms.
	SetSolid(pos + latLeft);
	const std::optional<Point> t1000 = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1000);
	ASSERT_TRUE(t1000.has_value());
	EXPECT_EQ(*t1000, pos + latRight);

	// Re-open left lateral at t = 1150 ms (within 280 ms window) -> D-pad hysteresis MUST hold right.
	dPiece[(pos + latLeft).x][(pos + latLeft).y] = kWalkablePiece;
	const std::optional<Point> t1150 = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1150);
	ASSERT_TRUE(t1150.has_value());
	EXPECT_EQ(*t1150, pos + latRight) << "D-pad hysteresis must hold locked side within 250-300 ms window";

	// Exceed window at t = 1350 ms (dt = 350 ms > 280 ms) -> resets cleanly to deterministic default (left).
	const std::optional<Point> t1350 = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 1350);
	ASSERT_TRUE(t1350.has_value());
	EXPECT_EQ(*t1350, pos + latLeft) << "D-pad hysteresis must reset cleanly after window expires";

	// Lock right again at t = 2000 ms, then change primary direction at t = 2050 ms -> resets cleanly.
	SetSolid(pos + latLeft);
	const std::optional<Point> t2000 = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 2000);
	ASSERT_TRUE(t2000.has_value());
	EXPECT_EQ(*t2000, pos + latRight);

	// Change primary direction to South (open) at t = 2050 ms -> resets lock.
	const std::optional<Point> t2050South = ResolveGamepadWalkTarget(*MyPlayer, pos, Direction::South, 0.0f, 0.0f, 2050);
	ASSERT_TRUE(t2050South.has_value());
	EXPECT_EQ(*t2050South, pos + Direction::South);

	// Return to North with both sides open at t = 2100 ms -> old right lock was cleared, defaults deterministically to left.
	dPiece[(pos + latLeft).x][(pos + latLeft).y] = kWalkablePiece;
	const std::optional<Point> t2100North = ResolveGamepadWalkTarget(*MyPlayer, pos, dir, 0.0f, 0.0f, 2100);
	ASSERT_TRUE(t2100North.has_value());
	EXPECT_EQ(*t2100North, pos + latLeft) << "Changing primary direction must reset D-pad hysteresis";
}

} // namespace
} // namespace devilution
