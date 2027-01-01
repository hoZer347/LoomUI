#include "LoomProcess.h"

#include "Text.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <winternl.h>
#include <TlHelp32.h>


namespace Loom
{
	namespace
	{
		constexpr DWORD exit_wait_ms = 500;
		constexpr DWORD pipe_buffer_size = 64 * 1024;
		constexpr DWORD pipe_instances = 1;
		constexpr const wchar_t* pipe_prefix = L"\\\\.\\pipe\\LoomProcess.";
		constexpr size_t frozen_threads = 1;
		constexpr size_t listing_size = 512 * 1024;
		constexpr ULONG system_process_information = 5;
		constexpr LONG length_mismatch = (LONG)0xC0000004;
		constexpr const wchar_t* ntdll_name = L"ntdll.dll";
		constexpr const char* query_name = "NtQuerySystemInformation";
		constexpr DWORD member_listing_size = 64;
		constexpr const wchar_t* console_host = L"conhost.exe";
		constexpr DWORD adopt_rights = PROCESS_SET_QUOTA | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION;

		constexpr size_t create_time_offset = 24;

		std::atomic<uint32_t> g_pipeCounter = 0;

		class PipeEvent final
		{
		public:
			PipeEvent() : m_event(CreateEventW(nullptr, TRUE, FALSE, nullptr))
			{
			};

			~PipeEvent()
			{
				if (m_event != nullptr)
					CloseHandle(m_event);
			};

			PipeEvent(const PipeEvent&) = delete;
			PipeEvent& operator=(const PipeEvent&) = delete;

			HANDLE Get() const
			{
				return m_event;
			};

		private:
			HANDLE m_event;
		};

		bool IsSet(void* event)
		{
			return event != nullptr && WaitForSingleObject(event, 0) == WAIT_OBJECT_0;
		};

		// Only the thread that issued the I/O cancels it: CancelSynchronousIo from another one can block for good.
		bool FinishPipeIo(
			HANDLE pipe,
			OVERLAPPED& overlapped,
			void* stop,
			DWORD& moved)
		{
			const std::array<HANDLE, 2> waits{ overlapped.hEvent, (HANDLE)stop };
			const DWORD count = stop != nullptr ? (DWORD)waits.size() : 1;

			if (WaitForMultipleObjects(count, waits.data(), FALSE, INFINITE) == WAIT_OBJECT_0)
				return GetOverlappedResult(pipe, &overlapped, &moved, FALSE) != FALSE;

			CancelIoEx(pipe, &overlapped);
			const bool finished = GetOverlappedResult(pipe, &overlapped, &moved, TRUE) != FALSE;

			if (!finished)
				SetLastError(ERROR_OPERATION_ABORTED);

			return finished;
		};

		using QuerySystem = LONG (NTAPI*)(ULONG, PVOID, ULONG, PULONG);

		std::wstring ImageOf(const SYSTEM_PROCESS_INFORMATION& entry)
		{
			return entry.ImageName.Buffer == nullptr ? std::wstring() : std::wstring(entry.ImageName.Buffer, entry.ImageName.Length / sizeof(wchar_t));
		};

		// The create time sits inside the entry's reserved bytes, which winternl.h does not name.
		int64_t CreateTimeOf(const SYSTEM_PROCESS_INFORMATION& entry)
		{
			int64_t created = 0;
			std::memcpy(&created, entry.Reserved1 + create_time_offset, sizeof(created));

			return created;
		};

		// The parent's id is the reserved pointer after the entry's own id, which winternl.h does not name.
		uint32_t ParentOf(const SYSTEM_PROCESS_INFORMATION& entry)
		{
			return (uint32_t)(ULONG_PTR)entry.Reserved2;
		};

		// Reads every process in one system call into the buffer. False if it cannot be read.
		bool ReadListing(std::vector<BYTE>& buffer)
		{
			const HMODULE library = GetModuleHandleW(ntdll_name);
			const QuerySystem query = library == nullptr ? nullptr : (QuerySystem)GetProcAddress(library, query_name);

			if (query == nullptr)
				return false;

			buffer.resize(listing_size);

			while (true)
			{
				ULONG needed = 0;
				const LONG status = query(system_process_information, buffer.data(), (ULONG)buffer.size(), &needed);

				if (status == length_mismatch)
				{
					buffer.resize(std::max<size_t>(needed, buffer.size()) + listing_size);
					continue;
				};

				return status >= 0;
			};
		};

		// Reads the threads of the wanted processes from one system listing. False if it cannot be read.
		bool ThreadCounts(const std::vector<DWORD>& wanted, std::unordered_map<DWORD, size_t>& counts)
		{
			std::vector<BYTE> buffer;

			if (!ReadListing(buffer))
				return false;

			const BYTE* at = buffer.data();

			while (true)
			{
				const SYSTEM_PROCESS_INFORMATION& entry = *(const SYSTEM_PROCESS_INFORMATION*)at;
				const DWORD id = (DWORD)(ULONG_PTR)entry.UniqueProcessId;

				if (std::ranges::find(wanted, id) != wanted.end())
					counts[id] = entry.NumberOfThreads;

				if (entry.NextEntryOffset == 0)
					break;

				at += entry.NextEntryOffset;
			};

			return true;
		};

		// Whether the process answers to this id and start time, before its threads are counted.
		bool Answers(DWORD id, int64_t startTime)
		{
			if (id == 0)
				return false;

			const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);

			if (process == nullptr)
				return false;

			DWORD code = 0;
			const bool same = Process::StartTime(process) == startTime && GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;

			CloseHandle(process);

			return same;
		};

		// The ids of the processes in the job, from a buffer that grows until they all fit.
		std::vector<DWORD> JobIds(HANDLE job)
		{
			std::vector<char> buffer;

			for (DWORD capacity = member_listing_size; ; capacity *= 2)
			{
				buffer.assign(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + capacity * sizeof(ULONG_PTR), 0);

				if (QueryInformationJobObject(job, JobObjectBasicProcessIdList, buffer.data(), (DWORD)buffer.size(), nullptr))
					break;

				if (GetLastError() != ERROR_MORE_DATA)
					return { };
			};

			const auto& list = *(const JOBOBJECT_BASIC_PROCESS_ID_LIST*)buffer.data();
			std::vector<DWORD> ids;

			for (DWORD index = 0; index < list.NumberOfProcessIdsInList; index++)
				ids.push_back((DWORD)list.ProcessIdList[index]);

			return ids;
		};

		// The executable's file name, or empty if it cannot be read.
		std::wstring ImageName(HANDLE process)
		{
			std::wstring path(MAX_PATH, L'\0');
			DWORD size = (DWORD)path.size();

			while (!QueryFullProcessImageNameW(process, 0, path.data(), &size))
			{
				if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
					return { };

				path.resize(path.size() * 2);
				size = (DWORD)path.size();
			};

			path.resize(size);

			return std::filesystem::path(path).filename().wstring();
		};

		// Each process in the system by id, with its parent's id and its executable name.
		std::unordered_map<DWORD, std::pair<DWORD, std::wstring>> SystemParents()
		{
			std::unordered_map<DWORD, std::pair<DWORD, std::wstring>> parents;
			const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);

			if (snapshot == INVALID_HANDLE_VALUE)
				return parents;

			PROCESSENTRY32W entry{ };
			entry.dwSize = sizeof(entry);

			for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
				parents[entry.th32ProcessID] = { entry.th32ParentProcessID, entry.szExeFile };

			CloseHandle(snapshot);

			return parents;
		};

		// The job's processes with their start times, those it cannot open left out.
		std::vector<Process::Member> JobMembers(
			HANDLE job,
			const std::unordered_map<DWORD, std::pair<DWORD, std::wstring>>& system)
		{
			std::vector<Process::Member> members;

			for (const DWORD id : JobIds(job))
			{
				const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);

				if (process == nullptr)
					continue;

				const auto found = system.find(id);
				const int64_t start = Process::StartTime(process);

				if (start != 0)
					members.push_back({ id, start, found != system.end() ? found->second.second : ImageName(process) });

				CloseHandle(process);
			};

			return members;
		};

		bool CreateHidden(
			const std::filesystem::path& executable, std::wstring& line, const std::filesystem::path& folder, PROCESS_INFORMATION& process, HANDLE job)
		{
			constexpr DWORD attribute_count = 1;

			SIZE_T attributeSize = 0;
			InitializeProcThreadAttributeList(nullptr, attribute_count, 0, &attributeSize);
			std::vector<char> attributes(attributeSize);

			STARTUPINFOEXW startup{ };
			startup.StartupInfo.cb = job != nullptr ? sizeof(startup) : sizeof(startup.StartupInfo);

			DWORD flags = CREATE_NO_WINDOW;

			if (job != nullptr)
			{
				startup.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)attributes.data();

				if (!InitializeProcThreadAttributeList(startup.lpAttributeList, attribute_count, 0, &attributeSize)
					|| !UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job, sizeof(HANDLE), nullptr, nullptr))
					return false;

				flags |= EXTENDED_STARTUPINFO_PRESENT;
			};

			const auto create = [&](DWORD extra)
			{
				return CreateProcessW(
					executable.c_str(), line.data(), nullptr, nullptr, FALSE,
					flags | extra, nullptr, folder.empty() ? nullptr : folder.c_str(), &startup.StartupInfo, &process) != FALSE;
			};

			const bool started = create(CREATE_BREAKAWAY_FROM_JOB) || (GetLastError() == ERROR_ACCESS_DENIED && create(0));
			const DWORD startError = GetLastError();

			if (job != nullptr)
				DeleteProcThreadAttributeList(startup.lpAttributeList);

			SetLastError(startError);

			return started;
		};

		bool CreateAs(
			const Process::Logon& logon,
			const std::filesystem::path& executable,
			std::wstring& line,
			const std::filesystem::path& folder,
			PROCESS_INFORMATION& process)
		{
			STARTUPINFOW startup{ };
			startup.cb = sizeof(startup);
			startup.dwFlags = STARTF_USESHOWWINDOW;
			startup.wShowWindow = SW_HIDE;

			const DWORD flags = CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW;
			void* const environment = logon.environment.empty() ? nullptr : (void*)logon.environment.data();
			const wchar_t* const where = folder.empty() ? nullptr : folder.c_str();

			if (CreateProcessWithLogonW(
				logon.user.c_str(), logon.domain.c_str(), logon.password.c_str(), LOGON_WITH_PROFILE,
				executable.c_str(), line.data(), flags | CREATE_BREAKAWAY_FROM_JOB, environment, where, &startup, &process))
				return true;

			return GetLastError() == ERROR_ACCESS_DENIED && CreateProcessWithLogonW(
				logon.user.c_str(), logon.domain.c_str(), logon.password.c_str(), LOGON_WITH_PROFILE,
				executable.c_str(), line.data(), flags, environment, where, &startup, &process);
		};

		constexpr DWORD marker_magic = 0x4D4F4F4C;
		constexpr BYTE marker_authority = 9;
		constexpr BYTE marker_sub_authorities = 6;
		constexpr DWORD marker_rights = SYNCHRONIZE;
		constexpr DWORD sub_magic = 0;
		constexpr DWORD sub_launcher = 1;
		constexpr DWORD sub_start_high = 2;
		constexpr DWORD sub_start_low = 3;
		constexpr DWORD sub_sequence = 4;
		constexpr DWORD sub_kind = 5;
		constexpr int filetime_shift = 32;
		constexpr size_t ace_room = sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE;
		constexpr UINT hide_flags = SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSENDCHANGING;

		std::atomic<uint32_t> g_sequence = 0;

		SID_IDENTIFIER_AUTHORITY MarkerAuthority()
		{
			return { { 0, 0, 0, 0, 0, marker_authority } };
		};

		bool IsMarkerSid(PSID sid)
		{
			if (!IsValidSid(sid) || *GetSidSubAuthorityCount(sid) != marker_sub_authorities)
				return false;

			const SID_IDENTIFIER_AUTHORITY expected = MarkerAuthority();

			return std::memcmp(GetSidIdentifierAuthority(sid), &expected, sizeof(expected)) == 0
				&& *GetSidSubAuthority(sid, sub_magic) == marker_magic;
		};

		Process::Marker MarkerOfSid(PSID sid)
		{
			Process::Marker marker;
			marker.launcher = *GetSidSubAuthority(sid, sub_launcher);
			marker.launcherStart = (int64_t)(((uint64_t)*GetSidSubAuthority(sid, sub_start_high) << filetime_shift)
				| *GetSidSubAuthority(sid, sub_start_low));
			marker.sequence = *GetSidSubAuthority(sid, sub_sequence);
			marker.kind = *GetSidSubAuthority(sid, sub_kind);

			return marker;
		};

		bool BuildSid(const Process::Marker& marker, std::array<BYTE, SECURITY_MAX_SID_SIZE>& buffer)
		{
			SID_IDENTIFIER_AUTHORITY authority = MarkerAuthority();
			const PSID sid = buffer.data();

			if (!InitializeSid(sid, &authority, marker_sub_authorities))
				return false;

			*GetSidSubAuthority(sid, sub_magic) = marker_magic;
			*GetSidSubAuthority(sid, sub_launcher) = marker.launcher;
			*GetSidSubAuthority(sid, sub_start_high) = (DWORD)((uint64_t)marker.launcherStart >> filetime_shift);
			*GetSidSubAuthority(sid, sub_start_low) = (DWORD)((uint64_t)marker.launcherStart);
			*GetSidSubAuthority(sid, sub_sequence) = marker.sequence;
			*GetSidSubAuthority(sid, sub_kind) = marker.kind;

			return true;
		};

		bool IsMarkerAce(const ACCESS_ALLOWED_ACE& ace)
		{
			return ace.Header.AceType == ACCESS_ALLOWED_ACE_TYPE && ace.Mask == marker_rights && IsMarkerSid((PSID)&ace.SidStart);
		};

		bool ReadDefaultDacl(HANDLE token, std::vector<char>& buffer)
		{
			DWORD needed = 0;
			GetTokenInformation(token, TokenDefaultDacl, nullptr, 0, &needed);

			if (needed == 0)
				return false;

			buffer.resize(needed);

			return GetTokenInformation(token, TokenDefaultDacl, buffer.data(), needed, &needed) != FALSE;
		};

		struct OrphanSearch
		{
			const std::unordered_set<DWORD>* orphans;
			std::unordered_map<DWORD, int>* hidden;
		};

		BOOL CALLBACK HideOrphanWindow(HWND window, LPARAM state)
		{
			const OrphanSearch& search = *(const OrphanSearch*)state;
			DWORD owner = 0;
			GetWindowThreadProcessId(window, &owner);

			if (IsWindowVisible(window) && search.orphans->contains(owner))
			{
				SetWindowPos(window, nullptr, 0, 0, 0, 0, hide_flags);
				(*search.hidden)[owner]++;
			};

			return TRUE;
		};
	};

	void Process::Logon::Wipe()
	{
		SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
		password.clear();
		SecureZeroMemory(environment.data(), environment.size() * sizeof(wchar_t));
		environment.clear();
	};

	std::string Process::SystemError(unsigned long code)
	{
		return std::system_category().message((int)code);
	};

	void Process::AppendQuoted(std::wstring& line, const std::wstring& argument)
	{
		line += L'"';

		size_t slashes = 0;

		for (const wchar_t letter : argument)
		{
			if (letter == L'\\')
			{
				slashes++;
				line += letter;
				continue;
			};

			if (letter == L'"')
				line.append(slashes + 1, L'\\');

			slashes = 0;
			line += letter;
		};

		line.append(slashes, L'\\');
		line += L'"';
	};

	bool Process::CreateOwnPipe(
		void*& own,
		void*& child,
		bool reads)
	{
		own = nullptr;
		child = nullptr;

		LARGE_INTEGER ticks{ };
		QueryPerformanceCounter(&ticks);

		const std::wstring name = std::wstring(pipe_prefix)
			+ std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(++g_pipeCounter) + L"." + std::to_wstring(ticks.QuadPart);

		const HANDLE ours = CreateNamedPipeW(
			name.c_str(),
			(reads ? PIPE_ACCESS_INBOUND : PIPE_ACCESS_OUTBOUND) | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
			PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
			pipe_instances, pipe_buffer_size, pipe_buffer_size, 0, nullptr);

		if (ours == INVALID_HANDLE_VALUE)
			return false;

		SECURITY_ATTRIBUTES inherit{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };

		const HANDLE theirs = CreateFileW(
			name.c_str(), reads ? GENERIC_WRITE : GENERIC_READ, 0, &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

		if (theirs == INVALID_HANDLE_VALUE)
		{
			const DWORD error = GetLastError();
			CloseHandle(ours);
			SetLastError(error);

			return false;
		};

		own = ours;
		child = theirs;

		return true;
	};

	bool Process::ReadPipe(
		void* pipe,
		char* data,
		size_t size,
		size_t& read,
		void* stop)
	{
		read = 0;

		if (IsSet(stop))
		{
			SetLastError(ERROR_OPERATION_ABORTED);
			return false;
		};

		const PipeEvent event;

		if (event.Get() == nullptr)
			return false;

		OVERLAPPED overlapped{ };
		overlapped.hEvent = event.Get();

		DWORD moved = 0;
		const DWORD wanted = (DWORD)std::min<size_t>(size, MAXDWORD);

		if (!ReadFile(pipe, data, wanted, nullptr, &overlapped) && GetLastError() != ERROR_IO_PENDING)
			return false;

		if (!FinishPipeIo(pipe, overlapped, stop, moved) || moved == 0)
			return false;

		read = moved;

		return true;
	};

	bool Process::WritePipe(
		void* pipe,
		std::string_view line,
		void* stop)
	{
		const PipeEvent event;

		if (event.Get() == nullptr)
			return false;

		size_t sent = 0;

		while (sent < line.size())
		{
			OVERLAPPED overlapped{ };
			overlapped.hEvent = event.Get();
			ResetEvent(event.Get());

			DWORD moved = 0;
			const DWORD wanted = (DWORD)std::min<size_t>(line.size() - sent, MAXDWORD);

			if (!WriteFile(pipe, line.data() + sent, wanted, nullptr, &overlapped) && GetLastError() != ERROR_IO_PENDING)
				return false;

			if (!FinishPipeIo(pipe, overlapped, stop, moved))
				return false;

			sent += moved;

			if (moved < wanted && IsSet(stop))
			{
				SetLastError(ERROR_OPERATION_ABORTED);
				return false;
			};
		};

		return true;
	};

	std::vector<Process::Listed> Process::List()
	{
		std::vector<BYTE> buffer;
		std::vector<Listed> listed;

		if (!ReadListing(buffer))
			return listed;

		const BYTE* at = buffer.data();

		while (true)
		{
			const SYSTEM_PROCESS_INFORMATION& entry = *(const SYSTEM_PROCESS_INFORMATION*)at;

			listed.push_back({ (uint32_t)(ULONG_PTR)entry.UniqueProcessId, ParentOf(entry), CreateTimeOf(entry), ImageOf(entry) });

			if (entry.NextEntryOffset == 0)
				break;

			at += entry.NextEntryOffset;
		};

		return listed;
	};

	int64_t Process::StartTime(void* process)
	{
		FILETIME created{ };
		FILETIME exited{ };
		FILETIME kernel{ };
		FILETIME user{ };

		if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
			return 0;

		return (int64_t)(((uint64_t)created.dwHighDateTime << 32) | created.dwLowDateTime);
	};

	unsigned long Process::TrueParentOf(
		unsigned long process,
		const std::unordered_map<unsigned long, unsigned long>& parents,
		const std::function<int64_t(unsigned long)>& startOf)
	{
		const auto found = parents.find(process);

		if (found == parents.end() || found->second == 0)
			return 0;

		const int64_t childStart = startOf(process);
		const int64_t parentStart = childStart != 0 ? startOf(found->second) : 0;

		return parentStart != 0 && parentStart > childStart ? 0 : found->second;
	};

	bool Process::Alive(uint32_t id, int64_t startTime)
	{
		return AliveAll({ { id, startTime } }).front();
	};

	// A listing that cannot be read counts as more threads than a frozen process has, so a failure never doubles a task.
	std::vector<bool> Process::AliveAll(const std::vector<std::pair<uint32_t, int64_t>>& processes)
	{
		std::vector<bool> alive(processes.size(), false);
		std::vector<DWORD> running;

		for (size_t index = 0; index < processes.size(); index++)
			if (Answers(processes[index].first, processes[index].second))
			{
				alive[index] = true;
				running.push_back(processes[index].first);
			};

		std::unordered_map<DWORD, size_t> counts;

		if (running.empty() || !ThreadCounts(running, counts))
			return alive;

		for (size_t index = 0; index < processes.size(); index++)
			if (alive[index])
			{
				const auto found = counts.find(processes[index].first);

				alive[index] = found != counts.end() && found->second > frozen_threads;
			};

		return alive;
	};

	void Process::Terminate(uint32_t id, int64_t startTime)
	{
		if (id == 0)
			return;

		const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);

		if (process == nullptr)
			return;

		if (StartTime(process) == startTime && TerminateProcess(process, 0))
			WaitForSingleObject(process, exit_wait_ms);

		CloseHandle(process);
	};

	std::vector<Process::Member> Process::Adopt(void* job)
	{
		const std::unordered_map<DWORD, std::pair<DWORD, std::wstring>> system = SystemParents();
		std::unordered_set<DWORD> refused;

		while (true)
		{
			const std::vector<Member> members = JobMembers(job, system);
			std::unordered_map<DWORD, int64_t> starts;

			for (const Member& member : members)
				starts[member.id] = member.startTime;

			bool adopted = false;

			for (const auto& [id, entry] : system)
			{
				const auto parent = starts.find(entry.first);

				if (parent == starts.end()
					|| starts.contains(id)
					|| refused.contains(id)
					|| _wcsicmp(entry.second.c_str(), console_host) == 0)
					continue;

				const HANDLE process = OpenProcess(adopt_rights, FALSE, id);

				if (process == nullptr)
				{
					refused.insert(id);
					continue;
				};

				const int64_t start = StartTime(process);

				if (start != 0 && parent->second <= start && AssignProcessToJobObject(job, process))
					adopted = true;
				else
					refused.insert(id);

				CloseHandle(process);
			};

			if (!adopted)
				return members;
		};
	};

	namespace
	{
		constexpr wchar_t launch_variable[] = L"LOOM_LAUNCH";
		constexpr size_t max_launch_digits = 18;
		constexpr size_t launch_fields = 4;
		constexpr SIZE_T max_environment_bytes = 4 * 1024 * 1024;
		constexpr ULONG basic_information_class = 0;
		constexpr SIZE_T parameters_environment_offset = 0x80;
		constexpr SIZE_T parameters_environment_size_offset = 0x3F0;
		static_assert(sizeof(void*) == 8, "the offsets are those of a 64-bit process");

		bool IsLaunchEntry(const wchar_t* entry, const size_t length)
		{
			constexpr size_t name_length = std::size(launch_variable) - 1;

			return length > name_length
				&& entry[name_length] == L'='
				&& _wcsnicmp(entry, launch_variable, name_length) == 0;
		};

		// The part of the entry before its equals sign, which an entry like "=C:" starts past.
		std::wstring_view EntryName(const std::wstring& entry)
		{
			const size_t equals = entry.find(L'=', 1);

			return std::wstring_view(entry).substr(0, equals);
		};

		std::optional<Process::Marker> ParseLaunch(std::wstring_view text)
		{
			std::array<uint64_t, launch_fields> numbers{ };

			for (size_t index = 0; index < numbers.size(); index++)
			{
				const size_t end = text.find(L' ');

				if ((end == std::wstring_view::npos) != (index + 1 == numbers.size()))
					return std::nullopt;

				const std::wstring_view part = text.substr(0, end);

				if (part.empty() || part.size() > max_launch_digits)
					return std::nullopt;

				for (const wchar_t digit : part)
				{
					if (digit < L'0' || digit > L'9')
						return std::nullopt;

					numbers[index] = numbers[index] * 10 + (uint64_t)(digit - L'0');
				};

				if (end != std::wstring_view::npos)
					text = text.substr(end + 1);
			};

			if (numbers[0] > UINT32_MAX || numbers[2] > UINT32_MAX || numbers[3] > UINT32_MAX)
				return std::nullopt;

			return Process::Marker{ (uint32_t)numbers[0], (int64_t)numbers[1], (uint32_t)numbers[2], (uint32_t)numbers[3] };
		};

		template<class Value>
		bool ReadValue(
			HANDLE process,
			const void* at,
			Value& value)
		{
			SIZE_T read = 0;

			return ReadProcessMemory(process, at, &value, sizeof(value), &read) && read == sizeof(value);
		};

		std::optional<Process::Marker> EnvironmentLaunch(HANDLE process)
		{
			using Query = LONG (NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

			const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
			const Query query = ntdll != nullptr ? (Query)GetProcAddress(ntdll, "NtQueryInformationProcess") : nullptr;
			PROCESS_BASIC_INFORMATION information{ };
			ULONG returned = 0;

			if (query == nullptr
				|| query(process, basic_information_class, &information, sizeof(information), &returned) < 0
				|| information.PebBaseAddress == nullptr)
				return std::nullopt;

			const char* parameters = nullptr;

			if (!ReadValue(process, (const char*)information.PebBaseAddress + offsetof(PEB, ProcessParameters), parameters) || parameters == nullptr)
				return std::nullopt;

			const wchar_t* environment = nullptr;
			SIZE_T bytes = 0;

			if (!ReadValue(process, parameters + parameters_environment_offset, environment)
				|| !ReadValue(process, parameters + parameters_environment_size_offset, bytes)
				|| environment == nullptr
				|| bytes < sizeof(wchar_t)
				|| bytes > max_environment_bytes)
				return std::nullopt;

			std::vector<wchar_t> block(bytes / sizeof(wchar_t));
			SIZE_T read = 0;

			if (!ReadProcessMemory(process, environment, block.data(), block.size() * sizeof(wchar_t), &read) || read != block.size() * sizeof(wchar_t))
				return std::nullopt;

			const wchar_t* const end = block.data() + block.size();

			for (const wchar_t* at = block.data(); at < end && *at != L'\0';)
			{
				const size_t length = wcsnlen(at, (size_t)(end - at));

				if (at + length == end)
					return std::nullopt;

				if (IsLaunchEntry(at, length))
					return ParseLaunch(std::wstring_view(at + std::size(launch_variable), length - std::size(launch_variable)));

				at += length + 1;
			};

			return std::nullopt;
		};
	};

	std::wstring Process::EnvironmentWith(const Marker& marker)
	{
		std::vector<std::wstring> entries;
		wchar_t* const block = GetEnvironmentStringsW();

		if (block != nullptr)
		{
			for (const wchar_t* at = block; *at != L'\0'; at += wcslen(at) + 1)
				if (!IsLaunchEntry(at, wcslen(at)))
					entries.emplace_back(at);

			FreeEnvironmentStringsW(block);
		};

		entries.push_back(std::wstring(launch_variable) + L'=' + std::to_wstring(marker.launcher) + L' '
			+ std::to_wstring(marker.launcherStart) + L' ' + std::to_wstring(marker.sequence) + L' ' + std::to_wstring(marker.kind));

		std::stable_sort(entries.begin(), entries.end(), [](const std::wstring& first, const std::wstring& second)
		{
			const std::wstring_view left = EntryName(first);
			const std::wstring_view right = EntryName(second);

			return CompareStringOrdinal(left.data(), (int)left.size(), right.data(), (int)right.size(), TRUE) == CSTR_LESS_THAN;
		});

		std::wstring result;

		for (const std::wstring& entry : entries)
		{
			result += entry;
			result += L'\0';
		};

		result += L'\0';

		return result;
	};

	std::optional<Process::Marker> Process::LaunchOfProcess(void* process)
	{
		if (const std::optional<Marker> marker = MarkerOfProcess(process))
			return marker;

		const HANDLE readable = process != nullptr
			? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, GetProcessId((HANDLE)process))
			: nullptr;

		if (readable == nullptr)
			return std::nullopt;

		const std::optional<Marker> launch = EnvironmentLaunch(readable);
		CloseHandle(readable);

		return launch;
	};

	Process::Marker Process::NewMarker(uint32_t kind)
	{
		static const int64_t launcherStart = StartTime(GetCurrentProcess());

		return { GetCurrentProcessId(), launcherStart, ++g_sequence, kind };
	};

	bool Process::SetMarker(void* process, const Marker& marker)
	{
		HANDLE token = nullptr;

		if (!OpenProcessToken(process, TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &token))
			return false;

		std::array<BYTE, SECURITY_MAX_SID_SIZE> sid{ };
		std::vector<char> current;
		bool done = false;

		if (BuildSid(marker, sid) && ReadDefaultDacl(token, current))
		{
			const PACL old = ((const TOKEN_DEFAULT_DACL*)current.data())->DefaultDacl;
			ACL_SIZE_INFORMATION info{ };

			if (old == nullptr || GetAclInformation(old, &info, sizeof(info), AclSizeInformation))
			{
				const size_t size = (old == nullptr ? sizeof(ACL) : info.AclBytesInUse) + 2 * ace_room;
				std::vector<char> built(size);
				const PACL acl = (PACL)built.data();
				bool ready = InitializeAcl(acl, (DWORD)size, ACL_REVISION) != FALSE;

				if (ready && old == nullptr)
				{
					std::array<BYTE, SECURITY_MAX_SID_SIZE> everyone{ };
					DWORD length = (DWORD)everyone.size();
					ready = CreateWellKnownSid(WinWorldSid, nullptr, everyone.data(), &length)
						&& AddAccessAllowedAce(acl, ACL_REVISION, GENERIC_ALL, everyone.data());
				};

				for (DWORD index = 0; ready && old != nullptr && index < info.AceCount; index++)
				{
					void* ace = nullptr;

					if (!GetAce(old, index, &ace))
					{
						ready = false;
						break;
					};

					if (!IsMarkerAce(*(const ACCESS_ALLOWED_ACE*)ace))
						ready = AddAce(acl, ACL_REVISION, MAXDWORD, ace, ((const ACE_HEADER*)ace)->AceSize) != FALSE;
				};

				if (ready && AddAccessAllowedAce(acl, ACL_REVISION, marker_rights, sid.data()))
				{
					TOKEN_DEFAULT_DACL replacement{ acl };
					done = SetTokenInformation(token, TokenDefaultDacl, &replacement, sizeof(replacement)) != FALSE;
				};
			};
		};

		CloseHandle(token);

		return done;
	};

	std::optional<Process::Marker> Process::MarkerOfProcess(void* process)
	{
		DWORD code = 0;

		if (process == nullptr || !GetExitCodeProcess(process, &code) || code != STILL_ACTIVE)
			return std::nullopt;

		HANDLE token = nullptr;

		if (!OpenProcessToken(process, TOKEN_QUERY, &token))
			return std::nullopt;

		std::vector<char> current;
		std::optional<Marker> found;

		if (ReadDefaultDacl(token, current))
		{
			const PACL acl = ((const TOKEN_DEFAULT_DACL*)current.data())->DefaultDacl;
			ACL_SIZE_INFORMATION info{ };

			if (acl != nullptr && GetAclInformation(acl, &info, sizeof(info), AclSizeInformation))
				for (DWORD index = 0; index < info.AceCount && !found; index++)
				{
					void* ace = nullptr;

					if (GetAce(acl, index, &ace) && IsMarkerAce(*(const ACCESS_ALLOWED_ACE*)ace))
						found = MarkerOfSid((PSID)&((const ACCESS_ALLOWED_ACE*)ace)->SidStart);
				};
		};

		CloseHandle(token);

		return found;
	};

	bool Process::SameLaunch(const Marker& first, const Marker& second)
	{
		return first.launcher == second.launcher && first.launcherStart == second.launcherStart && first.sequence == second.sequence;
	};

	std::string Process::MarkerText(const Marker& marker)
	{
		return "launcher " + std::to_string(marker.launcher) + " launch " + std::to_string(marker.sequence)
			+ (marker.kind == detached_kind ? " detached" : " contained");
	};

	bool Process::LauncherAlive(const Marker& marker)
	{
		return Answers(marker.launcher, marker.launcherStart);
	};

	std::vector<Process::Orphan> Process::SweepOrphans(const std::function<void(const std::string&)>& log)
	{
		static std::mutex seenMutex;
		static std::map<std::pair<uint32_t, int64_t>, std::optional<Marker>> seen;

		std::vector<Orphan> orphans;
		const std::vector<Listed> listed = List();

		if (listed.empty())
			return orphans;

		const DWORD own = GetCurrentProcessId();
		const std::lock_guard sweeping(seenMutex);
		std::map<std::pair<uint32_t, int64_t>, std::optional<Marker>> current;
		std::vector<std::pair<Orphan, HANDLE>> found;

		for (const Listed& item : listed)
		{
			const DWORD id = item.id;

			if (id == own || id == 0)
				continue;

			const std::pair<uint32_t, int64_t> key{ id, item.created };
			const auto known = seen.find(key);
			HANDLE process = nullptr;

			if (known != seen.end())
				current.insert(seen.extract(known));
			else
			{
				process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, id);
				current.emplace(key, process != nullptr && StartTime(process) == item.created ? LaunchOfProcess(process) : std::nullopt);
			};

			const std::optional<Marker>& marker = current.at(key);

			if (!marker || LauncherAlive(*marker))
			{
				if (process != nullptr)
					CloseHandle(process);

				continue;
			};

			if (process == nullptr)
				process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, id);

			if (process == nullptr)
				continue;

			if (StartTime(process) != item.created)
			{
				CloseHandle(process);
				continue;
			};

			Orphan orphan;
			orphan.id = id;
			orphan.marker = *marker;
			orphan.image = Text::Narrow(item.image);
			found.emplace_back(std::move(orphan), process);
		};

		seen.swap(current);

		std::unordered_set<DWORD> ids;
		std::unordered_map<DWORD, int> hidden;

		for (const auto& [orphan, process] : found)
			ids.insert(orphan.id);

		if (!ids.empty())
		{
			OrphanSearch search{ &ids, &hidden };

			const HDESK input = OpenInputDesktop(0, FALSE, GENERIC_READ);

			if (input == nullptr || !EnumDesktopWindows(input, &HideOrphanWindow, (LPARAM)&search))
				EnumWindows(&HideOrphanWindow, (LPARAM)&search);

			if (input != nullptr)
				CloseDesktop(input);
		};

		for (auto& [orphan, process] : found)
		{
			orphan.concealed = hidden[orphan.id];

			if (orphan.marker.kind == contained_kind && TerminateProcess(process, 0))
			{
				WaitForSingleObject(process, exit_wait_ms);
				orphan.ended = true;
			};

			CloseHandle(process);

			if (log)
				log("orphan pid " + std::to_string(orphan.id) + " " + orphan.image + " (" + MarkerText(orphan.marker) + ", launcher gone)"
					+ (orphan.ended ? " ended" : "") + (orphan.concealed > 0 ? ", " + std::to_string(orphan.concealed) + " window(s) hidden" : ""));

			orphans.push_back(std::move(orphan));
		};

		return orphans;
	};

	bool Process::WriteAll(void* file, std::string_view line)
	{
		size_t sent = 0;

		while (sent < line.size())
		{
			DWORD written = 0;

			if (!WriteFile(file, line.data() + sent, (DWORD)(line.size() - sent), &written, nullptr))
				return false;

			sent += written;
		};

		return true;
	};

	bool Process::StartDetached(
		const std::filesystem::path& executable,
		const std::vector<std::wstring>& arguments,
		const std::filesystem::path& workingDirectory,
		void*& process,
		std::string& error,
		const Logon* logon,
		void* job)
	{
		if (logon != nullptr && job != nullptr)
		{
			error = "a job cannot be given with another account";
			return false;
		};

		std::wstring line;
		AppendQuoted(line, executable.wstring());

		for (const std::wstring& argument : arguments)
		{
			line += L' ';
			AppendQuoted(line, argument);
		};

		PROCESS_INFORMATION started{ };

		const bool created = logon != nullptr
			? CreateAs(*logon, executable, line, workingDirectory, started)
			: CreateHidden(executable, line, workingDirectory, started, job);

		if (!created)
		{
			error = SystemError(GetLastError());
			return false;
		};

		CloseHandle(started.hThread);
		process = started.hProcess;

		return true;
	};

	bool Process::Launch(
		const std::filesystem::path& executable,
		const std::vector<std::string>& arguments,
		const std::filesystem::path& workingDirectory,
		Launched& launched,
		std::string& error,
		const std::wstring& desktop,
		void* extraJob)
	{
		void* childInput = nullptr;
		void* childOutput = nullptr;
		void* input = nullptr;
		void* output = nullptr;

		const auto closePipes = [&childInput, &childOutput, &input, &output]()
		{
			for (void* const handle : { childInput, childOutput, input, output })
				if (handle != nullptr)
					CloseHandle(handle);
		};

		if (!CreateOwnPipe(input, childInput, false) || !CreateOwnPipe(output, childOutput, true))
		{
			error = SystemError(GetLastError());
			closePipes();
			return false;
		};

		std::array<HANDLE, 2> inherited = { (HANDLE)childInput, (HANDLE)childOutput };

		HANDLE job = CreateJobObjectW(nullptr, nullptr);
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{ };
		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;

		if (job == nullptr || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
		{
			error = SystemError(GetLastError());
			closePipes();

			if (job != nullptr)
				CloseHandle(job);

			return false;
		};

		constexpr DWORD attribute_count = 2;

		SIZE_T attributeSize = 0;
		InitializeProcThreadAttributeList(nullptr, attribute_count, 0, &attributeSize);
		std::vector<char> attributes(attributeSize);

		STARTUPINFOEXW startup{ };
		startup.StartupInfo.cb = sizeof(startup);
		startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
		startup.StartupInfo.hStdInput = (HANDLE)childInput;
		startup.StartupInfo.hStdOutput = (HANDLE)childOutput;
		startup.StartupInfo.hStdError = (HANDLE)childOutput;
		startup.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)attributes.data();

		std::wstring desktopName = desktop;

		if (!desktopName.empty())
			startup.StartupInfo.lpDesktop = desktopName.data();

		InitializeProcThreadAttributeList(startup.lpAttributeList, attribute_count, 0, &attributeSize);
		UpdateProcThreadAttribute(
			startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
			inherited.data(), sizeof(HANDLE) * inherited.size(), nullptr, nullptr);
		std::array<HANDLE, 2> jobs = { (HANDLE)extraJob, job };
		const size_t firstJob = extraJob != nullptr ? 0 : 1;

		UpdateProcThreadAttribute(
			startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
			jobs.data() + firstJob, sizeof(HANDLE) * (jobs.size() - firstJob), nullptr, nullptr);

		std::wstring line;
		AppendQuoted(line, executable.wstring());

		for (const std::string& argument : arguments)
		{
			line += L' ';
			AppendQuoted(line, Text::Wide(argument));
		};

		PROCESS_INFORMATION process{ };

		const Marker marker = NewMarker(contained_kind);
		std::wstring environment = EnvironmentWith(marker);

		const BOOL started = CreateProcessW(
			executable.c_str(), line.data(), nullptr, nullptr, TRUE,
			CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
			environment.data(), workingDirectory.empty() ? nullptr : workingDirectory.c_str(),
			&startup.StartupInfo, &process);

		const DWORD startError = GetLastError();
		DeleteProcThreadAttributeList(startup.lpAttributeList);

		if (!started)
		{
			error = SystemError(startError);
			closePipes();
			CloseHandle(job);
			return false;
		};

		if (!SetMarker(process.hProcess, marker))
		{
			error = "its process could not be marked: " + SystemError(GetLastError());
			TerminateJobObject(job, 1);
			CloseHandle(process.hThread);
			CloseHandle(process.hProcess);
			closePipes();
			CloseHandle(job);
			return false;
		};

		ResumeThread(process.hThread);
		CloseHandle(process.hThread);
		CloseHandle(childInput);
		CloseHandle(childOutput);

		launched = { process.hProcess, job, input, output, marker };

		return true;
	};
};
