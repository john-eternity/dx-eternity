#pragma once
#include <string_view>
#define P_(context, str) str
namespace devilution {
using string_view = std::string_view;
void SetTestLanguageCode(const char *code);
string_view GetLanguageCode();
inline string_view pgettext(const char *, const char *str)
{
	return str;
}
} // namespace devilution
