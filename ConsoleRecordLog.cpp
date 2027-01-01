#include "ConsoleRecordLog.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <system_error>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>


namespace Loom::Console
{
	namespace
	{
		constexpr const char* stamp_format = "%04d-%02d-%02d %02d:%02d:%02d.%03d";
		constexpr size_t stamp_capacity = 32;
		constexpr const char* separator = " | ";
		constexpr const char* rolled_suffix = ".old";
		constexpr const char* unknown_name = "?";
		constexpr char space = ' ';
		constexpr unsigned char first_printable = 0x20;

		std::string Plain(std::string text)
		{
			std::ranges::replace_if(
				text,
				[](const char each)
				{
					return (unsigned char)each < first_printable;
				},
				space);

			return text;
		};

		std::string Quoted(const std::string& text)
		{
			return "\"" + Plain(text) + "\"";
		};

		std::string Subject(const Facts& facts)
		{
			std::string text = (facts.name.empty() ? unknown_name : facts.name) + ":" + std::to_string(facts.id);

			text += " command line " + (facts.commandLine.empty() ? std::string("unreadable") : Quoted(facts.commandLine));
			text += " parents " + (facts.parents.empty() ? std::string("none") : Plain(facts.parents));

			if (facts.marker)
				text += " (" + Process::MarkerText(*facts.marker) + ")";

			return text;
		};
	};

	std::string StampNow()
	{
		SYSTEMTIME now;
		GetLocalTime(&now);

		char stamp[stamp_capacity];
		snprintf(stamp, sizeof(stamp), stamp_format, now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);

		return stamp;
	};

	std::string FormatLine(const WindowLine& window)
	{
		std::string line = window.stamp + separator + window.windowClass + separator + "titled " + Quoted(window.title) + separator
			+ (window.shown ? "visible for " + std::to_string(window.visibleMs) + " ms" : std::string("never visible"))
			+ separator + window.state + separator + "owner " + Subject(window.owner);

		for (const Facts& client : window.clients)
			line += std::string(separator) + "client " + Subject(client);

		if (window.clients.empty())
			line += std::string(separator) + "no client found";

		return line;
	};

	bool AppendCapped(
		const std::filesystem::path& file,
		const std::string& line,
		uintmax_t cap)
	{
		std::error_code error;
		std::filesystem::create_directories(file.parent_path(), error);

		const uintmax_t size = std::filesystem::file_size(file, error);

		if (!error && size >= cap)
		{
			std::filesystem::path rolled = file;
			rolled += rolled_suffix;
			std::filesystem::rename(file, rolled, error);
		};

		std::ofstream out(file, std::ios::binary | std::ios::app);
		out << line << "\n";

		return out.good();
	};
};
