#include "ConsoleProcesses.h"

#include "Text.h"

#include <algorithm>
#include <filesystem>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <TlHelp32.h>
#include <winternl.h>


namespace Loom::Console
{
	namespace
	{
		constexpr ULONG command_line_class = 60;
		constexpr const wchar_t* ntdll_name = L"ntdll.dll";
		constexpr const char* query_name = "NtQueryInformationProcess";
		constexpr size_t command_line_capacity = 4096;
		constexpr size_t ancestry_depth_cap = 32;
		constexpr ULONG handle_class = 51;
		constexpr ULONG no_type = 0xFFFFFFFF;
		constexpr LONG length_mismatch = (LONG)0xC0000004;
		constexpr size_t handle_buffer_start = 64 * 1024;
		constexpr size_t handle_buffer_limit = 64 * 1024 * 1024;
		constexpr size_t image_capacity = 1024;
		constexpr const char* parent_separator = " > ";

		using QueryProcess = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

		struct HandleEntry
		{
			HANDLE value;
			ULONG_PTR handles;
			ULONG_PTR pointers;
			ULONG access;
			ULONG type;
			ULONG attributes;
			ULONG reserved;
		};

		struct HandleList
		{
			ULONG_PTR count;
			ULONG_PTR reserved;
			HandleEntry entries[1];
		};

		bool QueryHandles(HANDLE process, std::vector<char>& buffer)
		{
			const QueryProcess query = (QueryProcess)GetProcAddress(GetModuleHandleW(ntdll_name), query_name);
			LONG status = length_mismatch;

			if (buffer.size() < handle_buffer_start)
				buffer.resize(handle_buffer_start);

			while (query != nullptr
				&& status == length_mismatch
				&& buffer.size() <= handle_buffer_limit)
			{
				ULONG length = 0;
				status = query(process, handle_class, buffer.data(), (ULONG)buffer.size(), &length);

				if (status == length_mismatch)
					buffer.resize(std::max<size_t>(buffer.size() * 2, length));
			};

			return status >= 0;
		};

		ULONG ProcessTypeIndex()
		{
			static const ULONG index = []()
			{
				const HANDLE own = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentProcessId());
				std::vector<char> buffer;
				ULONG found = no_type;

				if (own != nullptr
					&& QueryHandles(GetCurrentProcess(), buffer))
				{
					const HandleList& list = *(const HandleList*)buffer.data();

					for (ULONG_PTR entry = 0; entry < list.count && found == no_type; entry++)
						if (list.entries[entry].value == own)
							found = list.entries[entry].type;
				};

				if (own != nullptr)
					CloseHandle(own);

				return found;
			}();

			return index;
		};

		std::wstring ImageOf(HANDLE process)
		{
			wchar_t image[image_capacity]{ };
			DWORD length = (DWORD)image_capacity;

			return QueryFullProcessImageNameW(process, 0, image, &length) ? std::wstring(image, length) : std::wstring();
		};

		std::string NameOf(const std::wstring& image)
		{
			return Text::Narrow(std::filesystem::path(image).filename().wstring());
		};

		std::string ParentsText(unsigned long id)
		{
			const std::vector<Process::Listed> listed = Process::List();
			std::unordered_map<uint32_t, const Process::Listed*> byId;

			for (const Process::Listed& item : listed)
				byId[item.id] = &item;

			std::string chain;
			const auto found = byId.find((uint32_t)id);
			const Process::Listed* child = found != byId.end() ? found->second : nullptr;

			for (size_t depth = 0; child != nullptr && depth < ancestry_depth_cap; depth++)
			{
				const auto next = byId.find(child->parent);

				if (next == byId.end()
					|| next->second == child
					|| next->second->created > child->created)
					break;

				chain += (chain.empty() ? "" : parent_separator) + NameOf(next->second->image) + ":" + std::to_string(next->second->id);
				child = next->second;
			};

			return chain;
		};

		// Opened anew for the right to read the environment, which still names the launch when Git Bash replaced the token's.
		std::optional<Process::Marker> LaunchOf(HANDLE process)
		{
			const HANDLE readable = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, GetProcessId(process));

			if (readable == nullptr)
				return Process::MarkerOfProcess(process);

			const std::optional<Process::Marker> marker = Process::LaunchOfProcess(readable);
			CloseHandle(readable);

			return marker;
		};
	};

	std::wstring CommandLineOf(void* process)
	{
		const QueryProcess query = (QueryProcess)GetProcAddress(GetModuleHandleW(ntdll_name), query_name);

		if (query == nullptr)
			return { };

		std::vector<char> buffer(command_line_capacity);
		ULONG length = 0;

		if (query((HANDLE)process, command_line_class, buffer.data(), (ULONG)buffer.size(), &length) < 0)
			return { };

		const UNICODE_STRING& line = *(const UNICODE_STRING*)buffer.data();

		return std::wstring(line.Buffer, line.Length / sizeof(wchar_t));
	};

	std::unordered_map<unsigned long, unsigned long> ParentsOfAll()
	{
		std::unordered_map<unsigned long, unsigned long> parents;
		const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);

		if (snapshot == INVALID_HANDLE_VALUE)
			return parents;

		PROCESSENTRY32W entry{ };
		entry.dwSize = sizeof(entry);

		for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
			parents[entry.th32ProcessID] = entry.th32ParentProcessID;

		CloseHandle(snapshot);

		return parents;
	};

	void ForEachHeldProcess(
		void* window,
		const std::function<void(void* process, unsigned long id)>& visit)
	{
		DWORD owner = 0;
		GetWindowThreadProcessId((HWND)window, &owner);
		const HANDLE source = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION, FALSE, owner);

		if (source == nullptr)
			return;

		thread_local std::vector<char> buffer;
		const ULONG processType = ProcessTypeIndex();
		std::vector<DWORD> visited;

		if (QueryHandles(source, buffer))
		{
			const HandleList& list = *(const HandleList*)buffer.data();

			for (ULONG_PTR index = 0; index < list.count; index++)
			{
				if (processType != no_type
					&& list.entries[index].type != processType)
					continue;

				HANDLE copy = nullptr;

				if (!DuplicateHandle(source, list.entries[index].value, GetCurrentProcess(), &copy, PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0))
					continue;

				const DWORD process = GetProcessId(copy);

				if (process != 0 && std::find(visited.begin(), visited.end(), process) == visited.end())
				{
					visited.push_back(process);
					visit(copy, process);
				};

				CloseHandle(copy);
			};
		};

		CloseHandle(source);
	};

	std::string Describe(unsigned long id)
	{
		std::string text = "pid " + std::to_string(id);
		const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);

		if (process == nullptr)
			return text;

		const std::wstring image = ImageOf(process);

		if (!image.empty())
			text += " " + Text::Narrow(image);

		const std::wstring line = CommandLineOf(process);

		if (!line.empty())
			text += " command line " + Text::Narrow(line);

		const std::unordered_map<unsigned long, unsigned long> parents = ParentsOfAll();
		const auto parent = parents.find(id);

		if (parent != parents.end())
			text += " parent pid " + std::to_string(parent->second);

		const std::optional<Process::Marker> marker = LaunchOf(process);

		if (marker)
			text += " (" + Process::MarkerText(*marker) + ")";

		CloseHandle(process);

		return text;
	};

	Facts ReadFacts(void* process)
	{
		Facts facts;
		facts.id = GetProcessId((HANDLE)process);
		facts.start = Process::StartTime(process);
		facts.name = NameOf(ImageOf((HANDLE)process));
		facts.commandLine = Text::Narrow(CommandLineOf(process));
		facts.parents = ParentsText(facts.id);
		facts.marker = LaunchOf((HANDLE)process);

		return facts;
	};
};
