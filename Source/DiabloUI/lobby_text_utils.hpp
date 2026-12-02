#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace devilution {

/**
 * @brief Move-only RAII wrapper for GPU texture handles (A3C-02 / A3C-09).
 *        Automatically destroys owned handles on scope exit, prevents double-free
 *        copies, and supports Detach() when the owning renderer was already freed.
 */
template <typename HandleT, void (*DestroyFn)(HandleT)>
struct ManagedTextureHandle {
	HandleT tex = nullptr;
	int w = 0;
	int h = 0;

	ManagedTextureHandle() = default;

	~ManagedTextureHandle()
	{
		Destroy();
	}

	ManagedTextureHandle(const ManagedTextureHandle &) = delete;
	ManagedTextureHandle &operator=(const ManagedTextureHandle &) = delete;

	ManagedTextureHandle(ManagedTextureHandle &&other) noexcept
	    : tex(other.tex)
	    , w(other.w)
	    , h(other.h)
	{
		other.tex = nullptr;
		other.w = 0;
		other.h = 0;
	}

	ManagedTextureHandle &operator=(ManagedTextureHandle &&other) noexcept
	{
		if (this != &other) {
			Destroy();
			tex = other.tex;
			w = other.w;
			h = other.h;
			other.tex = nullptr;
			other.w = 0;
			other.h = 0;
		}
		return *this;
	}

	void Destroy() noexcept
	{
		if (tex != nullptr) {
			DestroyFn(tex);
			tex = nullptr;
		}
		w = 0;
		h = 0;
	}

	void Detach() noexcept
	{
		tex = nullptr;
		w = 0;
		h = 0;
	}
};

/**
 * @brief Bounds-checked ASCII clipboard/text input sanitizer for Eternity Lobby
 *        inputs (A3C-06). Stops scanning immediately once maxLen bytes are collected.
 */
inline std::string FilterLobbyAsciiInput(const char *utf8Text, std::size_t maxLen, bool digitsOnly)
{
	std::string filtered;
	if (utf8Text == nullptr || maxLen == 0)
		return filtered;

	filtered.reserve(maxLen < 256U ? maxLen : 256U);
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(utf8Text);
	     *p != 0 && filtered.size() < maxLen;
	     ++p) {
		if (digitsOnly) {
			if (*p >= '0' && *p <= '9') {
				filtered.push_back(static_cast<char>(*p));
			}
			continue;
		}
		if (*p == '\r' || *p == '\n' || *p == '\t') {
			if (*p == '\r' && *(p + 1) == '\n')
				++p;
			filtered.push_back(' ');
		} else if (*p >= 0x20U && *p <= 0x7EU) {
			filtered.push_back(static_cast<char>(*p));
		}
	}
	return filtered;
}

/**
 * @brief Bounds-checked printable ASCII sanitizer (0x20..0x7E) for the in-game
 *        feedback dialog (A3C-06). Stops scanning immediately once maxChars are collected.
 */
inline std::string FilterFeedbackAsciiInput(const char *raw, std::size_t maxChars)
{
	std::string clean;
	if (raw == nullptr || raw[0] == '\0' || maxChars == 0)
		return clean;

	clean.reserve(maxChars < 256U ? maxChars : 256U);
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(raw);
	     *p != '\0' && clean.size() < maxChars;
	     ++p) {
		const unsigned char ch = *p;
		if (ch == '\r' || ch == '\n' || ch == '\t') {
			if (ch == '\r' && *(p + 1) == '\n')
				++p;
			clean.push_back(' ');
		} else if (ch >= 0x20U && ch <= 0x7EU) {
			clean.push_back(static_cast<char>(ch));
		}
	}
	return clean;
}

} // namespace devilution
