#pragma once

#include "LoomProcess.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>


// What ConsoleGuard and ConsoleRecord both read about a process and the processes a console window's owner holds. Internal to them.
namespace Loom::Console
{
	// The command line of the process, empty when it cannot be read (it has ended, or is not ours to read).
	std::wstring CommandLineOf(void* process);

	// The recorded parent of every process from one snapshot.
	std::unordered_map<unsigned long, unsigned long> ParentsOfAll();

	// Calls visit once for each distinct process the owner of the window holds a handle to, with a copy of that handle
	// opened for PROCESS_QUERY_LIMITED_INFORMATION that is valid only during the call. On a Windows Terminal window
	// these are the processes of its consoles, and the handle outlives them, so a process that has just ended is visited.
	void ForEachHeldProcess(
		void* window,
		const std::function<void(void* process, unsigned long id)>& visit);

	// One line for the process for a log: id, image, command line, parent and launch marker.
	std::string Describe(unsigned long id);

	struct Facts
	{
		unsigned long id = 0;
		int64_t start = 0;
		std::string name;
		std::string commandLine;
		std::string parents;
		std::optional<Process::Marker> marker;
	};

	// What a live process says about itself, its ancestors as "name:pid > name:pid" from its parent up. Fields
	// that cannot be read stay empty. The process handle needs PROCESS_QUERY_LIMITED_INFORMATION.
	Facts ReadFacts(void* process);
};
