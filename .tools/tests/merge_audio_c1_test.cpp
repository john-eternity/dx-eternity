#include <gtest/gtest.h>

#include <climits>
#include <limits>

#include "engine/audio_config_utils.hpp"

namespace devilution {
namespace {

TEST(AudioConfigDefaultsTest, DefaultOptionsMatchOpenAlPhase3Contract)
{
	EXPECT_EQ(kDefaultReverbLevel, ReverbLevel::Normal);
	EXPECT_EQ(kDefaultAudioOutputMode, AudioOutputMode::Auto);
}

TEST(AudioOutputIniResolutionTest, ResolvesExplicitAudioOutputAndLegacyHrtfFallback)
{
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline(nullptr, nullptr), AudioOutputMode::Auto);

	// Explicit Audio Output values (numeric + case-insensitive text + whitespace)
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("0", nullptr), AudioOutputMode::Auto);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("  Auto \r\n", nullptr), AudioOutputMode::Auto);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("1", nullptr), AudioOutputMode::Speakers);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("Speakers", nullptr), AudioOutputMode::Speakers);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("2", nullptr), AudioOutputMode::Headphones);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("\tHEADPHONES ", nullptr), AudioOutputMode::Headphones);

	// Explicit Audio Output takes precedence over legacy HRTF key
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("1", "1"), AudioOutputMode::Speakers);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("auto", "1"), AudioOutputMode::Auto);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("2", "0"), AudioOutputMode::Headphones);

	// Legacy HRTF migration when Audio Output is absent
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline(nullptr, "0"), AudioOutputMode::Speakers);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline(nullptr, "false"), AudioOutputMode::Speakers);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline(nullptr, "OFF"), AudioOutputMode::Speakers);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline(nullptr, "1"), AudioOutputMode::Headphones);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline(nullptr, "true"), AudioOutputMode::Headphones);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline(nullptr, "ON"), AudioOutputMode::Headphones);

	// Invalid / out-of-range values clamp safely to Auto
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("99", "1"), AudioOutputMode::Auto);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("-1", "1"), AudioOutputMode::Auto);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("invalid", "1"), AudioOutputMode::Auto);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline("", "1"), AudioOutputMode::Auto);
	EXPECT_EQ(ResolveAudioOutputModeFromIniValuesInline(nullptr, "invalid"), AudioOutputMode::Auto);
}

TEST(FocusMuteGainTest, ListenerAndVoiceGainToggleCleanlyWithoutLosingFadeOrMuteState)
{
	EXPECT_FLOAT_EQ(ComputeOpenAlListenerGain(true), 1.0F);
	EXPECT_FLOAT_EQ(ComputeOpenAlListenerGain(false), 0.0F);

	// Normal focused voice and mid-3s-fade Lobby music
	EXPECT_FLOAT_EQ(ComputeEffectiveOpenAlVoiceGain(0.8F, 1.0F, /*muted=*/false, /*windowFocused=*/true), 0.8F);
	EXPECT_FLOAT_EQ(ComputeEffectiveOpenAlVoiceGain(0.8F, 0.25F, /*muted=*/false, /*windowFocused=*/true), 0.2F);

	// Unfocused silences voice cleanly without mutating savedGain/fadeScale
	EXPECT_FLOAT_EQ(ComputeEffectiveOpenAlVoiceGain(0.8F, 1.0F, /*muted=*/false, /*windowFocused=*/false), 0.0F);
	EXPECT_FLOAT_EQ(ComputeEffectiveOpenAlVoiceGain(0.8F, 0.25F, /*muted=*/false, /*windowFocused=*/false), 0.0F);

	// Refocus restores exact savedGain * fadeScale
	EXPECT_FLOAT_EQ(ComputeEffectiveOpenAlVoiceGain(0.8F, 0.25F, /*muted=*/false, /*windowFocused=*/true), 0.2F);

	// Explicitly muted voice remains silent even when focused
	EXPECT_FLOAT_EQ(ComputeEffectiveOpenAlVoiceGain(0.8F, 1.0F, /*muted=*/true, /*windowFocused=*/true), 0.0F);

	// Non-finite and out-of-range inputs are safely clamped
	EXPECT_FLOAT_EQ(ComputeEffectiveOpenAlVoiceGain(std::numeric_limits<float>::quiet_NaN(), 1.0F, false, true), 0.0F);
	EXPECT_FLOAT_EQ(ComputeEffectiveOpenAlVoiceGain(1.0F, std::numeric_limits<float>::infinity(), false, true), 0.0F);
	EXPECT_FLOAT_EQ(ComputeEffectiveOpenAlVoiceGain(1.5F, 2.0F, false, true), 1.0F);
	EXPECT_FLOAT_EQ(ComputeEffectiveOpenAlVoiceGain(-0.5F, 1.0F, false, true), 0.0F);
}

TEST(FocusMuteGainTest, CavesLavaLoopSyncsOnFocusTransitionsEvenWhileStationary)
{
	// Stationary and already playing while focused -> no redundant update
	EXPECT_FALSE(ShouldSyncLoopingLavaAudio(/*isPlaying=*/true, -400, -405, /*lastFocused=*/true, /*currentFocused=*/true));

	// Window loses focus while stationary -> must sync to mute loop
	EXPECT_TRUE(ShouldSyncLoopingLavaAudio(/*isPlaying=*/true, -400, -400, /*lastFocused=*/true, /*currentFocused=*/false));

	// Window stays unfocused and stationary -> no redundant update
	EXPECT_FALSE(ShouldSyncLoopingLavaAudio(/*isPlaying=*/true, -400, -400, /*lastFocused=*/false, /*currentFocused=*/false));

	// Window regains focus while stationary -> must sync to unmute loop without losing playback position
	EXPECT_TRUE(ShouldSyncLoopingLavaAudio(/*isPlaying=*/true, -400, -400, /*lastFocused=*/false, /*currentFocused=*/true));

	// Not playing, uninitialized, or volume step >= 8 mB -> must sync
	EXPECT_TRUE(ShouldSyncLoopingLavaAudio(/*isPlaying=*/false, -400, -400, true, true));
	EXPECT_TRUE(ShouldSyncLoopingLavaAudio(/*isPlaying=*/true, INT32_MIN, -400, true, true));
	EXPECT_TRUE(ShouldSyncLoopingLavaAudio(/*isPlaying=*/true, -400, -408, true, true));
}

} // namespace
} // namespace devilution
