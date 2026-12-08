#include "Browser.h"

#include "Text.h"
#include "TextLayout.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <shellapi.h>


namespace Loom::Browser
{
	void Open(std::string_view url)
	{
		if (!TextLayout::IsWebUrl(url))
			return;

		ShellExecuteW(nullptr, L"open", Text::Wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	};
};
