/**
 * @file class_color_spans.hpp
 * @brief Shared whole-word class-name highlighter for Closed Realm system messages
 *        (Lobby System / Welcome / Announcement and in-game EventPlrMsg / Chat History).
 */

#pragma once

#include <cctype>
#include <cstdint>
#include <string_view>
#include <vector>

namespace devilution {

enum class ClassColorKind : uint8_t {
	Default = 0,
	Warrior,
	Rogue,
	Mage,
	Monk,
	Bard,
	Slayer,
};

struct ClassColorSpan {
	std::string_view text;
	ClassColorKind kind = ClassColorKind::Default;
};

namespace detail {

inline bool IsAsciiWordChar(unsigned char c) noexcept
{
	return std::isalnum(c) != 0 || c == '_';
}

inline bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept
{
	if (a.size() != b.size())
		return false;
	for (size_t i = 0; i < a.size(); ++i) {
		const unsigned char ca = static_cast<unsigned char>(a[i]);
		const unsigned char cb = static_cast<unsigned char>(b[i]);
		if (std::tolower(ca) != std::tolower(cb))
			return false;
	}
	return true;
}

inline ClassColorKind MatchClassColorWord(std::string_view word) noexcept
{
	if (word.size() < 4 || word.size() > 9)
		return ClassColorKind::Default;
	if (EqualsIgnoreCaseAscii(word, "warrior"))
		return ClassColorKind::Warrior;
	if (EqualsIgnoreCaseAscii(word, "rogue"))
		return ClassColorKind::Rogue;
	if (EqualsIgnoreCaseAscii(word, "sorcerer") || EqualsIgnoreCaseAscii(word, "mage"))
		return ClassColorKind::Mage;
	if (EqualsIgnoreCaseAscii(word, "monk"))
		return ClassColorKind::Monk;
	if (EqualsIgnoreCaseAscii(word, "bard"))
		return ClassColorKind::Bard;
	if (EqualsIgnoreCaseAscii(word, "slayer") || EqualsIgnoreCaseAscii(word, "barbarian"))
		return ClassColorKind::Slayer;
	return ClassColorKind::Default;
}

} // namespace detail

inline bool HasClassColorSpan(std::string_view input) noexcept
{
	const size_t n = input.size();
	size_t i = 0;
	while (i < n) {
		while (i < n && !detail::IsAsciiWordChar(static_cast<unsigned char>(input[i])))
			++i;
		const size_t start = i;
		while (i < n && detail::IsAsciiWordChar(static_cast<unsigned char>(input[i])))
			++i;
		if (i > start && detail::MatchClassColorWord(input.substr(start, i - start)) != ClassColorKind::Default)
			return true;
	}
	return false;
}

inline std::vector<ClassColorSpan> SplitClassColorSpans(std::string_view input)
{
	std::vector<ClassColorSpan> spans;
	if (input.empty())
		return spans;

	const size_t n = input.size();
	size_t plainStart = 0;
	size_t i = 0;

	while (i < n) {
		if (!detail::IsAsciiWordChar(static_cast<unsigned char>(input[i]))) {
			++i;
			continue;
		}
		const size_t wordStart = i;
		while (i < n && detail::IsAsciiWordChar(static_cast<unsigned char>(input[i])))
			++i;
		const size_t wordLen = i - wordStart;
		const ClassColorKind kind = detail::MatchClassColorWord(input.substr(wordStart, wordLen));
		if (kind != ClassColorKind::Default) {
			if (wordStart > plainStart) {
				spans.push_back(ClassColorSpan { input.substr(plainStart, wordStart - plainStart), ClassColorKind::Default });
			}
			spans.push_back(ClassColorSpan { input.substr(wordStart, wordLen), kind });
			plainStart = i;
		}
	}

	if (plainStart < n) {
		spans.push_back(ClassColorSpan { input.substr(plainStart, n - plainStart), ClassColorKind::Default });
	}
	return spans;
}

} // namespace devilution
