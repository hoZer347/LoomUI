#pragma once

#include <string>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

namespace Loom::Testing
{
	// Starts the command through WMI as a child of the WMI provider host, detached and hidden so it opens no console. Returns the process id, or 0 when the launch fails.
	DWORD StartThroughWmi(const std::wstring& commandLine);

	// PowerShell text that starts the command the same way and writes its process id on a line of its own. Statements may follow it.
	std::string WmiStartScript(const std::string& commandLine);
}
