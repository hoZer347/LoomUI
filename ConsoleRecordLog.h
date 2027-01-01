#pragma once

#include "ConsoleProcesses.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>


// The line ConsoleRecord writes for a window, and the file it goes to. Internal to ConsoleRecord.
namespace Loom::Console
{
	struct WindowLine
	{
		std::string stamp;
		std::string windowClass;
		std::string title;
		bool shown = false;
		int64_t visibleMs = 0;
		std::string state;
		Facts owner;
		std::vector<Facts> clients;
	};

	// The local date and time now, to the millisecond.
	std::string StampNow();

	// The window on one line: stamp, class, title, whether it was visible and for how long, how it ended, its owner
	// and each client with command line, ancestors and launch marker. Says so when there is no client.
	std::string FormatLine(const WindowLine& window);

	// Appends the line to the file, first moving the file to the same name plus ".old", replacing the last one,
	// when it has reached the cap. Creates the folder. False when it could not write.
	bool AppendCapped(
		const std::filesystem::path& file,
		const std::string& line,
		uintmax_t cap);
};
