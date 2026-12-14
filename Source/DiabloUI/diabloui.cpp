#include "DiabloUI/diabloui.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>

#include <fmt/format.h>

#include "DiabloUI/button.h"
#include "DiabloUI/dialogs.h"
#include "DiabloUI/eternity_lobby.hpp"
#include "DiabloUI/scrollbar.h"
#include "controls/controller.h"
#include "controls/devices/kbcontroller.h"
#include "controls/input.h"
#include "controls/menu_controls.h"
#include "controls/plrctrls.h"
#include "diablo.h"
#include "discord/discord.h"
#include "engine/assets.hpp"
#include "engine/clx_sprite.hpp"
#include "engine/dx.h"
#include "engine/load_pcx.hpp"
#include "engine/render/animated_gif.hpp"
#include "engine/render/clx_render.hpp"
#include "hwcursor.hpp"
#include "utils/display.h"
#include "utils/language.h"
#include "utils/log.hpp"
#include "utils/pcx_to_clx.hpp"
#include "utils/png.h"
#include "utils/sdl_compat.h"
#include "utils/sdl_geometry.h"
#include "utils/sdl_wrap.h"
#include "utils/str_cat.hpp"
#include "utils/stubs.h"
#include "utils/surface_to_clx.hpp"
#include "utils/utf8.hpp"

#ifdef __SWITCH__
// for virtual keyboard on Switch
#include "platform/switch/keyboard.h"
#endif
#ifdef __vita__
// for virtual keyboard on Vita
#include "platform/vita/keyboard.h"
#endif
#ifdef __3DS__
// for virtual keyboard on 3DS
#include "platform/ctr/keyboard.h"
#endif

namespace devilution {

OptionalOwnedClxSpriteList ArtLogo;
OptionalOwnedClxSpriteList DifficultyIndicator;

std::array<OptionalOwnedClxSpriteList, 3> ArtFocus;

OptionalOwnedClxSpriteList ArtBackgroundWidescreen;
OptionalOwnedClxSpriteList ArtBackground;
OptionalOwnedClxSpriteList ArtCursor;

bool textInputActive = true;
std::size_t SelectedItem = 0;

namespace {

OptionalOwnedClxSpriteList ArtHero;
std::array<uint8_t, enum_size<HeroClass>::value + 1> ArtHeroPortraitOrder;
std::array<OptionalOwnedClxSpriteList, enum_size<HeroClass>::value + 1> ArtHeroOverrides;

std::size_t SelectedItemMax;
std::size_t ListViewportSize = 1;
std::size_t listOffset = 0;

void (*gfnListFocus)(int value);
void (*gfnListSelect)(int value);
void (*gfnListEsc)();
void (*gfnFullscreen)();
bool (*gfnListYesNo)();
std::vector<UiItemBase *> gUiItems;
UiList *gUiList = nullptr;
bool UiItemsWraps;
char *UiTextInput;
int UiTextInputLen;
bool UiTextInputMasked = false;
bool UiTextInputAllSelected = false;
bool allowEmptyTextInput = false;

uint32_t fadeTc;
int fadeValue = 0;

struct ScrollBarState {
	bool upArrowPressed;
	bool downArrowPressed;

	ScrollBarState()
	{
		upArrowPressed = false;
		downArrowPressed = false;
	}
} scrollBarState;

void AdjustListOffset(std::size_t itemIndex)
{
	if (itemIndex >= listOffset + ListViewportSize)
		listOffset = itemIndex - (ListViewportSize - 1);
	if (itemIndex < listOffset)
		listOffset = itemIndex;
}

} // namespace

void UiInitList(void (*fnFocus)(int value), void (*fnSelect)(int value), void (*fnEsc)(), const std::vector<std::unique_ptr<UiItemBase>> &items, bool itemsWraps, void (*fnFullscreen)(), bool (*fnYesNo)(), size_t selectedItem /*= 0*/)
{
	SelectedItem = selectedItem;
	SelectedItemMax = 0;
	ListViewportSize = 0;
	gfnListFocus = fnFocus;
	gfnListSelect = fnSelect;
	gfnListEsc = fnEsc;
	gfnFullscreen = fnFullscreen;
	gfnListYesNo = fnYesNo;
	gUiList = nullptr;
	UiTextInput = nullptr;
	UiTextInputLen = 0;
	UiTextInputMasked = false;
	UiTextInputAllSelected = false;
	allowEmptyTextInput = false;
	gUiItems.clear();
	for (const auto &item : items)
		gUiItems.push_back(item.get());
	UiItemsWraps = itemsWraps;
	listOffset = 0;
	if (fnFocus != nullptr)
		fnFocus(selectedItem);

#ifndef __SWITCH__
	SDL_StopTextInput(); // input is enabled by default
#endif
	textInputActive = false;
	UiScrollbar *uiScrollbar = nullptr;
	for (const auto &item : items) {
		if (item->IsType(UiType::Edit)) {
			auto *pItemUIEdit = static_cast<UiEdit *>(item.get());
			SDL_SetTextInputRect(&item->m_rect);
			textInputActive = true;
			allowEmptyTextInput = pItemUIEdit->m_allowEmpty;
#ifdef __SWITCH__
			switch_start_text_input(pItemUIEdit->m_hint, pItemUIEdit->m_value, pItemUIEdit->m_max_length);
#elif defined(__vita__)
			vita_start_text_input(pItemUIEdit->m_hint, pItemUIEdit->m_value, pItemUIEdit->m_max_length);
#elif defined(__3DS__)
			ctr_vkbdInput(pItemUIEdit->m_hint, pItemUIEdit->m_value, pItemUIEdit->m_value, pItemUIEdit->m_max_length);
#else
			SDL_StartTextInput();
#endif
			UiTextInput = pItemUIEdit->m_value;
			UiTextInputLen = pItemUIEdit->m_max_length;
			UiTextInputMasked = pItemUIEdit->m_masked;
			UiTextInputAllSelected = false;
		} else if (item->IsType(UiType::List)) {
			auto *uiList = static_cast<UiList *>(item.get());
			SelectedItemMax = uiList->m_vecItems.empty() ? 0 : (uiList->m_vecItems.size() - 1);
			ListViewportSize = uiList->viewportSize;
			gUiList = uiList;
			if (!uiList->m_vecItems.empty() && selectedItem <= SelectedItemMax && HasAnyOf(uiList->GetItem(selectedItem)->uiFlags, UiFlags::NeedsNextElement))
				AdjustListOffset(selectedItem + 1);
		} else if (item->IsType(UiType::Scrollbar)) {
			uiScrollbar = static_cast<UiScrollbar *>(item.get());
		}
	}

	AdjustListOffset(selectedItem);

	if (uiScrollbar != nullptr) {
		if (ListViewportSize >= static_cast<std::size_t>(SelectedItemMax + 1)) {
			uiScrollbar->Hide();
		} else {
			uiScrollbar->Show();
		}
	}
}

void UiRenderListItems()
{
	UiRenderItems(gUiItems);
}

void UiInitList_clear()
{
	SelectedItem = 0;
	SelectedItemMax = 0;
	ListViewportSize = 1;
	gfnListFocus = nullptr;
	gfnListSelect = nullptr;
	gfnListEsc = nullptr;
	gfnFullscreen = nullptr;
	gfnListYesNo = nullptr;
	gUiList = nullptr;
	if (textInputActive) {
#ifndef __SWITCH__
		SDL_StopTextInput();
#endif
	}
	textInputActive = false;
	allowEmptyTextInput = false;
	UiTextInput = nullptr;
	UiTextInputLen = 0;
	UiTextInputMasked = false;
	UiTextInputAllSelected = false;
	gUiItems.clear();
	UiItemsWraps = false;
}

void UiPlayMoveSound()
{
	effects_play_sound(IS_TITLEMOV);
}

void UiPlaySelectSound()
{
	effects_play_sound(IS_TITLSLCT);
}

namespace {

void UiFocus(std::size_t itemIndex, bool checkUp, bool ignoreItemsWraps = false)
{
	if (gUiList == nullptr || gUiList->m_vecItems.empty())
		return;
	if (itemIndex >= gUiList->m_vecItems.size())
		itemIndex = gUiList->m_vecItems.size() - 1;
	if (SelectedItem == itemIndex)
		return;

	AdjustListOffset(itemIndex);

	const std::size_t maxAttempts = gUiList->m_vecItems.size() * 2 + 1;
	std::size_t attempts = 0;
	const auto *pItem = gUiList->GetItem(itemIndex);
	while (HasAnyOf(pItem->uiFlags, UiFlags::ElementHidden | UiFlags::ElementDisabled)) {
		if (++attempts > maxAttempts)
			return;
		if (checkUp) {
			if (itemIndex > 0)
				itemIndex -= 1;
			else if (UiItemsWraps && !ignoreItemsWraps)
				itemIndex = SelectedItemMax;
			else
				checkUp = false;
		} else {
			if (itemIndex < SelectedItemMax)
				itemIndex += 1;
			else if (UiItemsWraps && !ignoreItemsWraps)
				itemIndex = 0;
			else
				checkUp = true;
		}
		if (itemIndex >= gUiList->m_vecItems.size())
			return;
		pItem = gUiList->GetItem(itemIndex);
	}

	if (HasAnyOf(pItem->uiFlags, UiFlags::NeedsNextElement))
		AdjustListOffset(itemIndex + 1);
	AdjustListOffset(itemIndex);

	SelectedItem = itemIndex;

	UiPlayMoveSound();

	if (gfnListFocus != nullptr)
		gfnListFocus(itemIndex);
}

void UiFocusUp()
{
	if (gUiList == nullptr || gUiList->m_vecItems.empty())
		return;
	if (SelectedItem > 0)
		UiFocus(SelectedItem - 1, true);
	else if (UiItemsWraps)
		UiFocus(SelectedItemMax, true);
}

void UiFocusDown()
{
	if (gUiList == nullptr || gUiList->m_vecItems.empty())
		return;
	if (SelectedItem < SelectedItemMax)
		UiFocus(SelectedItem + 1, false);
	else if (UiItemsWraps)
		UiFocus(0, false);
}

// UiFocusPageUp/Down mimics the slightly weird behaviour of actual Diablo.

void UiFocusPageUp()
{
	if (gUiList == nullptr || gUiList->m_vecItems.empty())
		return;
	if (listOffset == 0) {
		UiFocus(0, true, true);
	} else {
		const std::size_t relpos = SelectedItem - listOffset;
		std::size_t prevPageStart = SelectedItem - relpos;
		if (prevPageStart >= ListViewportSize)
			prevPageStart -= ListViewportSize;
		else
			prevPageStart = 0;
		AdjustListOffset(prevPageStart);
		UiFocus(listOffset + relpos, true, true);
	}
}

void UiFocusPageDown()
{
	if (gUiList == nullptr || gUiList->m_vecItems.empty())
		return;
	if (listOffset + ListViewportSize > static_cast<std::size_t>(SelectedItemMax)) {
		UiFocus(SelectedItemMax, false, true);
	} else {
		const std::size_t relpos = SelectedItem - listOffset;
		std::size_t nextPageEnd = SelectedItem + (ListViewportSize - relpos - 1);
		if (nextPageEnd + ListViewportSize <= static_cast<std::size_t>(SelectedItemMax))
			nextPageEnd += ListViewportSize;
		else
			nextPageEnd = SelectedItemMax;
		AdjustListOffset(nextPageEnd);
		UiFocus(listOffset + relpos, false, true);
	}
}

void SelheroCatToName(const char *inBuf, char *outBuf, int cnt)
{
	size_t outLen = strlen(outBuf);
	char *dest = outBuf + outLen;
	size_t destCount = cnt - outLen;
	CopyUtf8(dest, inBuf, destCount);
}

bool HandleMenuAction(MenuAction menuAction)
{
	switch (menuAction) {
	case MenuAction_SELECT:
		UiFocusNavigationSelect();
		return true;
	case MenuAction_UP:
		UiFocusUp();
		return true;
	case MenuAction_DOWN:
		UiFocusDown();
		return true;
	case MenuAction_PAGE_UP:
		UiFocusPageUp();
		return true;
	case MenuAction_PAGE_DOWN:
		UiFocusPageDown();
		return true;
	case MenuAction_DELETE:
		UiFocusNavigationYesNo();
		return true;
	case MenuAction_BACK:
		if (gfnListEsc == nullptr)
			return false;
		UiFocusNavigationEsc();
		return true;
	default:
		return false;
	}
}

void UiOnBackgroundChange()
{
	fadeTc = 0;
	fadeValue = 0;

	BlackPalette();

	if (IsHardwareCursorEnabled() && ArtCursor && ControlDevice == ControlTypes::KeyboardAndMouse && GetCurrentCursorInfo().type() != CursorType::UserInterface) {
		SetHardwareCursor(CursorInfo::UserInterfaceCursor());
	}

	SDL_FillRect(DiabloUiSurface(), nullptr, 0x000000);
	if (DiabloUiSurface() == PalSurface)
		BltFast(nullptr, nullptr);
	RenderPresent();
}

} // namespace

void UiFocusNavigation(SDL_Event *event)
{
	switch (event->type) {
	case SDL_KEYUP:
	case SDL_MOUSEBUTTONUP:
	case SDL_MOUSEMOTION:
#ifndef USE_SDL1
	case SDL_MOUSEWHEEL:
#endif
	case SDL_JOYBUTTONUP:
	case SDL_JOYAXISMOTION:
	case SDL_JOYBALLMOTION:
	case SDL_JOYHATMOTION:
#ifndef USE_SDL1
	case SDL_FINGERUP:
	case SDL_FINGERMOTION:
	case SDL_CONTROLLERBUTTONUP:
	case SDL_CONTROLLERAXISMOTION:
	case SDL_WINDOWEVENT:
#endif
	case SDL_SYSWMEVENT:
		mainmenu_restart_repintro();
		break;
	}

	bool menuActionHandled = false;
	for (MenuAction menuAction : GetMenuActions(*event))
		menuActionHandled |= HandleMenuAction(menuAction);
	if (menuActionHandled)
		return;

#if SDL_VERSION_ATLEAST(2, 0, 0)
	if (event->type == SDL_MOUSEWHEEL) {
		if (event->wheel.y > 0) {
			UiFocusUp();
		} else if (event->wheel.y < 0) {
			UiFocusDown();
		}
		return;
	}
#else
	if (event->type == SDL_MOUSEBUTTONDOWN) {
		switch (event->button.button) {
		case SDL_BUTTON_WHEELUP:
			UiFocusUp();
			return;
		case SDL_BUTTON_WHEELDOWN:
			UiFocusDown();
			return;
		}
	}
#endif

	if (textInputActive && UiTextInput != nullptr) {
		switch (event->type) {
		case SDL_KEYDOWN: {
			const SDL_Keycode sym = event->key.keysym.sym;
#ifndef USE_SDL1
			const SDL_Keymod mod = SDL_GetModState();
			const bool ctrlHeld = (mod & (KMOD_CTRL | KMOD_GUI)) != 0;
			const bool shiftHeld = (mod & KMOD_SHIFT) != 0;

			if (sym == SDLK_a && ctrlHeld) {
				UiTextInputAllSelected = (UiTextInput[0] != '\0');
				return;
			}
			if (sym == SDLK_c && ctrlHeld) {
				if (UiTextInput[0] != '\0') {
					SDL_SetClipboardText(UiTextInput);
				}
				return;
			}
			if (sym == SDLK_x && ctrlHeld) {
				if (UiTextInput[0] != '\0') {
					SDL_SetClipboardText(UiTextInput);
					UiTextInput[0] = '\0';
					UiTextInputAllSelected = false;
				}
				return;
			}
			if ((sym == SDLK_v && ctrlHeld) || (sym == SDLK_INSERT && shiftHeld)) {
				char *clipboard = SDL_GetClipboardText();
				if (clipboard == nullptr) {
					Log("{}", SDL_GetError());
				} else {
					if (UiTextInputAllSelected) {
						UiTextInput[0] = '\0';
						UiTextInputAllSelected = false;
					}
					std::string clean;
					for (const char *p = clipboard; *p != '\0'; ++p) {
						if (*p == '\r' || *p == '\n' || *p == '\t')
							continue;
						clean.push_back(*p);
					}
					SelheroCatToName(clean.c_str(), UiTextInput, UiTextInputLen);
					SDL_free(clipboard);
				}
				return;
			}
#endif
			switch (sym) {
			case SDLK_BACKSPACE:
			case SDLK_DELETE:
			case SDLK_LEFT: {
				if (UiTextInputAllSelected) {
					UiTextInput[0] = '\0';
					UiTextInputAllSelected = false;
				} else if (sym != SDLK_DELETE) {
					UiTextInput[FindLastUtf8Symbols(UiTextInput)] = '\0';
				}
				return;
			}
			default:
				break;
			}
#ifdef USE_SDL1
			if ((event->key.keysym.mod & KMOD_CTRL) == 0) {
				std::string utf8;
				AppendUtf8(event->key.keysym.unicode, utf8);
				SelheroCatToName(utf8.c_str(), UiTextInput, UiTextInputLen);
			}
#endif
			break;
		}
#ifndef USE_SDL1
		case SDL_TEXTINPUT:
			if (textInputActive && UiTextInput != nullptr) {
				if (UiTextInputAllSelected) {
					UiTextInput[0] = '\0';
					UiTextInputAllSelected = false;
				}
#ifdef __vita__
				CopyUtf8(UiTextInput, event->text.text, UiTextInputLen);
#else
				SelheroCatToName(event->text.text, UiTextInput, UiTextInputLen);
#endif
			}
			return;
#endif
		default:
			break;
		}
	}

	if (event->type == SDL_MOUSEBUTTONDOWN || event->type == SDL_MOUSEBUTTONUP) {
		if (UiItemMouseEvents(event, gUiItems))
			return;
	}
}

void UiHandleEvents(SDL_Event *event)
{
	if (event->type == SDL_MOUSEMOTION) {
#ifdef USE_SDL1
		OutputToLogical(&event->motion.x, &event->motion.y);
#endif
		MousePosition = { event->motion.x, event->motion.y };
		return;
	}

#if HAS_KBCTRL == 0
	if (event->type == SDL_KEYDOWN && event->key.keysym.sym == SDLK_RETURN) {
		const Uint8 *state = SDLC_GetKeyState();
		if (state[SDLC_KEYSTATE_LALT] != 0 || state[SDLC_KEYSTATE_RALT] != 0) {
			sgOptions.Graphics.fullscreen.SetValue(!IsFullScreen());
			SaveOptions();
			if (gfnFullscreen != nullptr)
				gfnFullscreen();
			return;
		}
	}
#endif

	if (event->type == SDL_QUIT)
		diablo_quit(0);

#ifndef USE_SDL1
	HandleControllerAddedOrRemovedEvent(*event);

	if (event->type == SDL_WINDOWEVENT) {
		if (IsAnyOf(event->window.event, SDL_WINDOWEVENT_SHOWN, SDL_WINDOWEVENT_EXPOSED, SDL_WINDOWEVENT_RESTORED)) {
			gbActive = true;
			if (ghMainWnd != nullptr && (SDL_GetWindowFlags(ghMainWnd) & SDL_WINDOW_INPUT_FOCUS) != 0) {
				diablo_focus_unpause();
			}
		} else if (IsAnyOf(event->window.event, SDL_WINDOWEVENT_HIDDEN, SDL_WINDOWEVENT_MINIMIZED)) {
			gbActive = false;
			sound_set_window_focused(false);
		} else if (event->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
			// We reinitialize immediately (by calling `DoReinitializeHardwareCursor` instead of `ReinitializeHardwareCursor`)
			// because the cursor's Enabled state may have changed, resulting in changes to visibility.
			//
			// For example, if the previous size was too large for a hardware cursor then it was invisible
			// but may now become visible.
			DoReinitializeHardwareCursor();
		} else if (event->window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
			sound_set_window_focused(false);
		} else if (event->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
			diablo_focus_unpause();
		}
	}
#else
	if (event->type == SDL_ACTIVEEVENT && (event->active.state & SDL_APPINPUTFOCUS) != 0) {
		if (event->active.gain == 0)
			sound_set_window_focused(false);
		else
			diablo_focus_unpause();
	}
#endif
}

void UiFocusNavigationSelect()
{
	if (gUiList != nullptr && SelectedItem < gUiList->m_vecItems.size()
	    && HasAnyOf(gUiList->GetItem(SelectedItem)->uiFlags, UiFlags::ElementHidden | UiFlags::ElementDisabled)) {
		return;
	}
	UiPlaySelectSound();
	if (textInputActive) {
		if (UiTextInput != nullptr && !allowEmptyTextInput && strlen(UiTextInput) == 0) {
			return;
		}
#ifndef __SWITCH__
		SDL_StopTextInput();
#endif
		textInputActive = false;
		UiTextInput = nullptr;
		UiTextInputLen = 0;
	}
	if (gfnListSelect != nullptr)
		gfnListSelect(SelectedItem);
}

void UiFocusNavigationEsc()
{
	UiPlaySelectSound();
	if (textInputActive) {
#ifndef __SWITCH__
		SDL_StopTextInput();
#endif
		textInputActive = false;
		UiTextInput = nullptr;
		UiTextInputLen = 0;
	}
	if (gfnListEsc != nullptr)
		gfnListEsc();
}

void UiFocusNavigationYesNo()
{
	if (gfnListYesNo == nullptr)
		return;

	if (gfnListYesNo())
		UiPlaySelectSound();
}

namespace {

bool IsInsideRect(const SDL_Event &event, const SDL_Rect &rect)
{
	const SDL_Point point = { event.button.x, event.button.y };
	return SDL_PointInRect(&point, &rect) == SDL_TRUE;
}

uint32_t ReadSdlSurfacePixel(const SDL_Surface *surface, int x, int y)
{
	const int bpp = surface->format->BytesPerPixel;
	const auto *p = static_cast<const uint8_t *>(surface->pixels) + y * surface->pitch + x * bpp;
	switch (bpp) {
	case 1:
		return *p;
	case 2: {
		uint16_t val = 0;
		std::memcpy(&val, p, sizeof(val));
		return val;
	}
	case 3:
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
		return (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | static_cast<uint32_t>(p[2]);
#else
		return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16);
#endif
	case 4: {
		uint32_t val = 0;
		std::memcpy(&val, p, sizeof(val));
		return val;
	}
	default:
		return 0;
	}
}

uint8_t FindClosestUiPaletteIndex(const SDL_Color (&uiPal)[256], uint8_t r, uint8_t g, uint8_t b)
{
	uint8_t bestIndex = 0;
	uint32_t bestDist = UINT32_MAX;
	for (int idx = 0; idx < 256; ++idx) {
		if (idx == 250) // Reserve 250 for transparency
			continue;
		const int dr = static_cast<int>(r) - static_cast<int>(uiPal[idx].r);
		const int dg = static_cast<int>(g) - static_cast<int>(uiPal[idx].g);
		const int db = static_cast<int>(b) - static_cast<int>(uiPal[idx].b);
		const uint32_t dist = static_cast<uint32_t>(2 * dr * dr + 4 * dg * dg + 3 * db * db);
		if (dist < bestDist) {
			bestDist = dist;
			bestIndex = static_cast<uint8_t>(idx);
			if (dist == 0)
				break;
		}
	}
	return bestIndex;
}

OptionalOwnedClxSpriteList LoadCustomPortraitPNG(const char *pngPath, const SDL_Color (&uiPal)[256])
{
	SDL_RWops *rwops = OpenAssetAsSdlRwOps(pngPath);
	if (rwops == nullptr)
		return std::nullopt;

	SDL_Surface *pngSurface = IMG_LoadPNG_RW(rwops);
	SDL_RWclose(rwops);
	if (pngSurface == nullptr || pngSurface->w <= 0 || pngSurface->h <= 0) {
		if (pngSurface != nullptr)
			SDL_FreeSurface(pngSurface);
		return std::nullopt;
	}

	constexpr int PortraitWidth = 180;
	constexpr int PortraitHeight = 76;
	OwnedSurface palSurface(PortraitWidth, PortraitHeight);

	if (SDL_MUSTLOCK(pngSurface))
		SDL_LockSurface(pngSurface);

	for (int y = 0; y < PortraitHeight; ++y) {
		const int srcY = (pngSurface->h == PortraitHeight) ? y : (y * pngSurface->h) / PortraitHeight;
		for (int x = 0; x < PortraitWidth; ++x) {
			const int srcX = (pngSurface->w == PortraitWidth) ? x : (x * pngSurface->w) / PortraitWidth;
			const uint32_t pixel = ReadSdlSurfacePixel(pngSurface, srcX, srcY);
			uint8_t r = 0;
			uint8_t g = 0;
			uint8_t b = 0;
			uint8_t a = 255;
			SDL_GetRGBA(pixel, pngSurface->format, &r, &g, &b, &a);
			if (a < 128) {
				palSurface[{ x, y }] = 250;
			} else {
				palSurface[{ x, y }] = FindClosestUiPaletteIndex(uiPal, r, g, b);
			}
		}
	}

	if (SDL_MUSTLOCK(pngSurface))
		SDL_UnlockSurface(pngSurface);
	SDL_FreeSurface(pngSurface);

	return SurfaceToClx(palSurface, 1, 250);
}

OptionalOwnedClxSpriteList ArtOnlineFocus;
AnimatedGifAsset ArtOnlineFocusGif;
bool ArtOnlineFocusLoaded = false;

AnimatedGifAsset MenuLogoGif;
AnimatedGifAsset SubMenuLogoGif;

struct PendingGifLogoOverlay {
	AnimatedGifAsset *gif = nullptr;
	int slotOffsetY = 0;
	int maxWidth = 0;
	int slotHeight = 0;
};
std::optional<PendingGifLogoOverlay> PendingGifLogo;
bool SoftwareMouseDrawnThisFrame = false;

void CompositeSoftwareCursorOverRect(SDL_Surface *outSurface, const SDL_Rect &logoRect)
{
	if (!SoftwareMouseDrawnThisFrame || !ArtCursor || outSurface == nullptr || outSurface->pixels == nullptr || outSurface->format == nullptr)
		return;

	const ClxSprite cursorSprite = (*ArtCursor)[0];
	const int cw = cursorSprite.width();
	const int ch = cursorSprite.height();
	if (cw <= 0 || ch <= 0)
		return;

	const SDL_Rect cursorRect { MousePosition.x, MousePosition.y, cw, ch };
	SDL_Rect overlap {};
	if (SDL_IntersectRect(&cursorRect, &logoRect, &overlap) != SDL_TRUE)
		return;

	const SDL_Rect screenBounds { 0, 0, outSurface->w, outSurface->h };
	if (SDL_IntersectRect(&overlap, &screenBounds, &overlap) != SDL_TRUE)
		return;

	const int bpp = outSurface->format->BytesPerPixel;
	if (bpp < 2 || bpp > 4)
		return;

	OwnedSurface cursorBuf(cw, ch);
	SDL_FillRect(cursorBuf.surface, nullptr, 0);
	RenderClxSprite(cursorBuf, cursorSprite, { 0, 0 });

	if (SDL_MUSTLOCK(outSurface))
		SDL_LockSurface(outSurface);

	auto *dstBase = static_cast<uint8_t *>(outSurface->pixels);
	for (int sy = overlap.y; sy < overlap.y + overlap.h; ++sy) {
		const int cy = sy - MousePosition.y;
		uint8_t *dstRow = dstBase + static_cast<std::size_t>(sy) * static_cast<std::size_t>(outSurface->pitch);
		for (int sx = overlap.x; sx < overlap.x + overlap.w; ++sx) {
			const int cx = sx - MousePosition.x;
			const uint8_t palIdx = cursorBuf[{ cx, cy }];
			if (palIdx == 0)
				continue;
			const SDL_Color col = system_palette[palIdx];
			const uint32_t mapped = SDL_MapRGB(outSurface->format, col.r, col.g, col.b);
			uint8_t *p = dstRow + sx * bpp;
			if (bpp == 4) {
				std::memcpy(p, &mapped, sizeof(mapped));
			} else if (bpp == 2) {
				const auto v16 = static_cast<uint16_t>(mapped);
				std::memcpy(p, &v16, sizeof(v16));
			} else if (bpp == 3) {
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
				p[0] = static_cast<uint8_t>((mapped >> 16) & 0xFFu);
				p[1] = static_cast<uint8_t>((mapped >> 8) & 0xFFu);
				p[2] = static_cast<uint8_t>(mapped & 0xFFu);
#else
				p[0] = static_cast<uint8_t>(mapped & 0xFFu);
				p[1] = static_cast<uint8_t>((mapped >> 8) & 0xFFu);
				p[2] = static_cast<uint8_t>((mapped >> 16) & 0xFFu);
#endif
			}
		}
	}

	if (SDL_MUSTLOCK(outSurface))
		SDL_UnlockSurface(outSurface);
}

OptionalOwnedClxSpriteList LoadCustomFocusPNG(const char *mpqBackslashPath, const char *slashPath, int maxTargetHeight)
{
	auto openValidRw = [](const char *path) -> SDL_RWops * {
		SDL_RWops *rw = OpenAssetAsSdlRwOps(path);
		if (rw != nullptr && SDL_RWsize(rw) <= 0) {
			SDL_RWclose(rw);
			return nullptr;
		}
		return rw;
	};

	SDL_RWops *rwops = openValidRw(mpqBackslashPath);
	if (rwops == nullptr)
		rwops = openValidRw(slashPath);
	if (rwops == nullptr)
		return std::nullopt;

	SDL_Surface *pngSurface = IMG_LoadPNG_RW(rwops);
	SDL_RWclose(rwops);
	if (pngSurface == nullptr || pngSurface->w <= 0 || pngSurface->h <= 0) {
		if (pngSurface != nullptr)
			SDL_FreeSurface(pngSurface);
		return std::nullopt;
	}

	int dstW = pngSurface->w;
	int dstH = pngSurface->h;
	if (maxTargetHeight > 0 && dstH > maxTargetHeight) {
		dstW = std::max(1, (dstW * maxTargetHeight) / dstH);
		dstH = maxTargetHeight;
	}

	OwnedSurface palSurface(dstW, dstH);
	if (SDL_MUSTLOCK(pngSurface))
		SDL_LockSurface(pngSurface);

	SDL_Color uiPal[256] {};
	for (int i = 0; i < 256; ++i)
		uiPal[i] = orig_palette[i];

	for (int y = 0; y < dstH; ++y) {
		const int srcY = (pngSurface->h == dstH) ? y : (y * pngSurface->h) / dstH;
		for (int x = 0; x < dstW; ++x) {
			const int srcX = (pngSurface->w == dstW) ? x : (x * pngSurface->w) / dstW;
			const uint32_t pixel = ReadSdlSurfacePixel(pngSurface, srcX, srcY);
			uint8_t r = 0;
			uint8_t g = 0;
			uint8_t b = 0;
			uint8_t a = 255;
			SDL_GetRGBA(pixel, pngSurface->format, &r, &g, &b, &a);
			if (a < 128) {
				palSurface[{ x, y }] = 250;
			} else {
				palSurface[{ x, y }] = FindClosestUiPaletteIndex(uiPal, r, g, b);
			}
		}
	}

	if (SDL_MUSTLOCK(pngSurface))
		SDL_UnlockSurface(pngSurface);
	SDL_FreeSurface(pngSurface);

	return SurfaceToClx(palSurface, 1, 250);
}

void LoadHeros()
{
	constexpr unsigned PortraitHeight = 76;
	SDL_Color heroPal[256] {};
	ArtHero = LoadPcxSpriteList("ui_art\\heros", -static_cast<int>(PortraitHeight), /*transparentColor=*/std::nullopt, heroPal);
	if (!ArtHero)
		return;
	const uint16_t numPortraits = ClxSpriteList { *ArtHero }.numSprites();

	ArtHeroPortraitOrder = { 0, 1, 2, 2, 1, 1, 3 };
	if (numPortraits >= 6) {
		ArtHeroPortraitOrder[static_cast<std::size_t>(HeroClass::Monk)] = 3;
		ArtHeroPortraitOrder[static_cast<std::size_t>(HeroClass::Bard)] = 4;
		ArtHeroPortraitOrder[static_cast<std::size_t>(HeroClass::Barbarian)] = 1;
		ArtHeroPortraitOrder[enum_size<HeroClass>::value] = 5;
	}

	for (size_t i = 0; i <= enum_size<HeroClass>::value; ++i) {
		if (i == static_cast<size_t>(HeroClass::Barbarian)) {
			ArtHeroOverrides[i] = LoadCustomPortraitPNG("ui_art\\slayer.png", heroPal);
			if (!ArtHeroOverrides[i])
				ArtHeroOverrides[i] = LoadCustomPortraitPNG("ui_art\\vanguard.png", heroPal);
			if (!ArtHeroOverrides[i])
				ArtHeroOverrides[i] = LoadCustomPortraitPNG("ui_art\\hero5.png", heroPal);
			if (!ArtHeroOverrides[i])
				ArtHeroOverrides[i] = LoadPcx("ui_art\\vanguard", /*transparentColor=*/std::nullopt, /*outPalette=*/nullptr, /*logError=*/false);
			if (!ArtHeroOverrides[i])
				ArtHeroOverrides[i] = LoadPcx("ui_art\\hero5", /*transparentColor=*/std::nullopt, /*outPalette=*/nullptr, /*logError=*/false);
			if (ArtHeroOverrides[i])
				continue;
		} else if (i == static_cast<size_t>(HeroClass::Monk)) {
			ArtHeroOverrides[i] = LoadCustomPortraitPNG("ui_art\\monk.png", heroPal);
			if (ArtHeroOverrides[i])
				continue;
		} else if (i == enum_size<HeroClass>::value) {
			ArtHeroOverrides[i] = LoadCustomPortraitPNG("ui_art\\heroes.png", heroPal);
			if (ArtHeroOverrides[i])
				continue;
		}
		char pngPath[24];
		*BufCopy(pngPath, "ui_art\\hero", i, ".png") = '\0';
		ArtHeroOverrides[i] = LoadCustomPortraitPNG(pngPath, heroPal);
		if (ArtHeroOverrides[i])
			continue;

		size_t portraitIdx = (i == static_cast<size_t>(HeroClass::Barbarian)) ? static_cast<size_t>(HeroClass::Rogue) : i;
		char portraitPath[18];
		*BufCopy(portraitPath, "ui_art\\hero", portraitIdx) = '\0';
		ArtHeroOverrides[i] = LoadPcx(portraitPath, /*transparentColor=*/std::nullopt, /*outPalette=*/nullptr, /*logError=*/false);
	}
}

void LoadUiGFX()
{
	static constexpr const char *kSubMenuLogoRelCandidates[] = {
		"ui_art/smlogo.gif",
		"smlogo.gif",
	};
	static constexpr const char *kSubMenuLogoMpqCandidates[] = {
		"ui_art\\smlogo.gif",
		"ui_art/smlogo.gif",
		"smlogo.gif",
	};
	if (SubMenuLogoGif.LoadFromOverridePaths(
	        kSubMenuLogoRelCandidates,
	        sizeof(kSubMenuLogoRelCandidates) / sizeof(kSubMenuLogoRelCandidates[0]),
	        kSubMenuLogoMpqCandidates,
	        sizeof(kSubMenuLogoMpqCandidates) / sizeof(kSubMenuLogoMpqCandidates[0]))) {
		SubMenuLogoGif.ResetPlayback(SDL_GetTicks());
	}

	if (gbIsHellfire) {
		ArtLogo = LoadPcxSpriteList("ui_art\\hf_logo2", /*numFrames=*/16, /*transparentColor=*/0);
	} else {
		ArtLogo = LoadPcxSpriteList("ui_art\\smlogo", /*numFrames=*/15, /*transparentColor=*/250);
	}
	DifficultyIndicator = LoadPcx("ui_art\\r1_gry", /*transparentColor=*/0);
	ArtFocus[FOCUS_SMALL] = LoadPcxSpriteList("ui_art\\focus16", /*numFrames=*/8, /*transparentColor=*/250);
	ArtFocus[FOCUS_MED] = LoadPcxSpriteList("ui_art\\focus", /*numFrames=*/8, /*transparentColor=*/250);
	ArtFocus[FOCUS_BIG] = LoadPcxSpriteList("ui_art\\focus42", /*numFrames=*/8, /*transparentColor=*/250);

	ArtCursor = LoadPcx("ui_art\\cursor", /*transparentColor=*/0);

	LoadHeros();
}

} // namespace

ClxSprite UiGetHeroDialogSprite(size_t heroClassIndex)
{
	return ArtHeroOverrides[heroClassIndex]
	    ? (*ArtHeroOverrides[heroClassIndex])[0]
	    : (*ArtHero)[ArtHeroPortraitOrder[heroClassIndex]];
}

void UiLoadHeroPortraits()
{
	LoadHeros();
}

bool UiHasHeroPortraitOverride(size_t heroClassIndex)
{
	return heroClassIndex < ArtHeroOverrides.size() && static_cast<bool>(ArtHeroOverrides[heroClassIndex]);
}

void UnloadUiGFX()
{
	ArtHero = std::nullopt;
	for (OptionalOwnedClxSpriteList &override : ArtHeroOverrides)
		override = std::nullopt;
	ArtCursor = std::nullopt;
	for (auto &art : ArtFocus)
		art = std::nullopt;
	ArtOnlineFocus = std::nullopt;
	ArtOnlineFocusGif.Clear();
	ArtOnlineFocusLoaded = false;
	UiFreeMenuLogoOverride();
	SubMenuLogoGif.Clear();
	ArtLogo = std::nullopt;
	DifficultyIndicator = std::nullopt;
}

void UiInitialize()
{
	LoadUiGFX();

	if (ArtCursor) {
		if (SDL_ShowCursor(SDL_DISABLE) <= -1) {
			ErrSdl();
		}
	}
}

void UiDestroy()
{
	ClearRealmTransitionFadeOut();
	UnloadFonts();
	UnloadUiGFX();
}

bool UiValidPlayerName(string_view name)
{
	if (name.empty())
		return false;

	// Currently only allow saving PlayerNameLength bytes as a player name, so if the name is too long we'd have to truncate it.
	// That said the input buffer is only 16 bytes long...
	if (name.size() > PlayerNameLength)
		return false;

	if (name.find_first_of(",<>%&\\\"?*#/: ") != name.npos)
		return false;

	// Only basic latin alphabet is supported for multiplayer characters to avoid rendering issues for players who do
	// not have fonts.mpq installed
	if (!std::all_of(name.begin(), name.end(), IsBasicLatin))
		return false;

	string_view bannedNames[] = {
		"gvdl",
		"dvou",
		"tiju",
		"cjudi",
		"bttipmf",
		"ojhhfs",
		"cmj{{bse",
		"benjo",
	};

	std::string buffer { name };
	for (char &character : buffer)
		character++;

	string_view tempName { buffer };
	for (string_view bannedName : bannedNames) {
		if (tempName.find(bannedName) != tempName.npos)
			return false;
	}

	return true;
}

Sint16 GetCenterOffset(Sint16 w, Sint16 bw)
{
	if (bw == 0) {
		bw = gnScreenWidth;
	}

	return (bw - w) / 2;
}

void UiLoadDefaultPalette()
{
	LoadPalette(gbIsHellfire ? "ui_art\\hellfire.pal" : "ui_art\\diablo.pal", /*blend=*/false);
	ApplyGamma(logical_palette, orig_palette, 256);
}

bool UiLoadBlackBackground()
{
	ArtBackground = std::nullopt;
	UiLoadDefaultPalette();
	UiOnBackgroundChange();
	return true;
}

void LoadBackgroundArt(const char *pszFile, int frames)
{
	ArtBackground = std::nullopt;
	SDL_Color pPal[256];
	ArtBackground = LoadPcxSpriteList(pszFile, static_cast<uint16_t>(frames), /*transparentColor=*/std::nullopt, pPal);
	if (!ArtBackground)
		return;

	LoadPalInMem(pPal);
	ApplyGamma(logical_palette, orig_palette, 256);
	UiOnBackgroundChange();
}

void UiAddBackground(std::vector<std::unique_ptr<UiItemBase>> *vecDialog)
{
	const SDL_Rect rect = MakeSdlRect(0, GetUIRectangle().position.y, 0, 0);
	if (ArtBackgroundWidescreen) {
		vecDialog->push_back(std::make_unique<UiImageClx>((*ArtBackgroundWidescreen)[0], rect, UiFlags::AlignCenter));
	}
	if (ArtBackground) {
		vecDialog->push_back(std::make_unique<UiImageClx>((*ArtBackground)[0], rect, UiFlags::AlignCenter));
	}
}

void UiAddLogo(std::vector<std::unique_ptr<UiItemBase>> *vecDialog, int y)
{
	if (SubMenuLogoGif.IsLoaded()) {
		vecDialog->push_back(std::make_unique<UiImageAnimatedGif>(
		    &SubMenuLogoGif, y - GetUIRectangle().position.y, /*maxWidth=*/640, /*slotHeight=*/154));
		return;
	}
	if (!ArtLogo)
		return;
	vecDialog->push_back(std::make_unique<UiImageAnimatedClx>(
	    *ArtLogo, MakeSdlRect(0, y, 0, 0), UiFlags::AlignCenter));
}

bool UiLoadMenuLogoOverride()
{
	UiFreeMenuLogoOverride();

	static constexpr const char *kRelSlashCandidates[] = {
		"ui_art/logo.gif",
		"logo.gif",
	};
	static constexpr const char *kMpqCandidates[] = {
		"ui_art\\logo.gif",
		"ui_art/logo.gif",
		"logo.gif",
	};

	if (!MenuLogoGif.LoadFromOverridePaths(
	        kRelSlashCandidates,
	        sizeof(kRelSlashCandidates) / sizeof(kRelSlashCandidates[0]),
	        kMpqCandidates,
	        sizeof(kMpqCandidates) / sizeof(kMpqCandidates[0]))) {
		return false;
	}

	MenuLogoGif.ResetPlayback(SDL_GetTicks());
	return true;
}

void UiFreeMenuLogoOverride()
{
	PendingGifLogo = std::nullopt;
	SoftwareMouseDrawnThisFrame = false;
	MenuLogoGif.Clear();
}

void UiAddMainMenuLogo(std::vector<std::unique_ptr<UiItemBase>> *vecDialog, int slotHeight)
{
	if (MenuLogoGif.IsLoaded()) {
		vecDialog->push_back(std::make_unique<UiImageAnimatedGif>(&MenuLogoGif, /*slotOffsetY=*/0, /*maxWidth=*/640, slotHeight));
		return;
	}
	UiAddLogo(vecDialog);
}

bool UiAddTitleLogoOverride(std::vector<std::unique_ptr<UiItemBase>> *vecDialog, int slotOffsetY, int slotHeight)
{
	if (!MenuLogoGif.IsLoaded())
		return false;
	vecDialog->push_back(std::make_unique<UiImageAnimatedGif>(&MenuLogoGif, slotOffsetY, /*maxWidth=*/640, slotHeight));
	return true;
}

void UiFadeIn()
{
	if (fadeValue < 256) {
		if (fadeValue == 0 && fadeTc == 0)
			fadeTc = SDL_GetTicks();
		const int prevFadeValue = fadeValue;
		fadeValue = static_cast<int>((SDL_GetTicks() - fadeTc) / 2.083); // 32 frames @ 60hz
		if (fadeValue > 256) {
			fadeValue = 256;
			fadeTc = 0;
		}
		if (fadeValue != prevFadeValue) {
			// We can skip hardware cursor update for fade level 0 (everything is black).
			SetFadeLevel(fadeValue, /*updateHardwareCursor=*/fadeValue != 0);
		}
	}

	if (DiabloUiSurface() == PalSurface)
		BltFast(nullptr, nullptr);

	if (PendingGifLogo && PendingGifLogo->gif != nullptr && !HeadlessMode) {
		SDL_Surface *outSurface = GetOutputSurface();
		const int slotTopY = GetUIRectangle().position.y + PendingGifLogo->slotOffsetY;
		const SDL_Rect drawnRect = PendingGifLogo->gif->CompositeCurrentFrameToSurface(
		    outSurface,
		    slotTopY,
		    PendingGifLogo->maxWidth,
		    PendingGifLogo->slotHeight,
		    static_cast<uint16_t>(std::clamp(fadeValue, 0, 256)));
		if (drawnRect.w > 0 && drawnRect.h > 0)
			CompositeSoftwareCursorOverRect(outSurface, drawnRect);
	}
	PendingGifLogo = std::nullopt;
	SoftwareMouseDrawnThisFrame = false;

	RenderPresent();
}

void DrawSelector(const SDL_Rect &rect, bool useOnlineIcon = false)
{
	if (useOnlineIcon) {
		if (!ArtOnlineFocusLoaded) {
			ArtOnlineFocusLoaded = true;
			const int maxTargetHeight = std::max(24, rect.h);
			if (ArtOnlineFocusGif.LoadFromAsset("ui_art\\online.gif", "ui_art/online.gif")) {
				SDL_Color uiPal[256] {};
				for (int i = 0; i < 256; ++i)
					uiPal[i] = orig_palette[i];
				ArtOnlineFocus = ArtOnlineFocusGif.BuildClxSpriteList(uiPal, maxTargetHeight, 250);
				if (ArtOnlineFocus) {
					ArtOnlineFocusGif.ResetPlayback(SDL_GetTicks());
				} else {
					ArtOnlineFocusGif.Clear();
				}
			}
			if (!ArtOnlineFocus) {
				ArtOnlineFocus = LoadCustomFocusPNG("ui_art\\online.png", "ui_art/online.png", maxTargetHeight);
			}
		}
		if (ArtOnlineFocus) {
			std::size_t frameIdx = 0;
			if (ArtOnlineFocusGif.IsAnimated()) {
				ArtOnlineFocusGif.Update(SDL_GetTicks());
				frameIdx = ArtOnlineFocusGif.CurrentFrame();
				const std::size_t spriteCount = ClxSpriteList { *ArtOnlineFocus }.numSprites();
				if (spriteCount > 0)
					frameIdx %= spriteCount;
			}
			const ClxSprite sprite = (*ArtOnlineFocus)[frameIdx];
			const int y = rect.y + (rect.h - static_cast<int>(sprite.height())) / 2;
			const Surface &out = Surface(DiabloUiSurface());
			RenderClxSprite(out, sprite, { rect.x, y });
			RenderClxSprite(out, sprite, { rect.x + rect.w - sprite.width(), y });
			return;
		}
	}

	int size = FOCUS_SMALL;
	if (rect.h >= 42)
		size = FOCUS_BIG;
	else if (rect.h >= 30)
		size = FOCUS_MED;
	const ClxSpriteList sprites = *ArtFocus[size];
	const ClxSprite sprite = sprites[GetAnimationFrame(sprites.numSprites())];

	// TODO FOCUS_MED appares higher than the box
	const int y = rect.y + (rect.h - static_cast<int>(sprite.height())) / 2;

	const Surface &out = Surface(DiabloUiSurface());
	RenderClxSprite(out, sprite, { rect.x, y });
	RenderClxSprite(out, sprite, { rect.x + rect.w - sprite.width(), y });
}

void UiClearScreen()
{
	if (!ArtBackground || gnScreenWidth > (*ArtBackground)[0].width() || gnScreenHeight > (*ArtBackground)[0].height())
		SDL_FillRect(DiabloUiSurface(), nullptr, 0x000000);
}

void UiPollAndRender(std::optional<tl::function_ref<bool(SDL_Event &)>> eventHandler)
{
	SDL_Event event;
	while (PollEvent(&event) != 0) {
		if (eventHandler && (*eventHandler)(event))
			continue;
		UiFocusNavigation(&event);
		UiHandleEvents(&event);
	}
	HandleMenuAction(GetMenuHeldUpDownAction());
	UiRenderListItems();
	DrawMouse();
	UiFadeIn();

	// Must happen after at least one call to `UiFadeIn` with non-zero fadeValue.
	// `UiFadeIn` calls `SetFadeLevel` which reinitializes the hardware cursor.
	if (IsHardwareCursor() && fadeValue != 0)
		SetHardwareCursorVisible(ControlDevice == ControlTypes::KeyboardAndMouse);

#ifdef __3DS__
	// Keyboard blocks until input is finished
	// so defer until after render and fade-in
	ctr_vkbdFlush();
#endif

	discord_manager::UpdateMenu();
}

namespace {

void Render(const UiText &uiText)
{
	const Surface &out = Surface(DiabloUiSurface());
	DrawString(out, uiText.GetText(), MakeRectangle(uiText.m_rect), uiText.GetFlags() | UiFlags::FontSizeDialog);
}

void Render(const UiArtText &uiArtText)
{
	const Surface &out = Surface(DiabloUiSurface());
	DrawString(out, uiArtText.GetText(), MakeRectangle(uiArtText.m_rect), uiArtText.GetFlags(), uiArtText.GetSpacing(), uiArtText.GetLineHeight());
}

void Render(const UiImageClx &uiImage)
{
	ClxSprite sprite = uiImage.sprite();
	int x = uiImage.m_rect.x;
	if (uiImage.isCentered()) {
		x += GetCenterOffset(sprite.width(), uiImage.m_rect.w);
	}
	RenderClxSprite(Surface(DiabloUiSurface()), sprite, { x, uiImage.m_rect.y });
}

void Render(const UiImageAnimatedClx &uiImage)
{
	ClxSprite sprite = uiImage.sprite(GetAnimationFrame(uiImage.numFrames()));
	int x = uiImage.m_rect.x;
	if (uiImage.isCentered()) {
		x += GetCenterOffset(sprite.width(), uiImage.m_rect.w);
	}
	RenderClxSprite(Surface(DiabloUiSurface()), sprite, { x, uiImage.m_rect.y });
}

void Render(const UiImageAnimatedGif &uiGif)
{
	AnimatedGifAsset *gif = uiGif.gif();
	if (gif == nullptr || !gif->IsLoaded())
		return;
	gif->Update(SDL_GetTicks());
	PendingGifLogo = PendingGifLogoOverlay {
		gif,
		uiGif.slotOffsetY(),
		uiGif.maxWidth(),
		uiGif.slotHeight(),
	};
}

void Render(const UiArtTextButton &uiButton)
{
	const Surface &out = Surface(DiabloUiSurface());
	DrawString(out, uiButton.GetText(), MakeRectangle(uiButton.m_rect), uiButton.GetFlags());
}

void Render(const UiList &uiList)
{
	const Surface &out = Surface(DiabloUiSurface());

	for (std::size_t i = listOffset; i < uiList.m_vecItems.size() && (i - listOffset) < ListViewportSize; ++i) {
		SDL_Rect rect = uiList.itemRect(i - listOffset);
		const UiListItem &item = *uiList.GetItem(i);
		if (i == SelectedItem && !HasAnyOf(item.uiFlags, UiFlags::ElementDisabled))
			DrawSelector(rect, item.m_text == "eternal.monster");

		UiFlags itemFlags = uiList.GetFlags() | item.uiFlags;
		if (HasAnyOf(item.uiFlags, UiFlags::ColorUiGoldDark | UiFlags::ColorUiSilver | UiFlags::ColorUiSilverDark | UiFlags::ElementDisabled)) {
			itemFlags &= ~UiFlags::ColorUiGold;
			if (!HasAnyOf(item.uiFlags, UiFlags::ColorUiGoldDark | UiFlags::ColorUiSilver | UiFlags::ColorUiSilverDark))
				itemFlags |= UiFlags::ColorUiSilver;
		}

		Rectangle rectangle = MakeRectangle(rect);
		if (item.args.empty())
			DrawString(out, item.m_text, rectangle, itemFlags, uiList.GetSpacing());
		else
			DrawStringWithColors(out, item.m_text, item.args, rectangle, itemFlags, uiList.GetSpacing());
	}
}

void Render(const UiScrollbar &uiSb)
{
	const Surface out = Surface(DiabloUiSurface());

	// Bar background (tiled):
	{
		const int bgY = uiSb.m_rect.y + uiSb.m_arrow[0].height();
		const int bgH = DownArrowRect(uiSb).y - bgY;
		const Surface backgroundOut = out.subregion(uiSb.m_rect.x, bgY, ScrollBarBgWidth, bgH);
		int y = 0;
		while (y < bgH) {
			RenderClxSprite(backgroundOut, uiSb.m_bg, { 0, y });
			y += uiSb.m_bg.height();
		}
	}

	// Arrows:
	{
		const SDL_Rect rect = UpArrowRect(uiSb);
		const auto frame = static_cast<uint16_t>(scrollBarState.upArrowPressed ? ScrollBarArrowFrame_UP_ACTIVE : ScrollBarArrowFrame_UP);
		RenderClxSprite(out.subregion(rect.x, 0, ScrollBarArrowWidth, out.h()), uiSb.m_arrow[frame], { 0, rect.y });
	}
	{
		const SDL_Rect rect = DownArrowRect(uiSb);
		const auto frame = static_cast<uint16_t>(scrollBarState.downArrowPressed ? ScrollBarArrowFrame_DOWN_ACTIVE : ScrollBarArrowFrame_DOWN);
		RenderClxSprite(out.subregion(rect.x, 0, ScrollBarArrowWidth, out.h()), uiSb.m_arrow[frame], { 0, rect.y });
	}

	// Thumb:
	if (SelectedItemMax > 0) {
		const SDL_Rect rect = ThumbRect(uiSb, SelectedItem, SelectedItemMax + 1);
		RenderClxSprite(out, uiSb.m_thumb, { rect.x, rect.y });
	}
}

void Render(const UiEdit &uiEdit)
{
	if (!uiEdit.m_hidePentagrams)
		DrawSelector(uiEdit.m_rect);

	// To simulate padding we inset the region used to draw text in an edit control
	Rectangle rect = MakeRectangle(uiEdit.m_rect).inset({ uiEdit.m_hidePentagrams ? 12 : 43, 1 });

	const Surface &out = Surface(DiabloUiSurface());
	if (uiEdit.m_masked) {
		std::string masked(strlen(uiEdit.m_value), '*');
		DrawString(out, masked, rect, uiEdit.GetFlags() | UiFlags::TextCursor);
		return;
	}
	DrawString(out, uiEdit.m_value, rect, uiEdit.GetFlags() | UiFlags::TextCursor);
}

bool HandleMouseEventArtTextButton(const SDL_Event &event, const UiArtTextButton *uiButton)
{
	if (event.type != SDL_MOUSEBUTTONUP || event.button.button != SDL_BUTTON_LEFT) {
		return false;
	}

	uiButton->Activate();
	return true;
}

#ifdef USE_SDL1
Uint32 dbClickTimer;
#endif

bool HandleMouseEventList(const SDL_Event &event, UiList *uiList)
{
	if (event.button.button != SDL_BUTTON_LEFT)
		return false;

	if (event.type != SDL_MOUSEBUTTONUP && event.type != SDL_MOUSEBUTTONDOWN)
		return false;

	std::size_t index = uiList->indexAt(event.button.y);
	if (index + listOffset < uiList->m_vecItems.size()
	    && HasAnyOf(uiList->GetItem(index + listOffset)->uiFlags, UiFlags::ElementHidden | UiFlags::ElementDisabled)) {
		return false;
	}
	if (event.type == SDL_MOUSEBUTTONDOWN) {
		uiList->Press(index);
		return true;
	}

	if (event.type == SDL_MOUSEBUTTONUP && !uiList->IsPressed(index))
		return false;

	index += listOffset;

	if (gfnListFocus != nullptr && SelectedItem != index) {
		UiFocus(index, true, false);
#ifdef USE_SDL1
		dbClickTimer = SDL_GetTicks();
	} else if (gfnListFocus == NULL || dbClickTimer + 500 >= SDL_GetTicks()) {
#else
	} else if (gfnListFocus == nullptr || event.button.clicks >= 2) {
#endif
		if (HasAnyOf(uiList->GetItem(index)->uiFlags, UiFlags::ElementHidden | UiFlags::ElementDisabled))
			return false;
		SelectedItem = index;
		UiFocusNavigationSelect();
#ifdef USE_SDL1
	} else {
		dbClickTimer = SDL_GetTicks();
#endif
	}

	return true;
}

bool HandleMouseEventScrollBar(const SDL_Event &event, const UiScrollbar *uiSb)
{
	if (event.button.button != SDL_BUTTON_LEFT)
		return false;
	if (event.type == SDL_MOUSEBUTTONUP) {
		if (scrollBarState.upArrowPressed && IsInsideRect(event, UpArrowRect(*uiSb))) {
			UiFocusUp();
			return true;
		}
		if (scrollBarState.downArrowPressed && IsInsideRect(event, DownArrowRect(*uiSb))) {
			UiFocusDown();
			return true;
		}
	} else if (event.type == SDL_MOUSEBUTTONDOWN) {
		if (IsInsideRect(event, BarRect(*uiSb))) {
			// Scroll up or down based on thumb position.
			const SDL_Rect thumbRect = ThumbRect(*uiSb, SelectedItem, SelectedItemMax + 1);
			if (event.button.y < thumbRect.y) {
				UiFocusPageUp();
			} else if (event.button.y > thumbRect.y + thumbRect.h) {
				UiFocusPageDown();
			}
			return true;
		}
		if (IsInsideRect(event, UpArrowRect(*uiSb))) {
			scrollBarState.upArrowPressed = true;
			return true;
		}
		if (IsInsideRect(event, DownArrowRect(*uiSb))) {
			scrollBarState.downArrowPressed = true;
			return true;
		}
	}
	return false;
}

bool HandleMouseEvent(const SDL_Event &event, UiItemBase *item)
{
	if (item->IsNotInteractive() || !IsInsideRect(event, item->m_rect))
		return false;
	switch (item->GetType()) {
	case UiType::ArtTextButton:
		return HandleMouseEventArtTextButton(event, static_cast<UiArtTextButton *>(item));
	case UiType::Button:
		return HandleMouseEventButton(event, static_cast<UiButton *>(item));
	case UiType::List:
		return HandleMouseEventList(event, static_cast<UiList *>(item));
	case UiType::Scrollbar:
		return HandleMouseEventScrollBar(event, static_cast<UiScrollbar *>(item));
	default:
		return false;
	}
}

} // namespace

void LoadPalInMem(const SDL_Color *pPal)
{
	for (int i = 0; i < 256; i++) {
		orig_palette[i] = pPal[i];
	}
}

void UiRenderItem(const UiItemBase &item)
{
	if (item.IsHidden())
		return;
	switch (item.GetType()) {
	case UiType::Text:
		Render(static_cast<const UiText &>(item));
		break;
	case UiType::ArtText:
		Render(static_cast<const UiArtText &>(item));
		break;
	case UiType::ImageClx:
		Render(static_cast<const UiImageClx &>(item));
		break;
	case UiType::ImageAnimatedClx:
		Render(static_cast<const UiImageAnimatedClx &>(item));
		break;
	case UiType::ImageAnimatedGif:
		Render(static_cast<const UiImageAnimatedGif &>(item));
		break;
	case UiType::ArtTextButton:
		Render(static_cast<const UiArtTextButton &>(item));
		break;
	case UiType::Button:
		RenderButton(static_cast<const UiButton &>(item));
		break;
	case UiType::List:
		Render(static_cast<const UiList &>(item));
		break;
	case UiType::Scrollbar:
		Render(static_cast<const UiScrollbar &>(item));
		break;
	case UiType::Edit:
		Render(static_cast<const UiEdit &>(item));
		break;
	}
}

void UiRenderItems(const std::vector<UiItemBase *> &items)
{
	for (const UiItemBase *item : items)
		UiRenderItem(*item);
}

void UiRenderItems(const std::vector<std::unique_ptr<UiItemBase>> &items)
{
	for (const std::unique_ptr<UiItemBase> &item : items)
		UiRenderItem(*item);
}

bool UiItemMouseEvents(SDL_Event *event, const std::vector<UiItemBase *> &items)
{
	if (items.empty()) {
		return false;
	}

	// In SDL2 mouse events already use logical coordinates.
#ifdef USE_SDL1
	OutputToLogical(&event->button.x, &event->button.y);
#endif

	bool handled = false;
	// Snapshot pointers in case a callback clears or rebuilds gUiItems during HandleMouseEvent.
	const std::vector<UiItemBase *> snapshot = items;
	for (UiItemBase *item : snapshot) {
		if (item == nullptr)
			continue;
		if (HandleMouseEvent(*event, item)) {
			handled = true;
			break;
		}
	}

	if (event->type == SDL_MOUSEBUTTONUP && event->button.button == SDL_BUTTON_LEFT) {
		scrollBarState.downArrowPressed = scrollBarState.upArrowPressed = false;
		if (!handled) {
			for (UiItemBase *item : items) {
				if (item == nullptr)
					continue;
				if (item->IsType(UiType::Button)) {
					HandleGlobalMouseUpButton(static_cast<UiButton *>(item));
				} else if (item->IsType(UiType::List)) {
					static_cast<UiList *>(item)->Release();
				}
			}
		}
	}

	return handled;
}

bool UiItemMouseEvents(SDL_Event *event, const std::vector<std::unique_ptr<UiItemBase>> &items)
{
	if (items.empty()) {
		return false;
	}

	// In SDL2 mouse events already use logical coordinates.
#ifdef USE_SDL1
	OutputToLogical(&event->button.x, &event->button.y);
#endif

	bool handled = false;
	for (const auto &item : items) {
		if (HandleMouseEvent(*event, item.get())) {
			handled = true;
			break;
		}
	}

	if (event->type == SDL_MOUSEBUTTONUP && event->button.button == SDL_BUTTON_LEFT) {
		scrollBarState.downArrowPressed = scrollBarState.upArrowPressed = false;
		for (const auto &item : items) {
			if (item->IsType(UiType::Button)) {
				HandleGlobalMouseUpButton(static_cast<UiButton *>(item.get()));
			} else if (item->IsType(UiType::List)) {
				static_cast<UiList *>(item.get())->Release();
			}
		}
	}

	return handled;
}

void DrawMouse()
{
	SoftwareMouseDrawnThisFrame = false;
	if (ControlDevice != ControlTypes::KeyboardAndMouse || IsHardwareCursor() || !ArtCursor)
		return;
	RenderClxSprite(Surface(DiabloUiSurface()), (*ArtCursor)[0], MousePosition);
	SoftwareMouseDrawnThisFrame = true;
}

namespace {

bool gClosedRealmDeleteEndModal = false;
bool gClosedRealmDeleteConfirmed = false;
bool gClosedRealmDeleteShowMismatch = false;
char gClosedRealmDeleteTyped[32] = {};
std::string gClosedRealmDeleteHeroName;

bool EqualsAsciiCaseInsensitive(string_view a, string_view b)
{
	if (a.size() != b.size())
		return false;
	for (std::size_t i = 0; i < a.size(); ++i) {
		const unsigned char ca = static_cast<unsigned char>(a[i]);
		const unsigned char cb = static_cast<unsigned char>(b[i]);
		if (std::tolower(ca) != std::tolower(cb))
			return false;
	}
	return true;
}

string_view TrimAsciiWhitespace(string_view sv)
{
	std::size_t start = 0;
	while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])) != 0)
		++start;
	std::size_t end = sv.size();
	while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1])) != 0)
		--end;
	return sv.substr(start, end - start);
}

bool IsClosedRealmDeleteConfirmationMatch(string_view typed, string_view heroName)
{
	const string_view trimmedTyped = TrimAsciiWhitespace(typed);
	if (trimmedTyped.empty())
		return false;
	if (EqualsAsciiCaseInsensitive(trimmedTyped, "DELETE"))
		return true;
	const string_view trimmedHero = TrimAsciiWhitespace(heroName);
	if (!trimmedHero.empty() && EqualsAsciiCaseInsensitive(trimmedTyped, trimmedHero))
		return true;
	return false;
}

void ClosedRealmDeleteConfirmAction()
{
	if (!IsClosedRealmDeleteConfirmationMatch(gClosedRealmDeleteTyped, gClosedRealmDeleteHeroName)) {
		gClosedRealmDeleteShowMismatch = true;
		UiPlayMoveSound();
		return;
	}
	UiPlaySelectSound();
	gClosedRealmDeleteConfirmed = true;
	gClosedRealmDeleteEndModal = true;
}

void ClosedRealmDeleteCancelAction()
{
	UiPlaySelectSound();
	gClosedRealmDeleteConfirmed = false;
	gClosedRealmDeleteEndModal = true;
}

void ClosedRealmDeleteSelectCallback(int /*value*/)
{
	ClosedRealmDeleteConfirmAction();
}

void ClosedRealmDeleteEscCallback()
{
	ClosedRealmDeleteCancelAction();
}

bool IsGamepadOrJoystickEvent(Uint32 type)
{
	switch (type) {
	case SDL_JOYAXISMOTION:
	case SDL_JOYBALLMOTION:
	case SDL_JOYHATMOTION:
	case SDL_JOYBUTTONDOWN:
	case SDL_JOYBUTTONUP:
#ifndef USE_SDL1
	case SDL_CONTROLLERAXISMOTION:
	case SDL_CONTROLLERBUTTONDOWN:
	case SDL_CONTROLLERBUTTONUP:
#if SDL_VERSION_ATLEAST(2, 0, 14)
	case SDL_CONTROLLERTOUCHPADDOWN:
	case SDL_CONTROLLERTOUCHPADMOTION:
	case SDL_CONTROLLERTOUCHPADUP:
#endif
#endif
		return true;
	default:
		return false;
	}
}

} // namespace

bool UiConfirmClosedRealmHeroDelete(const char *heroName)
{
	if (heroName == nullptr || heroName[0] == '\0')
		return false;

	// Drain any queued keyboard/mouse/gamepad events before displaying the destructive confirmation modal
	// so buffered button mashes from Character Select can never open and confirm Delete.
	if (DrainPendingInputEvents())
		return false;

	gClosedRealmDeleteEndModal = false;
	gClosedRealmDeleteConfirmed = false;
	gClosedRealmDeleteShowMismatch = false;
	std::memset(gClosedRealmDeleteTyped, 0, sizeof(gClosedRealmDeleteTyped));
	gClosedRealmDeleteHeroName = heroName;

	std::vector<std::unique_ptr<UiItemBase>> vecDeleteDialog;
	UiLoadBlackBackground();
	UiAddBackground(&vecDeleteDialog);
	UiAddLogo(&vecDeleteDialog);

	const Point uiPosition = GetUIRectangle().position;

	char warningText[256] = {};
	const std::string rawWarning = fmt::format(
	    fmt::runtime(_("Permanently delete \"{:s}\"? This cannot be undone.")),
	    gClosedRealmDeleteHeroName);
	CopyUtf8(warningText, WordWrapString(rawWarning, 520, GameFont24), sizeof(warningText));

	char promptText[256] = {};
	const std::string rawPrompt = fmt::format(
	    fmt::runtime(_("Type \"{:s}\" or DELETE with your keyboard to confirm:")),
	    gClosedRealmDeleteHeroName);
	CopyUtf8(promptText, WordWrapString(rawPrompt, 520, GameFont12), sizeof(promptText));

	const std::string statusDefault = WordWrapString(
	    _("Gamepad confirm is disabled. Press Esc or B to cancel."),
	    540,
	    GameFont12);
	const std::string statusConfirmed = WordWrapString(
	    _("Match confirmed. Press Enter or click Delete\nto permanently remove hero."),
	    540,
	    GameFont12);
	const std::string statusMismatch = WordWrapString(
	    _("Name does not match. Type the exact hero name or DELETE."),
	    540,
	    GameFont12);

	char statusText[256] = {};
	CopyUtf8(statusText, statusDefault, sizeof(statusText));

	SDL_Rect titleRect = MakeSdlRect(uiPosition.x + 24, uiPosition.y + 158, 592, 35);
	vecDeleteDialog.push_back(std::make_unique<UiArtText>(
	    _("Delete Closed Realm Hero").data(),
	    titleRect,
	    UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver,
	    3));

	SDL_Rect warningRect = MakeSdlRect(uiPosition.x + 50, uiPosition.y + 202, 540, 64);
	vecDeleteDialog.push_back(std::make_unique<UiArtText>(
	    warningText,
	    warningRect,
	    UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiSilver));

	SDL_Rect promptRect = MakeSdlRect(uiPosition.x + 50, uiPosition.y + 270, 540, 32);
	vecDeleteDialog.push_back(std::make_unique<UiArtText>(
	    promptText,
	    promptRect,
	    UiFlags::AlignCenter | UiFlags::FontSize12 | UiFlags::ColorWhitegold));

	SDL_Rect editRect = MakeSdlRect(uiPosition.x + 120, uiPosition.y + 306, 400, 33);
	vecDeleteDialog.push_back(std::make_unique<UiEdit>(
	    _("Type hero name or DELETE"),
	    gClosedRealmDeleteTyped,
	    sizeof(gClosedRealmDeleteTyped) - 1,
	    true,
	    editRect,
	    UiFlags::FontSize24 | UiFlags::ColorUiGold));

	SDL_Rect statusRect = MakeSdlRect(uiPosition.x + 40, uiPosition.y + 352, 560, 44);
	vecDeleteDialog.push_back(std::make_unique<UiArtText>(
	    statusText,
	    statusRect,
	    UiFlags::AlignCenter | UiFlags::FontSize12 | UiFlags::ColorUiSilverDark));

	SDL_Rect deleteBtnRect = MakeSdlRect(uiPosition.x + 150, uiPosition.y + 412, 155, 35);
	auto deleteButton = std::make_unique<UiArtTextButton>(
	    _("Delete"),
	    &ClosedRealmDeleteConfirmAction,
	    deleteBtnRect,
	    UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilverDark | UiFlags::ElementDisabled);
	UiArtTextButton *deleteButtonPtr = deleteButton.get();
	vecDeleteDialog.push_back(std::move(deleteButton));

	SDL_Rect cancelBtnRect = MakeSdlRect(uiPosition.x + 335, uiPosition.y + 412, 155, 35);
	vecDeleteDialog.push_back(std::make_unique<UiArtTextButton>(
	    _("Cancel"),
	    &ClosedRealmDeleteCancelAction,
	    cancelBtnRect,
	    UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

	UiInitList(nullptr, ClosedRealmDeleteSelectCallback, ClosedRealmDeleteEscCallback, vecDeleteDialog, false);

	auto eventHandler = [&](SDL_Event &event) -> bool {
		if (event.type == SDL_QUIT) {
			gClosedRealmDeleteConfirmed = false;
			gClosedRealmDeleteEndModal = true;
			return false;
		}

		// Strictly disable all gamepad/joystick confirm actions; ONLY B/Back cancels cleanly.
		if (IsGamepadOrJoystickEvent(event.type)) {
			for (const ControllerButtonEvent ctrlEvent : ToControllerButtonEvents(event)) {
				if (ctrlEvent.button == ControllerButton_IGNORE || ctrlEvent.up)
					continue;
				const ControllerButton translated = TranslateTo(GamepadType, ctrlEvent.button);
				if (IsAnyOf(translated, ControllerButton_BUTTON_B, ControllerButton_BUTTON_BACK)) {
					ClosedRealmDeleteCancelAction();
					break;
				}
			}
			return true;
		}

		if (event.type == SDL_KEYDOWN) {
			ControlDevice = ControlTypes::KeyboardAndMouse;
			const SDL_Keycode sym = event.key.keysym.sym;
			if (sym == SDLK_ESCAPE) {
				ClosedRealmDeleteCancelAction();
				return true;
			}
			if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) {
#ifndef USE_SDL1
				if (sym == SDLK_RETURN && (SDL_GetModState() & KMOD_ALT) != 0)
					return false;
#endif
				ClosedRealmDeleteConfirmAction();
				return true;
			}
			if (IsAnyOf(sym, SDLK_DELETE, SDLK_TAB, SDLK_UP, SDLK_DOWN, SDLK_PAGEUP, SDLK_PAGEDOWN)) {
				return true;
			}
			gClosedRealmDeleteShowMismatch = false;
			return false;
		}

#ifndef USE_SDL1
		if (event.type == SDL_TEXTINPUT) {
			ControlDevice = ControlTypes::KeyboardAndMouse;
			gClosedRealmDeleteShowMismatch = false;
			return false;
		}
#endif

		if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) {
			ControlDevice = ControlTypes::KeyboardAndMouse;
			if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_X1) {
				ClosedRealmDeleteCancelAction();
				return true;
			}
			return false;
		}

		return false;
	};

	while (!gClosedRealmDeleteEndModal) {
		const bool canDelete = IsClosedRealmDeleteConfirmationMatch(gClosedRealmDeleteTyped, gClosedRealmDeleteHeroName);
		if (canDelete) {
			deleteButtonPtr->SetFlags(UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold);
			CopyUtf8(statusText, statusConfirmed, sizeof(statusText));
		} else {
			deleteButtonPtr->SetFlags(UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilverDark | UiFlags::ElementDisabled);
			if (gClosedRealmDeleteShowMismatch) {
				CopyUtf8(statusText, statusMismatch, sizeof(statusText));
			} else {
				CopyUtf8(statusText, statusDefault, sizeof(statusText));
			}
		}

		UiClearScreen();
		UiRenderItems(vecDeleteDialog);
		UiPollAndRender(eventHandler);
	}

	UiInitList_clear();
	ArtBackground = std::nullopt;
	vecDeleteDialog.clear();

	const bool result = gClosedRealmDeleteConfirmed
	    && IsClosedRealmDeleteConfirmationMatch(gClosedRealmDeleteTyped, gClosedRealmDeleteHeroName);
	std::memset(gClosedRealmDeleteTyped, 0, sizeof(gClosedRealmDeleteTyped));
	gClosedRealmDeleteHeroName.clear();

	DrainPendingInputEvents();
	return result;
}
} // namespace devilution
