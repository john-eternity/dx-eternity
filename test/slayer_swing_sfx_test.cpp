#include <array>
#include <cstdio>
#include <cstring>

#include "engine/swing_sfx.hpp"

namespace {

using namespace devilution;

int gFailures = 0;

void Check(bool cond, const char *expr, int line)
{
	if (!cond) {
		std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
		++gFailures;
	}
}

#define EXPECT_TRUE(cond) Check((cond), #cond, __LINE__)

void TestSlayerSwingPaths()
{
	EXPECT_TRUE(kSwingSfxVariantCount == 3);
	EXPECT_TRUE(std::strcmp(kSlayerSwingSfxPathsBackslash[0], "sfx\\misc\\slayer-swing01.wav") == 0);
	EXPECT_TRUE(std::strcmp(kSlayerSwingSfxPathsBackslash[1], "sfx\\misc\\slayer-swing02.wav") == 0);
	EXPECT_TRUE(std::strcmp(kSlayerSwingSfxPathsBackslash[2], "sfx\\misc\\slayer-swing03.wav") == 0);
	EXPECT_TRUE(std::strcmp(kSlayerSwingSfxPathsSlash[0], "sfx/misc/slayer-swing01.wav") == 0);
	EXPECT_TRUE(std::strcmp(kSlayerSwingSfxPathsSlash[1], "sfx/misc/slayer-swing02.wav") == 0);
	EXPECT_TRUE(std::strcmp(kSlayerSwingSfxPathsSlash[2], "sfx/misc/slayer-swing03.wav") == 0);
}

void TestSlayerWeaponGating()
{
	// Slayer with sword or axe in left, right, or both hands -> true
	EXPECT_TRUE(ShouldUseSlayerSwingSfx(/*isSlayerClass=*/true, /*leftIsSwordOrAxe=*/true, /*rightIsSwordOrAxe=*/false));
	EXPECT_TRUE(ShouldUseSlayerSwingSfx(/*isSlayerClass=*/true, /*leftIsSwordOrAxe=*/false, /*rightIsSwordOrAxe=*/true));
	EXPECT_TRUE(ShouldUseSlayerSwingSfx(/*isSlayerClass=*/true, /*leftIsSwordOrAxe=*/true, /*rightIsSwordOrAxe=*/true));

	// Slayer with mace / club / staff / shield / unarmed -> false
	EXPECT_TRUE(!ShouldUseSlayerSwingSfx(/*isSlayerClass=*/true, /*leftIsSwordOrAxe=*/false, /*rightIsSwordOrAxe=*/false));

	// Non-Slayer classes (Warrior/Rogue/Sorcerer/Monk/Bard) even with sword/axe -> false
	EXPECT_TRUE(!ShouldUseSlayerSwingSfx(/*isSlayerClass=*/false, /*leftIsSwordOrAxe=*/true, /*rightIsSwordOrAxe=*/false));
	EXPECT_TRUE(!ShouldUseSlayerSwingSfx(/*isSlayerClass=*/false, /*leftIsSwordOrAxe=*/false, /*rightIsSwordOrAxe=*/true));
	EXPECT_TRUE(!ShouldUseSlayerSwingSfx(/*isSlayerClass=*/false, /*leftIsSwordOrAxe=*/true, /*rightIsSwordOrAxe=*/true));
	EXPECT_TRUE(!ShouldUseSlayerSwingSfx(/*isSlayerClass=*/false, /*leftIsSwordOrAxe=*/false, /*rightIsSwordOrAxe=*/false));
}

void TestSelectorNonRepeatingAndFallback()
{
	SwingSfxSelector selector(0x123456789ABCDEF0ULL);

	// 0 available -> -1 (graceful fallback to standard swing)
	const std::array<bool, kSwingSfxVariantCount> none = { false, false, false };
	EXPECT_TRUE(selector.PickNext(none) == -1);

	// 1 available -> always picks that variant
	const std::array<bool, kSwingSfxVariantCount> onlyTwo = { false, true, false };
	EXPECT_TRUE(selector.PickNext(onlyTwo) == 1);
	EXPECT_TRUE(selector.PickNext(onlyTwo) == 1);

	// All 3 available -> never repeats consecutively, hits all 3 variants over 60 picks
	selector.Reset();
	const std::array<bool, kSwingSfxVariantCount> allThree = { true, true, true };
	std::array<int, kSwingSfxVariantCount> counts = { 0, 0, 0 };
	int prev = -1;
	for (int i = 0; i < 60; ++i) {
		const int idx = selector.PickNext(allThree);
		EXPECT_TRUE(idx >= 0 && idx < 3);
		EXPECT_TRUE(idx != prev);
		counts[static_cast<std::size_t>(idx)]++;
		prev = idx;
	}
	EXPECT_TRUE(counts[0] > 0 && counts[1] > 0 && counts[2] > 0);

	// Debounce preference: prefers non-repeating ready variant
	selector.Reset();
	const std::array<bool, kSwingSfxVariantCount> pref = { false, false, true };
	EXPECT_TRUE(selector.PickNext(allThree, &pref) == 2);
}

} // namespace

int main()
{
	TestSlayerSwingPaths();
	TestSlayerWeaponGating();
	TestSelectorNonRepeatingAndFallback();

	if (gFailures == 0) {
		std::printf("ALL SLAYER SWING SFX TESTS PASSED\n");
		return 0;
	}
	std::fprintf(stderr, "SLAYER SWING SFX TESTS FAILED (%d failures)\n", gFailures);
	return 1;
}
