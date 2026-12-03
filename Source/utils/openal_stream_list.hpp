#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace devilution {

template <typename T>
inline void RegisterTrackedPointer(std::vector<T *> &list, T *ptr)
{
	if (ptr == nullptr)
		return;
	if (std::find(list.begin(), list.end(), ptr) == list.end()) {
		list.push_back(ptr);
	}
}

template <typename T>
inline bool UnregisterTrackedPointer(std::vector<T *> &list, T *ptr)
{
	auto it = std::find(list.begin(), list.end(), ptr);
	if (it == list.end())
		return false;
	*it = list.back();
	list.pop_back();
	return true;
}

template <typename T>
inline bool ReplaceTrackedPointer(std::vector<T *> &list, T *oldPtr, T *newPtr)
{
	auto it = std::find(list.begin(), list.end(), oldPtr);
	if (it == list.end())
		return false;
	if (newPtr == nullptr || std::find(list.begin(), list.end(), newPtr) != list.end()) {
		*it = list.back();
		list.pop_back();
	} else {
		*it = newPtr;
	}
	return true;
}

/**
 * @brief Safely pumps a swap-and-pop tracked pointer vector whose step callback may
 *        re-entrantly unregister the active element (for example via ReleaseVoiceLocked).
 *
 * Never performs a blind swap-and-pop after stepFn returns false; instead uses idempotent
 * pointer-based removal so an already-emptied or shrunk vector can never underflow or evict
 * an unrelated live element.
 */
template <typename T, typename StepFn>
inline void PumpTrackedPointers(std::vector<T *> &list, StepFn &&stepFn)
{
	std::size_t i = 0;
	while (i < list.size()) {
		T *ptr = list[i];
		if (ptr == nullptr) {
			list[i] = list.back();
			list.pop_back();
			continue;
		}
		if (stepFn(ptr)) {
			if (i < list.size() && list[i] == ptr) {
				++i;
			}
		} else {
			const bool removedNow = UnregisterTrackedPointer(list, ptr);
			if (!removedNow && i < list.size() && list[i] == ptr) {
				list[i] = list.back();
				list.pop_back();
			}
		}
	}
}

} // namespace devilution
