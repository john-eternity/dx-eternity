/**
 * @file monhealthbar.h
 *
 * Adds monster health bar QoL feature
 */
#pragma once

#include "DiabloUI/ui_flags.hpp"

namespace devilution {

struct Monster;
struct Surface;

void InitMonsterHealthBar();
void FreeMonsterHealthBar();

UiFlags GetMonsterHealthBarNameColor(const Monster &monster);
void DrawMonsterHealthBar(const Surface &out);

} // namespace devilution
