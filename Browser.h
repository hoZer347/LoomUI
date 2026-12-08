#pragma once

#include <string_view>


namespace Loom::Browser
{
	// Opens a web link in the default browser. Anything but http and https is ignored.
	void Open(std::string_view url);
};
