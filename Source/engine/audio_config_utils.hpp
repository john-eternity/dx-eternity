/**
 * @file audio_config_utils.hpp
 *
 * Pure C++17 audio configuration, INI resolution, and focus-mute gain helpers
 * shared by the OpenAL/EFX audio pipeline, options loader, and unit tests.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace devilution {

enum class ReverbLevel : uint8_t {
	Off = 0,
	Normal = 1,
	High = 2,
};

enum class AudioOutputMode : uint8_t {
	Auto = 0,
	Speakers = 1,
	Headphones = 2,
};

constexpr ReverbLevel kDefaultReverbLevel = ReverbLevel::Normal;
constexpr AudioOutputMode kDefaultAudioOutputMode = AudioOutputMode::Auto;

inline AudioOutputMode ResolveAudioOutputModeFromIniValuesInline(const char *audioOutputRaw, const char *legacyHrtfRaw)
{
	auto normalize = [](const char *raw) -> std::string {
		std::string s = (raw != nullptr) ? raw : "";
		size_t start = 0;
		while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n'))
			++start;
		size_t end = s.size();
		while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n'))
			--end;
		std::string out = s.substr(start, end - start);
		for (char &ch : out) {
			if (ch >= 'A' && ch <= 'Z')
				ch = static_cast<char>(ch - 'A' + 'a');
		}
		return out;
	};

	if (audioOutputRaw != nullptr) {
		const std::string val = normalize(audioOutputRaw);
		if (val == "0" || val == "auto")
			return AudioOutputMode::Auto;
		if (val == "1" || val == "speakers")
			return AudioOutputMode::Speakers;
		if (val == "2" || val == "headphones")
			return AudioOutputMode::Headphones;
		// Safely clamp any invalid/out-of-range INI value to Auto.
		return AudioOutputMode::Auto;
	}

	if (legacyHrtfRaw != nullptr) {
		const std::string val = normalize(legacyHrtfRaw);
		if (val == "0" || val == "false" || val == "off")
			return AudioOutputMode::Speakers;
		if (val == "1" || val == "true" || val == "on")
			return AudioOutputMode::Headphones;
		// Safely clamp any invalid legacy value to Auto.
		return AudioOutputMode::Auto;
	}

	return AudioOutputMode::Auto;
}

inline float ComputeOpenAlListenerGain(bool windowFocused)
{
	return windowFocused ? 1.0F : 0.0F;
}

inline float ComputeEffectiveOpenAlVoiceGain(float savedGain, float fadeScale, bool muted, bool windowFocused)
{
	if (muted || !windowFocused)
		return 0.0F;
	if (!std::isfinite(savedGain) || !std::isfinite(fadeScale))
		return 0.0F;
	const float clampedSaved = std::clamp(savedGain, 0.0F, 1.0F);
	const float clampedFade = std::clamp(fadeScale, 0.0F, 1.0F);
	return clampedSaved * clampedFade;
}

inline bool ShouldSyncLoopingLavaAudio(bool isPlaying, int lastMillibel, int targetMillibel, bool lastFocused, bool currentFocused)
{
	if (currentFocused != lastFocused)
		return true;
	if (!isPlaying)
		return true;
	if (lastMillibel == INT32_MIN)
		return true;
	return std::abs(targetMillibel - lastMillibel) >= 8;
}

} // namespace devilution
