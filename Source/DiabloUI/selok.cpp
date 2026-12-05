#include "DiabloUI/selok.h"

#include <algorithm>
#include <string>

#include "DiabloUI/diabloui.h"
#include "control.h"
#include "engine/render/text_render.hpp"
#include "utils/language.h"
#include "utils/utf8.hpp"

namespace devilution {

namespace {

char dialogText[512];

bool WrappedTextFitsBox(const std::string &wrapped, GameFontTables font, int maxWidth, int maxHeight)
{
	int lineCount = 0;
	int maxLineWidth = 0;
	size_t start = 0;
	while (start <= wrapped.size()) {
		const size_t nl = wrapped.find('\n', start);
		const string_view line(wrapped.data() + start, (nl == std::string::npos ? wrapped.size() : nl) - start);
		maxLineWidth = std::max(maxLineWidth, GetLineWidth(line, font));
		++lineCount;
		if (nl == std::string::npos)
			break;
		start = nl + 1;
	}
	const int lineHeight = GetLineHeight(wrapped, font);
	return maxLineWidth <= maxWidth && lineCount * lineHeight <= maxHeight;
}

} // namespace

bool selok_endMenu;

std::vector<std::unique_ptr<UiListItem>> vecSelOkDialogItems;
std::vector<std::unique_ptr<UiItemBase>> vecSelOkDialog;

#define MESSAGE_WIDTH 400
#define WIDE_MESSAGE_WIDTH 520

void selok_Free()
{
	ArtBackground = std::nullopt;

	vecSelOkDialogItems.clear();

	vecSelOkDialog.clear();
}

void selok_Select(int /*value*/)
{
	selok_endMenu = true;
}

void selok_Esc()
{
	selok_endMenu = true;
}

void UiSelOkDialog(const char *title, const char *body, bool background)
{
	if (!background) {
		UiLoadBlackBackground();
	} else {
		if (!gbIsSpawn) {
			LoadBackgroundArt("ui_art\\mainmenu");
		} else {
			LoadBackgroundArt("ui_art\\swmmenu");
		}
	}

	UiAddBackground(&vecSelOkDialog);
	UiAddLogo(&vecSelOkDialog);

	const Point uiPosition = GetUIRectangle().position;

	const std::string wrapped24 = WordWrapString(body != nullptr ? body : "", MESSAGE_WIDTH, GameFont24);
	const bool useCompactFont = !WrappedTextFitsBox(wrapped24, GameFont24, 460, 168);
	const std::string wrapped = useCompactFont
	    ? WordWrapString(body != nullptr ? body : "", WIDE_MESSAGE_WIDTH, GameFont12)
	    : wrapped24;
	const UiFlags bodyFlags = (useCompactFont ? UiFlags::FontSize12 : UiFlags::FontSize24) | UiFlags::ColorUiSilver;
	const Sint16 bodyX = static_cast<Sint16>(uiPosition.x + (useCompactFont ? 60 : 140));
	const Uint16 bodyW = useCompactFont ? WIDE_MESSAGE_WIDTH : 560;

	if (title != nullptr) {
		SDL_Rect rect1 = { (Sint16)(uiPosition.x + 24), (Sint16)(uiPosition.y + 161), 590, 35 };
		vecSelOkDialog.push_back(std::make_unique<UiArtText>(title, rect1, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

		SDL_Rect rect2 = { bodyX, (Sint16)(uiPosition.y + 210), bodyW, 168 };
		vecSelOkDialog.push_back(std::make_unique<UiArtText>(dialogText, rect2, bodyFlags));
	} else {
		SDL_Rect rect1 = { bodyX, (Sint16)(uiPosition.y + 197), bodyW, 168 };
		vecSelOkDialog.push_back(std::make_unique<UiArtText>(dialogText, rect1, bodyFlags));
	}

	vecSelOkDialogItems.push_back(std::make_unique<UiListItem>(_("OK"), 0));
	vecSelOkDialog.push_back(std::make_unique<UiList>(vecSelOkDialogItems, 1, uiPosition.x + 230, (uiPosition.y + 390), 180, 35, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

	CopyUtf8(dialogText, wrapped, sizeof(dialogText));

	UiInitList(nullptr, selok_Select, selok_Esc, vecSelOkDialog, false);

	selok_endMenu = false;
	while (!selok_endMenu) {
		UiClearScreen();
		UiRenderItems(vecSelOkDialog);
		UiPollAndRender();
	}

	selok_Free();
}
} // namespace devilution
