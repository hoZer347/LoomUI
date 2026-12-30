#include "ConsoleGuard.h"

#include "Text.h"

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <future>
#include <map>
#include <string_view>
#include <unordered_map>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <TlHelp32.h>
#include <winternl.h>


namespace Loom
{
	namespace
	{
		#pragma region Constants

		constexpr const wchar_t* console_class = L"ConsoleWindowClass";
		constexpr const wchar_t* pseudo_class = L"PseudoConsoleWindow";
		constexpr const wchar_t* terminal_class = L"CASCADIA_HOSTING_WINDOW_CLASS";
		constexpr size_t class_capacity = 64;
		constexpr const char* stamp_format = "%02d:%02d:%02d.%03d ";
		constexpr size_t stamp_capacity = 16;
		constexpr UINT hide_flags = SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSENDCHANGING;

		constexpr DWORD no_thread = 0;
		constexpr UINT expire_step_ms = 250;
		constexpr ULONGLONG hold_limit_ms = 3000;
		constexpr ULONGLONG filetime_per_ms = 10000;
		constexpr ULONGLONG recent_spawn = hold_limit_ms * filetime_per_ms;
		constexpr size_t job_process_capacity = 256;
		constexpr int filetime_shift = 32;
		constexpr ULONG command_line_class = 60;
		constexpr const wchar_t* handoff_argument = L"-Embedding";
		constexpr const wchar_t* ntdll_name = L"ntdll.dll";
		constexpr const char* query_name = "NtQueryInformationProcess";
		constexpr size_t command_line_capacity = 4096;
		constexpr size_t ancestry_depth_cap = 32;
		constexpr ULONG handle_class = 51;
		constexpr ULONG no_type = 0xFFFFFFFF;
		constexpr LONG length_mismatch = (LONG)0xC0000004;
		constexpr size_t handle_buffer_start = 64 * 1024;
		constexpr size_t handle_buffer_limit = 64 * 1024 * 1024;
		constexpr unsigned sweep_ticks = 4;
		constexpr size_t title_capacity = 128;
		constexpr size_t image_capacity = 1024;
		constexpr DWORD adopt_rights = PROCESS_SET_QUOTA | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE;
		constexpr DWORD end_wait_ms = 500;

		using QueryProcess = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

		thread_local Process::ConsoleGuard* t_watching = nullptr;

		#pragma endregion

		#pragma region Helpers

		void Vanish(HWND window)
		{
			SetWindowPos(window, nullptr, 0, 0, 0, 0, hide_flags);
		};

		bool HasClass(HWND window, const wchar_t* expected)
		{
			wchar_t name[class_capacity]{ };

			return GetClassNameW(window, name, (int)class_capacity) > 0 && std::wcscmp(name, expected) == 0;
		};

		ULONGLONG Ticks(const FILETIME& time)
		{
			return ((ULONGLONG)time.dwHighDateTime << filetime_shift) | time.dwLowDateTime;
		};

		bool StartedRecently(HANDLE process)
		{
			FILETIME created, exited, kernel, user, now;

			if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
				return false;

			GetSystemTimeAsFileTime(&now);

			return Ticks(now) >= Ticks(created) && Ticks(now) - Ticks(created) <= recent_spawn;
		};

		std::wstring CommandLineOf(HANDLE process)
		{
			const QueryProcess query = (QueryProcess)GetProcAddress(GetModuleHandleW(ntdll_name), query_name);

			if (query == nullptr)
				return { };

			std::vector<char> buffer(command_line_capacity);
			ULONG length = 0;

			if (query(process, command_line_class, buffer.data(), (ULONG)buffer.size(), &length) < 0)
				return { };

			const UNICODE_STRING& line = *(const UNICODE_STRING*)buffer.data();

			return std::wstring(line.Buffer, line.Length / sizeof(wchar_t));
		};

		bool HasArgument(HANDLE process, const wchar_t* argument)
		{
			return CommandLineOf(process).find(argument) != std::wstring::npos;
		};

		std::unordered_map<DWORD, DWORD> ParentsOfAll()
		{
			std::unordered_map<DWORD, DWORD> parents;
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

		#pragma endregion
	};

	#pragma region ConsoleGuard

	Process::ConsoleGuard::ConsoleGuard(
		void* job,
		void* desktop,
		std::function<bool(unsigned long process)> shown,
		std::function<void(const std::string& line)> log,
		std::optional<Process::Marker> marker)
		: m_job(job)
		, m_shown(std::move(shown))
		, m_log(std::move(log))
	{
		if (marker)
			m_markers.push_back(*marker);

		Learn();

		std::promise<DWORD> ready;
		std::future<DWORD> id = ready.get_future();

		m_watcher = std::thread(&Process::ConsoleGuard::Watch, this, desktop, std::move(ready));
		m_thread = id.get();
	};

	Process::ConsoleGuard::~ConsoleGuard()
	{
		End();

		if (m_thread != no_thread)
			PostThreadMessageW(m_thread, WM_QUIT, 0, 0);

		if (m_watcher.joinable())
			m_watcher.join();
	};

	void Process::ConsoleGuard::Watch(void* desktop, std::promise<unsigned long> announce)
	{
		if (desktop != nullptr && !SetThreadDesktop((HDESK)desktop))
		{
			announce.set_value(no_thread);

			return;
		};

		MSG message;
		PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

		t_watching = this;
		m_foreground = GetForegroundWindow();

		const HWINEVENTHOOK created = SetWinEventHook(
			EVENT_OBJECT_CREATE, EVENT_OBJECT_CREATE, nullptr, (WINEVENTPROC)&Process::ConsoleGuard::OnEvent, 0, 0,
			WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
		const HWINEVENTHOOK shown = SetWinEventHook(
			EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, (WINEVENTPROC)&Process::ConsoleGuard::OnEvent, 0, 0,
			WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
		const HWINEVENTHOOK focused = SetWinEventHook(
			EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, (WINEVENTPROC)&Process::ConsoleGuard::OnEvent, 0, 0,
			WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

		announce.set_value(created != nullptr && shown != nullptr && focused != nullptr ? GetCurrentThreadId() : no_thread);

		if (created == nullptr || shown == nullptr || focused == nullptr)
			return;

		const UINT_PTR timer = SetTimer(nullptr, 0, expire_step_ms, nullptr);

		Sweep();

		EnumWindows(
			[](HWND window, LPARAM guard)
			{
				((ConsoleGuard*)guard)->Hide(window);

				return TRUE;
			},
			(LPARAM)this);

		while (GetMessageW(&message, nullptr, 0, 0) > 0)
		{
			if (message.message == WM_TIMER && message.hwnd == nullptr)
			{
				Settle();

				if (++m_tick % sweep_ticks == 0)
					Sweep();
			};

			TranslateMessage(&message);
			DispatchMessageW(&message);
		};

		KillTimer(nullptr, timer);
		UnhookWinEvent(created);
		UnhookWinEvent(shown);
		UnhookWinEvent(focused);
		t_watching = nullptr;
	};

	void Process::ConsoleGuard::Hide(void* window)
	{
		const HWND handle = (HWND)window;
		wchar_t name[class_capacity]{ };

		if (GetClassNameW(handle, name, (int)class_capacity) <= 0)
			return;

		if (ConcealEscaped(window))
			return;

		if (std::wcscmp(name, terminal_class) == 0)
		{
			if (Holding(handle))
				Vanish(handle);
			else if (Hidable(handle))
				Conceal(handle, true);
		}
		else if (std::wcscmp(name, pseudo_class) == 0)
		{
			const HWND terminal = GetAncestor(handle, GA_ROOTOWNER);

			if (terminal == handle || !HasClass(terminal, terminal_class))
				return;

			if (Hidable(terminal))
			{
				Release(terminal, false);
				Conceal(terminal, true);
			}
			else
				Release(terminal, true);
		}
		else if (std::wcscmp(name, console_class) == 0
			&& IsWindowVisible(handle)
			&& GetAncestor(handle, GA_PARENT) == GetDesktopWindow()
			&& Owns(handle))
			Conceal(handle, false);
	};

	bool Process::ConsoleGuard::Owns(void* window) const
	{
		DWORD owner = 0;
		GetWindowThreadProcessId((HWND)window, &owner);

		if (!m_shown && MemberId(owner))
			return true;

		return Judge(window, ParentsOfAll()).ours;
	};

	void Process::ConsoleGuard::Conceal(void* window, bool terminal)
	{
		Vanish((HWND)window);

		const bool known = std::any_of(
			m_hidden.begin(),
			m_hidden.end(),
			[window](const Concealed& concealed)
			{
				return concealed.window == window;
			});

		if (known)
			return;

		m_hidden.push_back({ window, terminal });

		if (!m_log)
			return;

		DWORD owner = 0;
		GetWindowThreadProcessId((HWND)window, &owner);

		wchar_t name[class_capacity]{ };
		wchar_t title[title_capacity]{ };
		GetClassNameW((HWND)window, name, (int)class_capacity);
		GetWindowTextW((HWND)window, title, (int)title_capacity);

		Note("hid window of class " + Text::Narrow(name) + " titled \"" + Text::Narrow(title) + "\", owned by " + Describe(owner));
	};

	void Process::ConsoleGuard::Hold(void* window)
	{
		if (!HasClass((HWND)window, terminal_class) || Holding(window) || !SpawnedRecently())
			return;

		if (!Handoff(window) && Clients(window).empty())
			return;

		Vanish((HWND)window);
		m_held.push_back({ window, GetTickCount64(), false });
	};

	void Process::ConsoleGuard::Settle()
	{
		const ULONGLONG now = GetTickCount64();

		for (size_t index = m_held.size(); index-- > 0;)
		{
			void* const terminal = m_held[index].terminal;
			const bool expired = now - m_held[index].since >= hold_limit_ms;
			const Link link = Inspect(terminal);

			if (link.claimed || link.foreign)
				Release(terminal, true);
			else if (link.linked)
			{
				Release(terminal, false);
				Conceal(terminal, true);
			}
			else if (expired)
				Release(terminal, true);
		};

		for (size_t index = m_hidden.size(); index-- > 0;)
		{
			const Concealed concealed = m_hidden[index];
			bool stays = IsWindow((HWND)concealed.window) != FALSE;

			bool reveal = false;

			if (stays && concealed.terminal)
			{
				const Link link = Inspect(concealed.window);
				reveal = link.claimed || link.foreign;
			}
			else if (stays)
				reveal = Judge(concealed.window, ParentsOfAll()).claimed;

			if (reveal)
			{
				ShowWindow((HWND)concealed.window, SW_SHOWNOACTIVATE);
				stays = false;
			};

			if (!stays)
				m_hidden.erase(m_hidden.begin() + index);
		};

		EnumWindows(
			[](HWND window, LPARAM guard)
			{
				ConsoleGuard& self = *(ConsoleGuard*)guard;

				if (IsWindowVisible(window)
					&& HasClass(window, terminal_class)
					&& !self.Holding(window)
					&& self.Hidable(window))
					self.Conceal(window, true);

				return TRUE;
			},
			(LPARAM)this);
	};

	void Process::ConsoleGuard::Release(void* terminal, bool show)
	{
		const auto found = std::find_if(
			m_held.begin(),
			m_held.end(),
			[terminal](const Held& held)
			{
				return held.terminal == terminal;
			});

		if (found == m_held.end())
			return;

		const bool focused = found->focused;
		m_held.erase(found);

		if (!show)
			return;

		ShowWindow((HWND)terminal, SW_SHOWNA);

		if (focused)
			SetForegroundWindow((HWND)terminal);
	};

	void Process::ConsoleGuard::Foreground(void* window)
	{
		if (!Holding(window))
		{
			m_foreground = window;

			return;
		};

		for (Held& held : m_held)
			if (held.terminal == window)
				held.focused = true;

		if (m_foreground != nullptr && IsWindow((HWND)m_foreground))
			SetForegroundWindow((HWND)m_foreground);
	};

	bool Process::ConsoleGuard::Holding(void* terminal) const
	{
		return std::any_of(
			m_held.begin(),
			m_held.end(),
			[terminal](const Held& held)
			{
				return held.terminal == terminal;
			});
	};

	bool Process::ConsoleGuard::Handoff(void* window) const
	{
		DWORD process = 0;
		GetWindowThreadProcessId((HWND)window, &process);
		const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);

		if (handle == nullptr)
			return false;

		const bool handed = StartedRecently(handle) && HasArgument(handle, handoff_argument);
		CloseHandle(handle);

		return handed;
	};

	Process::ConsoleGuard::Standing Process::ConsoleGuard::Judge(
		void* window,
		const std::unordered_map<unsigned long, unsigned long>& parents) const
	{
		DWORD owner = 0;
		GetWindowThreadProcessId((HWND)window, &owner);

		std::unordered_map<unsigned long, int64_t> starts;

		const auto startOf = [&starts](unsigned long process) -> int64_t
		{
			const auto known = starts.find(process);

			if (known != starts.end())
				return known->second;

			const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
			const int64_t start = handle != nullptr ? Process::StartTime(handle) : 0;

			if (handle != nullptr)
				CloseHandle(handle);

			return starts.emplace(process, start).first->second;
		};

		const auto parentOf = [&parents, &startOf](DWORD process) -> DWORD
		{
			return Process::TrueParentOf(process, parents, startOf);
		};

		std::vector<DWORD> chain{ owner };
		const bool ownerInJob = MemberId(owner);
		const bool parentInJob = MemberId(parentOf(owner));

		for (DWORD next = parentOf(owner);
			next != 0
				&& chain.size() < ancestry_depth_cap
				&& std::find(chain.begin(), chain.end(), next) == chain.end()
				&& MemberId(next);
			next = parentOf(next))
			chain.push_back(next);

		const bool claimed = m_shown && std::any_of(chain.begin(), chain.end(), m_shown);

		return { (ownerInJob || parentInJob) && !claimed, claimed };
	};

	bool Process::ConsoleGuard::SpawnedRecently() const
	{
		std::vector<char> buffer(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + job_process_capacity * sizeof(ULONG_PTR));
		const JOBOBJECT_BASIC_PROCESS_ID_LIST& list = *(const JOBOBJECT_BASIC_PROCESS_ID_LIST*)buffer.data();

		QueryInformationJobObject((HANDLE)m_job, JobObjectBasicProcessIdList, buffer.data(), (DWORD)buffer.size(), nullptr);

		for (DWORD index = 0; index < list.NumberOfProcessIdsInList; index++)
		{
			const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)list.ProcessIdList[index]);

			if (process == nullptr)
				continue;

			const bool recent = StartedRecently(process);
			CloseHandle(process);

			if (recent)
				return true;
		};

		return false;
	};

	Process::ConsoleGuard::Pseudos Process::ConsoleGuard::Scan(void* terminal) const
	{
		struct Search
		{
			const ConsoleGuard* guard;
			HWND terminal;
			std::unordered_map<DWORD, DWORD> parents;
			bool snapshotted;
			Pseudos found;
		} search{ this, (HWND)terminal, { }, false, { } };

		EnumWindows(
			[](HWND window, LPARAM state)
			{
				Search& search = *(Search*)state;

				if (!HasClass(window, pseudo_class) || GetAncestor(window, GA_ROOTOWNER) != search.terminal)
					return TRUE;

				search.found.count++;

				if (!search.snapshotted)
				{
					search.parents = ParentsOfAll();
					search.snapshotted = true;
				};

				const Standing standing = search.guard->Judge(window, search.parents);

				if (standing.ours)
					search.found.ours++;

				if (standing.claimed)
					search.found.claimed++;

				return TRUE;
			},
			(LPARAM)&search);

		return search.found;
	};

	std::vector<unsigned long> Process::ConsoleGuard::Clients(void* window) const
	{
		DWORD owner = 0;
		GetWindowThreadProcessId((HWND)window, &owner);
		const HANDLE source = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION, FALSE, owner);
		std::vector<unsigned long> clients;

		if (source == nullptr)
			return clients;

		thread_local std::vector<char> buffer;
		const ULONG processType = ProcessTypeIndex();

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
				const bool member = process != 0 && Member(copy);
				CloseHandle(copy);

				if (member && std::find(clients.begin(), clients.end(), process) == clients.end())
					clients.push_back(process);
			};
		};

		CloseHandle(source);

		return clients;
	};

	Process::ConsoleGuard::Link Process::ConsoleGuard::Inspect(void* terminal) const
	{
		const std::vector<unsigned long> clients = Clients(terminal);
		const Pseudos pseudos = Scan(terminal);
		const bool shown = m_shown && std::any_of(clients.begin(), clients.end(), m_shown);

		return { !clients.empty() || pseudos.count > 0, shown || pseudos.claimed > 0, pseudos.count > pseudos.ours };
	};

	bool Process::ConsoleGuard::Hidable(void* terminal) const
	{
		const Link link = Inspect(terminal);

		return link.linked && !link.claimed && !link.foreign;
	};

	bool Process::ConsoleGuard::Learned(const Process::Marker& marker) const
	{
		const std::lock_guard lock(m_mutex);

		return std::any_of(
			m_markers.begin(),
			m_markers.end(),
			[&marker](const Process::Marker& known)
			{
				return Process::SameLaunch(known, marker);
			});
	};

	void Process::ConsoleGuard::Learn()
	{
		std::vector<char> buffer(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + job_process_capacity * sizeof(ULONG_PTR));
		const JOBOBJECT_BASIC_PROCESS_ID_LIST& list = *(const JOBOBJECT_BASIC_PROCESS_ID_LIST*)buffer.data();

		if (!QueryInformationJobObject((HANDLE)m_job, JobObjectBasicProcessIdList, buffer.data(), (DWORD)buffer.size(), nullptr)
			&& GetLastError() != ERROR_MORE_DATA)
			return;

		std::vector<Process::Marker> found;
		std::vector<std::pair<uint32_t, int64_t>> members;

		for (DWORD index = 0; index < list.NumberOfProcessIdsInList; index++)
		{
			const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)list.ProcessIdList[index]);

			if (process == nullptr)
				continue;

			BOOL inside = FALSE;
			const bool member = IsProcessInJob(process, (HANDLE)m_job, &inside) && inside;
			const std::optional<Process::Marker> marker = member ? Process::MarkerOfProcess(process) : std::nullopt;

			if (member)
				members.emplace_back((uint32_t)list.ProcessIdList[index], Process::StartTime(process));

			CloseHandle(process);

			if (marker)
				found.push_back(*marker);
		};

		for (const Process::Marker& marker : found)
		{
			const bool inner = std::ranges::find(members, std::make_pair(marker.launcher, marker.launcherStart)) != members.end();

			if (inner && !Learned(marker))
			{
				const std::lock_guard lock(m_mutex);
				m_markers.push_back(marker);
			};
		};
	};

	bool Process::ConsoleGuard::Member(void* process) const
	{
		BOOL inside = FALSE;

		if (IsProcessInJob((HANDLE)process, (HANDLE)m_job, &inside) && inside)
			return true;

		const std::optional<Process::Marker> marker = Process::MarkerOfProcess(process);

		return marker && Learned(*marker);
	};

	bool Process::ConsoleGuard::MemberId(unsigned long id) const
	{
		const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);

		if (process == nullptr)
			return false;

		const bool member = Member(process);
		CloseHandle(process);

		return member;
	};

	void Process::ConsoleGuard::Refresh()
	{
		const std::vector<Process::Listed> listed = Process::List();

		if (listed.empty())
			return;

		const DWORD own = GetCurrentProcessId();
		const std::lock_guard lock(m_seenMutex);
		std::map<Seen, std::optional<Process::Marker>> current;

		for (const Process::Listed& item : listed)
		{
			if (item.id == own || item.id == 0)
				continue;

			const Seen key{ item.id, item.created };
			const auto known = m_seen.find(key);

			if (known != m_seen.end())
			{
				current.insert(m_seen.extract(known));
				continue;
			};

			std::optional<Process::Marker> marker;
			const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, item.id);

			if (process != nullptr)
			{
				if (Process::StartTime(process) == item.created)
					marker = Process::MarkerOfProcess(process);

				CloseHandle(process);
			};

			current.emplace(key, marker);
		};

		m_seen.swap(current);
	};

	std::vector<Process::ConsoleGuard::Marked> Process::ConsoleGuard::LearnedProcesses() const
	{
		std::vector<Marked> marked;

		{
			const std::lock_guard lock(m_seenMutex);

			for (const auto& [key, marker] : m_seen)
				if (marker)
					marked.push_back({ key.first, key.second, *marker });
		};

		std::erase_if(
			marked,
			[this](const Marked& found)
			{
				return !Learned(found.marker);
			});

		return marked;
	};

	std::optional<Process::Marker> Process::ConsoleGuard::Cached(void* process)
	{
		const Seen key{ GetProcessId((HANDLE)process), Process::StartTime(process) };
		const std::lock_guard lock(m_seenMutex);
		const auto known = m_seen.find(key);

		if (known != m_seen.end())
			return known->second;

		return m_seen.emplace(key, Process::MarkerOfProcess(process)).first->second;
	};

	bool Process::ConsoleGuard::Escaped(void* process, Process::Marker& marker)
	{
		const std::optional<Process::Marker> found = Cached(process);

		if (!found || !Learned(*found))
			return false;

		marker = *found;

		BOOL inside = FALSE;

		if (!IsProcessInJob((HANDLE)process, (HANDLE)m_job, &inside) || !inside)
			return true;

		const DWORD id = GetProcessId((HANDLE)process);
		const int64_t start = Process::StartTime(process);
		const std::lock_guard lock(m_mutex);

		return std::any_of(
			m_escapees.begin(),
			m_escapees.end(),
			[id, start](const Escapee& escapee)
			{
				return escapee.adopted && escapee.id == id && escapee.start == start;
			});
	};

	void Process::ConsoleGuard::Note(const std::string& line) const
	{
		if (!m_log)
			return;

		SYSTEMTIME now;
		GetLocalTime(&now);

		char stamp[stamp_capacity];
		snprintf(stamp, sizeof(stamp), stamp_format, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);

		const std::lock_guard lock(m_logMutex);
		m_log(stamp + line);
	};

	std::string Process::ConsoleGuard::Describe(unsigned long id) const
	{
		std::string text = "pid " + std::to_string(id);
		const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);

		if (process == nullptr)
			return text;

		wchar_t image[image_capacity]{ };
		DWORD length = (DWORD)image_capacity;

		if (QueryFullProcessImageNameW(process, 0, image, &length))
			text += " " + Text::Narrow(image);

		const std::wstring line = CommandLineOf(process);

		if (!line.empty())
			text += " command line " + Text::Narrow(line);

		const std::unordered_map<DWORD, DWORD> parents = ParentsOfAll();
		const auto parent = parents.find(id);

		if (parent != parents.end())
			text += " parent pid " + std::to_string(parent->second);

		const std::optional<Process::Marker> marker = Process::MarkerOfProcess(process);

		if (marker)
			text += " (" + Process::MarkerText(*marker) + ")";

		CloseHandle(process);

		return text;
	};

	bool Process::ConsoleGuard::ConcealEscaped(void* window)
	{
		const HWND handle = (HWND)window;

		if (!IsWindowVisible(handle) || GetAncestor(handle, GA_PARENT) != GetDesktopWindow())
			return false;

		DWORD owner = 0;
		GetWindowThreadProcessId(handle, &owner);

		if (owner == GetCurrentProcessId())
			return false;

		const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, owner);

		if (process == nullptr)
			return false;

		Process::Marker marker;
		const bool escaped = Escaped(process, marker);
		CloseHandle(process);

		if (!escaped || (m_shown && Judge(window, ParentsOfAll()).claimed))
			return false;

		Conceal(window, false);

		return true;
	};

	void Process::ConsoleGuard::Adopt()
	{
		const std::lock_guard adopting(m_adoptMutex);

		{
			const std::lock_guard lock(m_mutex);

			if (m_ended)
				return;
		};

		Refresh();

		for (const Marked& found : LearnedProcesses())
		{
			if (found.marker.kind != Process::contained_kind)
				continue;

			const DWORD id = found.id;
			const HANDLE process = OpenProcess(adopt_rights, FALSE, id);

			if (process == nullptr)
				continue;

			BOOL inside = FALSE;
			const int64_t start = Process::StartTime(process);

			if (start != found.created || (IsProcessInJob(process, (HANDLE)m_job, &inside) && inside))
			{
				CloseHandle(process);
				continue;
			};

			if (AssignProcessToJobObject((HANDLE)m_job, process))
			{
				{
					const std::lock_guard lock(m_mutex);
					m_escapees.push_back({ id, nullptr, start, true });
				};

				Note("adopted into the job " + Describe(id));
				CloseHandle(process);
				continue;
			};

			const DWORD why = GetLastError();
			const std::lock_guard lock(m_mutex);
			const bool kept = std::any_of(
				m_escapees.begin(),
				m_escapees.end(),
				[id, start](const Escapee& escapee)
				{
					return !escapee.adopted && escapee.id == id && escapee.start == start;
				});

			if (kept)
			{
				CloseHandle(process);
				continue;
			};

			m_escapees.push_back({ id, process, start, false });
			Note("could not adopt, will end it with the guard (error " + std::to_string(why) + ") " + Describe(id));
		};
	};

	void Process::ConsoleGuard::Sweep()
	{
		Learn();
		Adopt();

		EnumWindows(
			[](HWND window, LPARAM guard)
			{
				((ConsoleGuard*)guard)->ConcealEscaped(window);

				return TRUE;
			},
			(LPARAM)this);
	};

	void Process::ConsoleGuard::End()
	{
		{
			const std::lock_guard lock(m_mutex);

			if (m_ended)
				return;

			m_ended = true;
		};

		const std::lock_guard adopting(m_adoptMutex);

		Learn();

		std::vector<Escapee> kept;

		{
			const std::lock_guard lock(m_mutex);
			kept.swap(m_escapees);
		};

		std::vector<DWORD> adopted;

		for (const Escapee& escapee : kept)
		{
			if (escapee.adopted)
			{
				adopted.push_back(escapee.id);
				continue;
			};

			Note("ended " + Describe(escapee.id));

			if (Process::StartTime(escapee.handle) == escapee.start && TerminateProcess(escapee.handle, 0))
				WaitForSingleObject(escapee.handle, end_wait_ms);

			CloseHandle(escapee.handle);
		};

		Refresh();

		for (const Marked& found : LearnedProcesses())
		{
			if (found.marker.kind != Process::contained_kind)
				continue;

			const HANDLE process = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, found.id);

			if (process == nullptr)
				continue;

			BOOL inside = FALSE;
			const bool heldByJob = IsProcessInJob(process, (HANDLE)m_job, &inside) && inside && std::find(adopted.begin(), adopted.end(), found.id) == adopted.end();

			if (Process::StartTime(process) == found.created && !heldByJob)
			{
				Note("ended " + Describe(found.id));

				if (TerminateProcess(process, 0))
					WaitForSingleObject(process, end_wait_ms);
			};

			CloseHandle(process);
		};
	};

	void __stdcall Process::ConsoleGuard::OnEvent(
		void*,
		unsigned long event,
		void* window,
		long object,
		long child,
		unsigned long,
		unsigned long)
	{
		if (t_watching == nullptr || object != OBJID_WINDOW || child != CHILDID_SELF)
			return;

		if (event == EVENT_SYSTEM_FOREGROUND)
			t_watching->Foreground(window);
		else if (event == EVENT_OBJECT_CREATE)
			t_watching->Hold(window);
		else if (event == EVENT_OBJECT_SHOW)
			t_watching->Hide(window);
	};

	#pragma endregion
};
