#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "diablo.h"
#include "engine/palette.h"
#include "engine/random.hpp"
#include "engine/render/reliquary_mist.h"
#include "levels/gendung.h"
#include "levels/reliquary_wfc.h"
#include "lighting.h"
#include "misdat.h"
#include "missiles.h"
#include "multi.h"
#include "objdat.h"
#include "objects.h"
#include "options.h"
#include "player.h"

namespace devilution {
namespace {

constexpr uint16_t kTestPieceFloor = 1;
constexpr uint16_t kTestPieceWall = 2;
constexpr uint16_t kTestPieceGrate = 30;
constexpr uint16_t kTestPieceLDoor = 43;
constexpr uint16_t kTestPieceRDoor = 45;

class ReliquaryMistTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		prevHeadless_ = HeadlessMode;
		prevCurrLevel_ = currlevel;
		prevLevelType_ = leveltype;
		prevSetLevel_ = setlevel;
		prevIsMultiplayer_ = gbIsMultiplayer;
		prevViewPos_ = ViewPosition;
		prevMyPlayer_ = MyPlayer;
		prevMyPlayerId_ = MyPlayerId;
		prevMistOpt_ = *sgOptions.Graphics.reliquaryMist;

		HeadlessMode = true;
		gbIsMultiplayer = false;
		setlevel = false;
		leveltype = DTYPE_CATHEDRAL;
		currlevel = kReliquaryLevel1;
		sgOptions.Graphics.reliquaryMist.SetValue(true);

		Players.resize(MAX_PLRS);
		for (Player &plr : Players) {
			plr = Player {};
			plr.plractive = false;
		}
		MyPlayerId = 0;
		MyPlayer = &Players[0];
		MyPlayer->plractive = true;
		MyPlayer->plrlevel = kReliquaryLevel1;
		MyPlayer->_pHitPoints = 100 << 6;
		MyPlayer->_pMaxHP = 100 << 6;
		MyPlayer->position.tile = { 20, 20 };
		ViewPosition = { 20, 20 };

		ClearDungeonAndEntities();
		InstallTestSolData();
		ResetReliquaryWfcState();
		ResetReliquaryMistGridForTest(0.0F, true);
	}

	void TearDown() override
	{
		ClearReliquaryMistFrame();
		ResetReliquaryMistGridForTest(0.0F, true);
		Missiles.clear();
		ResetReliquaryWfcState();

		sgOptions.Graphics.reliquaryMist.SetValue(prevMistOpt_);
		HeadlessMode = prevHeadless_;
		currlevel = prevCurrLevel_;
		leveltype = prevLevelType_;
		setlevel = prevSetLevel_;
		gbIsMultiplayer = prevIsMultiplayer_;
		ViewPosition = prevViewPos_;
		MyPlayer = prevMyPlayer_;
		MyPlayerId = prevMyPlayerId_;
	}

	void ClearDungeonAndEntities()
	{
		std::memset(dPiece, 0, sizeof(dPiece));
		std::memset(dFlags, 0, sizeof(dFlags));
		std::memset(dObject, 0, sizeof(dObject));
		for (int x = 0; x < MAXDUNX; ++x) {
			for (int y = 0; y < MAXDUNY; ++y) {
				dLight[x][y] = LightsMax;
			}
		}
		for (Object &obj : Objects) {
			obj = Object {};
		}
		ActiveObjectCount = 0;
		for (int i = 0; i < MAXOBJECTS; ++i) {
			AvailableObjects[i] = i;
		}
		std::memset(ActiveObjects, 0, sizeof(ActiveObjects));
		Missiles.clear();
	}

	void InstallTestSolData()
	{
		SOLData.fill(TileProperties::None);
		SOLData[0] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[kTestPieceFloor] = TileProperties::None;
		SOLData[kTestPieceWall] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		// Iron grate: Solid without BlockMissile.
		SOLData[kTestPieceGrate] = TileProperties::Solid;
		SOLData[kTestPieceLDoor] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
		SOLData[kTestPieceRDoor] = TileProperties::Solid | TileProperties::BlockMissile | TileProperties::BlockLight;
	}

	void FillRectPieces(int x0, int y0, int x1, int y1, uint16_t piece)
	{
		for (int x = x0; x <= x1; ++x) {
			for (int y = y0; y <= y1; ++y) {
				dPiece[x][y] = piece;
			}
		}
	}

	void MarkRectLitAndExplored(int x0, int y0, int x1, int y1, int8_t lightVal = 0)
	{
		for (int x = x0; x <= x1; ++x) {
			for (int y = y0; y <= y1; ++y) {
				dFlags[x][y] = DungeonFlag::Explored | DungeonFlag::Lit;
				dLight[x][y] = lightVal;
			}
		}
	}

	int PlaceTestDoor(int slot, Point tile, _object_id doorType, bool isOpen)
	{
		Object &door = Objects[slot];
		door = Object {};
		door._otype = doorType;
		door.position = tile;
		door._oVar4 = isOpen ? 1 : 0; // DOOR_CLOSED == 0, DOOR_OPEN == 1
		dPiece[tile.x][tile.y] = (doorType == OBJ_L1LDOOR) ? kTestPieceLDoor : kTestPieceRDoor;
		dObject[tile.x][tile.y] = static_cast<int8_t>(slot + 1);
		return slot;
	}

	bool prevHeadless_ = false;
	uint8_t prevCurrLevel_ = 0;
	dungeon_type prevLevelType_ = DTYPE_TOWN;
	bool prevSetLevel_ = false;
	bool prevIsMultiplayer_ = false;
	Point prevViewPos_ {};
	Player *prevMyPlayer_ = nullptr;
	size_t prevMyPlayerId_ = 0;
	bool prevMistOpt_ = true;
};

// (a) 200-step diffusion stability: bounded [0,1], monotonic smoothing, zero oscillation, zero NaN/Inf.
TEST_F(ReliquaryMistTest, DiffusionStability200Steps)
{
	FillRectPieces(20, 20, 40, 40, kTestPieceFloor);
	MyPlayer->plractive = false; // Isolate pure diffusion without player wake.

	ResetReliquaryMistGridForTest(0.0F, true);
	SetReliquaryMistTileDensityForTest({ 30, 30 }, 1.0F);
	SetReliquaryMistTileDensityForTest({ 31, 30 }, 0.9F);
	SetReliquaryMistTileDensityForTest({ 30, 31 }, 0.85F);

	float prevPeak = 1.0F;
	float prevTotalMass = 2.75F;

	for (int step = 0; step < 200; ++step) {
		StepReliquaryMistSimulationForTest(1);

		float peak = 0.0F;
		float totalMass = 0.0F;
		for (int x = 18; x <= 42; ++x) {
			for (int y = 18; y <= 42; ++y) {
				const float d = GetReliquaryMistTileDensity({ x, y });
				ASSERT_TRUE(std::isfinite(d)) << "Non-finite density at step=" << step << " (" << x << "," << y << ")";
				ASSERT_GE(d, 0.0F) << "Negative density at step=" << step;
				ASSERT_LE(d, 1.0F) << "Density > 1 at step=" << step;
				peak = std::max(peak, d);
				totalMass += d;
			}
		}

		// Convex-combination diffusion + decay is strictly non-increasing in peak and total mass.
		EXPECT_LE(peak, prevPeak + 1e-6F) << "Peak oscillated upward at step=" << step;
		EXPECT_LE(totalMass, prevTotalMass + 1e-5F) << "Total mass grew without replenishment at step=" << step;
		prevPeak = peak;
		prevTotalMass = totalMass;
	}

	// Verify mist actually diffused outward into neighbors rather than remaining static.
	EXPECT_GT(GetReliquaryMistTileDensity({ 33, 30 }), 0.001F);
	EXPECT_LT(GetReliquaryMistTileDensity({ 30, 30 }), 0.25F);
}

// (b) Closed-door 0.0f leak over 60 steps (both OBJ_L1LDOOR and OBJ_L1RDOOR).
TEST_F(ReliquaryMistTest, ClosedDoorZeroLeak60Steps)
{
	MyPlayer->plractive = false;
	// Surrounding walls
	FillRectPieces(19, 19, 35, 31, kTestPieceWall);
	// Vault chamber (left): x in [20..25], y in [20..30]
	FillRectPieces(20, 20, 25, 30, kTestPieceFloor);
	// Hallway chamber (right): x in [27..34], y in [20..30]
	FillRectPieces(27, 20, 34, 30, kTestPieceFloor);
	// Separating wall is x == 26, with two closed doors at (26,23) and (26,27)
	PlaceTestDoor(0, { 26, 23 }, OBJ_L1LDOOR, /*isOpen=*/false);
	PlaceTestDoor(1, { 26, 27 }, OBJ_L1RDOOR, /*isOpen=*/false);

	EXPECT_EQ(ClassifyReliquaryMistTile({ 26, 23 }), ReliquaryMistTileKind::Blocked);
	EXPECT_EQ(ClassifyReliquaryMistTile({ 26, 27 }), ReliquaryMistTileKind::Blocked);
	EXPECT_FLOAT_EQ(GetReliquaryMistTilePermeability({ 26, 23 }), 0.0F);
	EXPECT_FLOAT_EQ(GetReliquaryMistTilePermeability({ 26, 27 }), 0.0F);

	ResetReliquaryMistGridForTest(0.0F, true);
	for (int x = 20; x <= 25; ++x) {
		for (int y = 20; y <= 30; ++y) {
			SetReliquaryMistTileDensityForTest({ x, y }, 1.0F);
			SetReliquaryMistVaultTileForTest({ x, y }, true);
		}
	}

	StepReliquaryMistSimulationForTest(60);

	// Vault stays pressurized, while EVERY tile in the hallway remains strictly 0.0f.
	EXPECT_GT(GetReliquaryMistTileDensity({ 25, 23 }), 0.80F);
	for (int x = 27; x <= 34; ++x) {
		for (int y = 20; y <= 30; ++y) {
			EXPECT_FLOAT_EQ(GetReliquaryMistTileDensity({ x, y }), 0.0F)
			    << "Closed-door leak detected at (" << x << "," << y << ")";
		}
	}
}

// (c) Iron grate slow bleed: 0 < grate < open.
TEST_F(ReliquaryMistTest, IronGrateSlowBleedBetweenZeroAndOpen)
{
	MyPlayer->plractive = false;

	auto runChamber = [&](uint16_t barrierPiece) -> float {
		ClearDungeonAndEntities();
		FillRectPieces(19, 19, 31, 25, kTestPieceWall);
		// Source chamber: x in [20..24], y in [20..24]
		FillRectPieces(20, 20, 24, 24, kTestPieceFloor);
		// Destination chamber: x in [26..30], y in [20..24]
		FillRectPieces(26, 20, 30, 24, kTestPieceFloor);
		// Single barrier tile at (25, 22)
		dPiece[25][22] = barrierPiece;

		ResetReliquaryMistGridForTest(0.0F, true);
		for (int x = 20; x <= 24; ++x) {
			for (int y = 20; y <= 24; ++y) {
				SetReliquaryMistTileDensityForTest({ x, y }, 1.0F);
				SetReliquaryMistVaultTileForTest({ x, y }, true);
			}
		}
		StepReliquaryMistSimulationForTest(25);
		return GetReliquaryMistTileDensity({ 26, 22 });
	};

	const float behindWall = runChamber(kTestPieceWall);
	const float behindGrate = runChamber(kTestPieceGrate);
	const float behindOpen = runChamber(kTestPieceFloor);

	EXPECT_EQ(ClassifyReliquaryMistTile({ 25, 22 }), ReliquaryMistTileKind::Open);
	dPiece[25][22] = kTestPieceGrate;
	EXPECT_EQ(ClassifyReliquaryMistTile({ 25, 22 }), ReliquaryMistTileKind::Grate);
	EXPECT_FLOAT_EQ(GetReliquaryMistTilePermeability({ 25, 22 }), kReliquaryMistGrateTransfer);

	EXPECT_FLOAT_EQ(behindWall, 0.0F);
	EXPECT_GT(behindGrate, 0.01F);
	EXPECT_LT(behindGrate, behindOpen * 0.70F);
}

// (d) Open-door monotonic spill + decay, plus closed-door BFS vault initialization and SP revisit.
TEST_F(ReliquaryMistTest, OpenDoorMonotonicSpillAndBfsVaultInitialization)
{
	MyPlayer->plractive = false;
	FillRectPieces(19, 19, 35, 29, kTestPieceWall);
	// Hallway on left: x in [20..25], y in [20..28]
	FillRectPieces(20, 20, 25, 28, kTestPieceFloor);
	// Vault on right: x in [27..34], y in [20..28]
	FillRectPieces(27, 20, 34, 28, kTestPieceFloor);
	// Closed door at (26, 24)
	PlaceTestDoor(0, { 26, 24 }, OBJ_L1LDOOR, /*isOpen=*/false);

	// Test deterministic closed-door BFS initialization from hallway entrance (21, 24).
	InitializeReliquaryMistFromLevelStateForTest({ 21, 24 }, kReliquaryMistPrewarmSteps);
	EXPECT_FALSE(IsReliquaryMistVaultTile({ 22, 24 }));
	EXPECT_TRUE(IsReliquaryMistVaultTile({ 28, 24 }));

	const float sealedVaultDensity = GetReliquaryMistTileDensity({ 28, 24 });
	const float hallwayDensity = GetReliquaryMistTileDensity({ 22, 24 });
	EXPECT_GT(sealedVaultDensity, 0.75F);
	EXPECT_LT(hallwayDensity, 0.25F);

	// SP revisit case: door is already opened before level load -> lower initial pressure.
	Objects[0]._oVar4 = 1;
	InitializeReliquaryMistFromLevelStateForTest({ 21, 24 }, kReliquaryMistPrewarmSteps);
	EXPECT_LT(GetReliquaryMistTileDensity({ 28, 24 }), sealedVaultDensity);

	// Now verify clean monotonic spill when opening a sealed vault into a 0.0f hallway.
	ResetReliquaryMistGridForTest(0.0F, true);
	for (int x = 27; x <= 34; ++x) {
		for (int y = 20; y <= 28; ++y) {
			SetReliquaryMistTileDensityForTest({ x, y }, 1.0F);
		}
	}
	Objects[0]._oVar4 = 1; // Open the door
	EXPECT_EQ(ClassifyReliquaryMistTile({ 26, 24 }), ReliquaryMistTileKind::Open);

	float prevHallNeighbor = 0.0F;
	for (int s = 0; s < 12; ++s) {
		StepReliquaryMistSimulationForTest(1);
		const float cur = GetReliquaryMistTileDensity({ 25, 24 });
		EXPECT_GE(cur, prevHallNeighbor) << "Spill into hallway was not monotonic at step=" << s;
		prevHallNeighbor = cur;
	}
	EXPECT_GT(prevHallNeighbor, 0.14F);

	// Verify organic decay over extended steps without vault replenishment.
	const float peakSpill = prevHallNeighbor;
	StepReliquaryMistSimulationForTest(960);
	EXPECT_LT(GetReliquaryMistTileDensity({ 25, 24 }), peakSpill);
}

// (e) Player walking displacement & fire-missile burn-off (all 6 spells) + organic refill.
TEST_F(ReliquaryMistTest, PlayerDisplacementAndFireMissileBurnOffWithRefill)
{
	FillRectPieces(18, 18, 34, 34, kTestPieceFloor);
	ResetReliquaryMistGridForTest(0.60F, true);

	// 1. Walking displacement: seed prev tile at (24,24), then step east to (25,24).
	MyPlayer->plractive = true;
	MyPlayer->plrlevel = kReliquaryLevel1;
	MyPlayer->position.tile = { 24, 24 };
	StepReliquaryMistSimulationForTest(1);

	const float baseline = GetReliquaryMistTileDensity({ 25, 24 });
	MyPlayer->position.tile = { 25, 24 };
	StepReliquaryMistSimulationForTest(1);

	const float steppedTile = GetReliquaryMistTileDensity({ 25, 24 });
	const float lateralNorth = GetReliquaryMistTileDensity({ 25, 23 });
	const float lateralSouth = GetReliquaryMistTileDensity({ 25, 25 });
	EXPECT_LT(steppedTile, baseline - 0.10F);
	EXPECT_GT(lateralNorth, steppedTile + 0.10F);
	EXPECT_GT(lateralSouth, steppedTile + 0.10F);

	// 2. Verify exact 6 fire-burn missile classifications.
	constexpr std::array<MissileID, 6> kFireBurnIds = {
		MissileID::Firebolt,
		MissileID::Fireball,
		MissileID::FireWall,
		MissileID::FlameWave,
		MissileID::Guardian,
		MissileID::Inferno,
	};
	for (MissileID id : kFireBurnIds) {
		EXPECT_TRUE(IsReliquaryMistFireBurnMissile(id));
	}
	EXPECT_FALSE(IsReliquaryMistFireBurnMissile(MissileID::Arrow));
	EXPECT_FALSE(IsReliquaryMistFireBurnMissile(MissileID::Lightning));
	EXPECT_FALSE(IsReliquaryMistFireBurnMissile(MissileID::BloodStar));

	// 3. Test live fire-missile burn-off for each of the 6 fire spells + organic refill.
	MyPlayer->plractive = false;
	for (MissileID id : kFireBurnIds) {
		ResetReliquaryMistGridForTest(0.85F, true);
		Missiles.clear();
		Missile fire {};
		fire._mitype = id;
		fire.position.tile = { 26, 26 };
		fire._miDelFlag = false;
		Missiles.push_back(fire);

		const float beforeBurn = GetReliquaryMistTileDensity({ 26, 26 });
		StepReliquaryMistSimulationForTest(3);
		const float afterBurn = GetReliquaryMistTileDensity({ 26, 26 });
		EXPECT_LT(afterBurn, beforeBurn * 0.45F) << "Fire missile failed to burn off mist";

		// Remove missile and verify surrounding mist organically refills the cleared pocket.
		Missiles.clear();
		StepReliquaryMistSimulationForTest(18);
		const float afterRefill = GetReliquaryMistTileDensity({ 26, 26 });
		EXPECT_GT(afterRefill, afterBurn + 0.15F) << "Burned mist pocket failed to refill organically";
	}
}

// (f) Zero GenerateRnd() / LCG mutation across initialization, 100 steps, and full rasterization.
TEST_F(ReliquaryMistTest, ZeroLcgMutationAcrossSimAndRasterization)
{
	FillRectPieces(16, 16, 44, 44, kTestPieceFloor);
	MarkRectLitAndExplored(16, 16, 44, 44, 2);
	PlaceTestDoor(0, { 30, 30 }, OBJ_L1LDOOR, /*isOpen=*/false);

	Missile fire {};
	fire._mitype = MissileID::Fireball;
	fire.position.tile = { 25, 25 };
	fire._miDelFlag = false;
	Missiles.push_back(fire);

	SetRndSeed(0x13572468);
	const uint32_t expectedSeed = GetLCGEngineState();

	InitializeReliquaryMistFromLevelStateForTest({ 20, 20 }, kReliquaryMistPrewarmSteps);
	EXPECT_EQ(GetLCGEngineState(), expectedSeed);

	for (int i = 0; i < 100; ++i) {
		MyPlayer->position.tile = { static_cast<uint8_t>(20 + (i % 6)), static_cast<uint8_t>(20 + ((i / 6) % 6)) };
		StepReliquaryMistSimulationForTest(1);
	}
	EXPECT_EQ(GetLCGEngineState(), expectedSeed);

	std::vector<uint8_t> rgba;
	RasterizeReliquaryMistBufferForTest(640, 352, { 20, 20 }, { 0, 0 }, kReliquaryLevel1, 4.25F, rgba);
	EXPECT_EQ(GetLCGEngineState(), expectedSeed);
	EXPECT_EQ(rgba.size(), static_cast<size_t>((640 + 1) / 2) * static_cast<size_t>((352 + 1) / 2) * 4U);
}

// (g) Visibility gating, L1/L2 palette tint, wall rowDepth occlusion, knee feathering, under-UI resolution, and options.
TEST_F(ReliquaryMistTest, VisibilityOcclusionKneeFeatheringUiResolutionAndOptions)
{
	FillRectPieces(20, 20, 30, 30, kTestPieceFloor);
	ResetReliquaryMistGridForTest(0.90F, true);

	// 1. Unexplored / out-of-LOS / pitch-black tiles MUST emit 0 alpha.
	// Tile (25, 25) center in world coordinates is (25.0, 25.0) with floorDepth = 50.
	dFlags[25][25] = DungeonFlag::None;
	dLight[25][25] = 0;
	const auto unexplored = EvaluateReliquaryMistPixelForTest(0, 0, 25.0F, 25.0F, kReliquaryLevel1, -32768, 0, -32768, 1.0F);
	EXPECT_EQ(unexplored.a, 0);

	dFlags[25][25] = DungeonFlag::Explored; // Explored but NOT Lit (out of LOS)
	dLight[25][25] = 0;
	const auto outOfLos = EvaluateReliquaryMistPixelForTest(0, 0, 25.0F, 25.0F, kReliquaryLevel1, -32768, 0, -32768, 1.0F);
	EXPECT_EQ(outOfLos.a, 0);

	dFlags[25][25] = DungeonFlag::Explored | DungeonFlag::Lit;
	dLight[25][25] = LightsMax; // Pitch black light level
	const auto pitchBlack = EvaluateReliquaryMistPixelForTest(0, 0, 25.0F, 25.0F, kReliquaryLevel1, -32768, 0, -32768, 1.0F);
	EXPECT_EQ(pitchBlack.a, 0);

	// 2. Lit + Explored produces non-zero alpha; L1 is warm amber-ash, L2 is cool pale silver-blue.
	MarkRectLitAndExplored(20, 20, 30, 30, 1);
	const auto litL1 = EvaluateReliquaryMistPixelForTest(0, 0, 25.0F, 25.0F, kReliquaryLevel1, -32768, 0, -32768, 1.5F);
	const auto litL2 = EvaluateReliquaryMistPixelForTest(0, 0, 25.0F, 25.0F, kReliquaryLevel2, -32768, 0, -32768, 1.5F);
	EXPECT_GT(litL1.a, 10);
	EXPECT_GT(litL2.a, 10);
	EXPECT_GT(litL1.r, litL1.b);
	EXPECT_GE(litL2.b, litL2.r);

	// 3. Isometric wall rowDepth occlusion:
	// Floor at (25.0, 25.0) has floorDepth = 50 (wispDepth = 50.5).
	// Foreground wall (depth 52 > 50.5 + 0.35) MUST fully occlude mist behind it.
	const auto behindFgWall = EvaluateReliquaryMistPixelForTest(0, 0, 25.0F, 25.0F, kReliquaryLevel1, 52, 0, -32768, 1.5F);
	EXPECT_EQ(behindFgWall.a, 0);
	// Background wall (depth 48 < 50) MUST NOT occlude mist in front of it.
	const auto inFrontOfBgWall = EvaluateReliquaryMistPixelForTest(0, 0, 25.0F, 25.0F, kReliquaryLevel1, 48, 0, -32768, 1.5F);
	EXPECT_EQ(inFrontOfBgWall.a, litL1.a);

	// 4. Monotonic knee/shin silhouette feathering (255 above footY - 16 px, 12 px ramp, 0 at feet).
	constexpr int kFootY = 200;
	EXPECT_EQ(ComputeReliquaryMistKneeOcclusion(kFootY - 24, kFootY, 1), 255);
	EXPECT_EQ(ComputeReliquaryMistKneeOcclusion(kFootY - 16, kFootY, 1), 255);
	EXPECT_EQ(ComputeReliquaryMistKneeOcclusion(kFootY - 4, kFootY, 1), 0);
	EXPECT_EQ(ComputeReliquaryMistKneeOcclusion(kFootY, kFootY, 1), 0);
	EXPECT_EQ(ComputeReliquaryMistKneeOcclusion(kFootY + 4, kFootY, 1), 0);

	uint8_t prevOccl = 255;
	for (int py = kFootY - 16; py <= kFootY - 4; ++py) {
		const uint8_t cur = ComputeReliquaryMistKneeOcclusion(py, kFootY, 1);
		EXPECT_LE(cur, prevOccl) << "Knee feathering not monotonic at py=" << py;
		prevOccl = cur;
	}
	EXPECT_EQ(prevOccl, 0);
	// Zoomed (2x) reaches solid 255 at half the unzoomed pixel offset (8 unzoomed px == 16 logical px).
	EXPECT_EQ(ComputeReliquaryMistKneeOcclusion(kFootY - 8, kFootY, 2), 255);
	EXPECT_EQ(ComputeReliquaryMistKneeOcclusion(kFootY - 2, kFootY, 2), 0);

	// Silhouette foreground occlusion reduces mist monotonically with silhouetteOccl.
	const auto silFull = EvaluateReliquaryMistPixelForTest(0, 0, 25.0F, 25.0F, kReliquaryLevel1, -32768, 255, 50, 1.5F);
	const auto silHalf = EvaluateReliquaryMistPixelForTest(0, 0, 25.0F, 25.0F, kReliquaryLevel1, -32768, 128, 50, 1.5F);
	const auto silBehind = EvaluateReliquaryMistPixelForTest(0, 0, 25.0F, 25.0F, kReliquaryLevel1, -32768, 255, 48, 1.5F);
	EXPECT_EQ(silFull.a, 0);
	EXPECT_GT(silHalf.a, 0);
	EXPECT_LT(silHalf.a, litL1.a);
	EXPECT_EQ(silBehind.a, litL1.a);

	// 5. Under-UI compositing pixel resolution (opaque black index-0 + transRect panels).
	std::array<SDL_Color, 256> testPal {};
	for (size_t i = 0; i < 256; ++i) {
		const auto v = static_cast<uint8_t>(i);
		testPal[i] = SDL_Color { v, v, v, 255 };
	}
	testPal[0] = SDL_Color { 0, 0, 0, 255 };
	testPal[120] = SDL_Color { 200, 180, 120, 255 };
	paletteTransparencyLookup[0][0] = 0;
	paletteTransparencyLookup[0][120] = 60;
	paletteTransparencyLookup[0][60] = 30;

	// Opaque black UI pixel (index 0) over black world pixel (index 0) stays opaque black!
	const auto opaqueBlackOverBlack = ResolveReliquaryMistUiPixelForTest(0, 0, 255, testPal);
	EXPECT_EQ(opaqueBlackOverBlack.r, 0);
	EXPECT_EQ(opaqueBlackOverBlack.g, 0);
	EXPECT_EQ(opaqueBlackOverBlack.b, 0);
	EXPECT_EQ(opaqueBlackOverBlack.a, 255);

	// 1-pass transRect over black world pixel darkens World+Mist with alpha 128 (even though pre==post==0!).
	const auto trans1OverBlack = ResolveReliquaryMistUiPixelForTest(0, 0, 1, testPal);
	EXPECT_EQ(trans1OverBlack.r, 0);
	EXPECT_EQ(trans1OverBlack.g, 0);
	EXPECT_EQ(trans1OverBlack.b, 0);
	EXPECT_EQ(trans1OverBlack.a, 128);

	// 2-pass stacked transRect over lit world pixel (120 -> 60 -> 30) resolves to alpha 192.
	const auto trans2OverLit = ResolveReliquaryMistUiPixelForTest(120, 30, 2, testPal);
	EXPECT_EQ(trans2OverLit.a, 192);

	// Non-CLX opaque border drawn on top of transRect resolves to opaque UI color.
	const auto borderOverTrans = ResolveReliquaryMistUiPixelForTest(120, 120, 1, testPal);
	EXPECT_EQ(borderOverTrans.a, 255);
	EXPECT_EQ(borderOverTrans.r, 200);

	// Untouched world pixel resolves to fully transparent UI pixel.
	const auto untouchedWorld = ResolveReliquaryMistUiPixelForTest(120, 120, 0, testPal);
	EXPECT_EQ(untouchedWorld.a, 0);

	// 6. Options & PartyHudTest compatibility guardrails.
	EXPECT_TRUE(prevMistOpt_);
	EXPECT_EQ(sgOptions.Eternal.GetEntries().size(), 5U);
	for (OptionEntryBase *entry : sgOptions.Graphics.GetEntries()) {
		const std::string name { entry->GetName() };
		EXPECT_NE(name, "Dungeon Fog");
		EXPECT_NE(name, "Ground Fog");
	}
	for (OptionEntryBase *entry : sgOptions.Eternal.GetEntries()) {
		const std::string name { entry->GetName() };
		EXPECT_NE(name, "Dungeon Fog");
		EXPECT_NE(name, "Ground Fog");
	}
}

// (h) Diagnostic-only performance readout (strictly skipped under ASan/UBSan, zero hard timing assertions).
TEST_F(ReliquaryMistTest, DiagnosticPerfReadout)
{
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_UNDEFINED__)
	constexpr bool kSanitizerBuild = true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
	constexpr bool kSanitizerBuild = true;
#else
	constexpr bool kSanitizerBuild = false;
#endif
#else
	constexpr bool kSanitizerBuild = false;
#endif

	if constexpr (kSanitizerBuild) {
		SUCCEED() << "Skipping diagnostic timing readout under sanitizer instrumentation.";
	} else {
		FillRectPieces(10, 10, 90, 90, kTestPieceFloor);
		MarkRectLitAndExplored(10, 10, 90, 90, 2);
		ResetReliquaryMistGridForTest(0.65F, true);

		constexpr int kSimIters = 100;
		const auto simStart = std::chrono::steady_clock::now();
		StepReliquaryMistSimulationForTest(kSimIters);
		const auto simEnd = std::chrono::steady_clock::now();
		const double simUsPerStep = std::chrono::duration<double, std::micro>(simEnd - simStart).count() / static_cast<double>(kSimIters);

		std::vector<uint8_t> rgba;
		constexpr int kRasterIters = 50;
		const auto rasterStart = std::chrono::steady_clock::now();
		for (int i = 0; i < kRasterIters; ++i) {
			RasterizeReliquaryMistBufferForTest(
			    1024, 576, { 30, 30 }, { 0, 0 }, kReliquaryLevel1, static_cast<float>(i) * 0.05F, rgba);
		}
		const auto rasterEnd = std::chrono::steady_clock::now();
		const double rasterUsPerFrame = std::chrono::duration<double, std::micro>(rasterEnd - rasterStart).count() / static_cast<double>(kRasterIters);

		// Diagnostic stdout readout only; intentionally no wall-clock EXPECT/ASSERT threshold.
		std::printf(
		    "[ReliquaryMistDiag] sim=%.1f us/step (112x112), raster=%.1f us/frame (512x288 half-res for 1024x576)\n",
		    simUsPerStep,
		    rasterUsPerFrame);
		EXPECT_FALSE(rgba.empty());
	}
}

} // namespace
} // namespace devilution
