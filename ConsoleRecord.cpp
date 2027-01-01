#include "ConsoleRecord.h"

#include "ConsoleRecordLog.h"
#include "Text.h"

#include <algorithm>
#include <cwchar>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>


namespace Loom
{
	namespace
	{
		constexpr const wchar_t* console_class = L"ConsoleWindowClass";
		constexpr const wchar_t* terminal_class = L"CASCADIA_HOSTING_WINDOW_CLASS";
		constexpr size_t class_capacity = 64;
		constexpr size_t title_capacity = 256;
		constexpr DWORD no_thread = 0;
		constexpr UINT_PTR no_timer = 0;
		constexpr UINT shortest_delay_ms = 1;
		constexpr const char* destroyed_state = "destroyed";
		constexpr const char* hidden_state = "hidden";
		constexpr const char* open_state = "still open";
		constexpr const char* stopped_state = "recorder stopped";

		thread_local Process::ConsoleRecord* t_recording = nullptr;

		bool Recorded(HWND window)
		{
			wchar_t name[class_capacity]{ };

			if (GetClassNameW(window, name, (int)class_capacity) <= 0)
				return false;

			return GetAncestor(window, GA_PARENT) == GetDesktopWindow()
				&& (std::wcscmp(name, console_class) == 0 || std::wcscmp(name, terminal_class) == 0);
		};

		std::string ClassOf(HWND window)
		{
			wchar_t name[class_capacity]{ };
			GetClassNameW(window, name, (int)class_capacity);

			return Text::Narrow(name);
		};

		std::string TitleOf(HWND window)
		{
			wchar_t title[title_capacity]{ };
			GetWindowTextW(window, title, (int)title_capacity);

			return Text::Narrow(title);
		};

		bool Known(
			const std::vector<Console::Facts>& clients,
			unsigned long id,
			int64_t start)
		{
			return std::any_of(
				clients.begin(),
				clients.end(),
				[id, start](const Console::Facts& known)
				{
					return known.id == id && known.start == start;
				});
		};
	};

	Process::ConsoleRecord::ConsoleRecord(
		std::filesystem::path file,
		void* desktop)
		: ConsoleRecord(std::move(file), desktop, Limits{ })
	{
	};

	Process::ConsoleRecord::ConsoleRecord(
		std::filesystem::path file,
		void* desktop,
		Limits limits)
		: m_file(std::move(file))
		, m_limits(limits)
	{
		std::promise<DWORD> ready;
		std::future<DWORD> id = ready.get_future();

		m_watcher = std::thread(&Process::ConsoleRecord::Watch, this, desktop, std::move(ready));
		m_thread = id.get();
	};

	Process::ConsoleRecord::~ConsoleRecord()
	{
		if (m_thread != no_thread)
			PostThreadMessageW(m_thread, WM_QUIT, 0, 0);

		if (m_watcher.joinable())
			m_watcher.join();
	};

	void Process::ConsoleRecord::Watch(
		void* desktop,
		std::promise<unsigned long> ready)
	{
		if (desktop != nullptr && !SetThreadDesktop((HDESK)desktop))
		{
			ready.set_value(no_thread);

			return;
		};

		MSG message;
		PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

		t_recording = this;

		const HWINEVENTHOOK hook = SetWinEventHook(
			EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE, nullptr, (WINEVENTPROC)&Process::ConsoleRecord::OnEvent, 0, 0,
			WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

		ready.set_value(hook != nullptr ? GetCurrentThreadId() : no_thread);

		if (hook == nullptr)
			return;

		EnumWindows(
			[](HWND window, LPARAM recorder)
			{
				((ConsoleRecord*)recorder)->Begin(window);

				return TRUE;
			},
			(LPARAM)this);

		while (GetMessageW(&message, nullptr, 0, 0) > 0)
		{
			if (message.message == WM_TIMER && message.hwnd == nullptr && message.wParam == m_timer)
				Tick();

			TranslateMessage(&message);
			DispatchMessageW(&message);
		};

		UnhookWinEvent(hook);

		if (m_timer != no_timer)
			KillTimer(nullptr, m_timer);

		for (auto& [window, tracked] : m_windows)
			if (!tracked.written)
				Write(tracked, stopped_state);

		t_recording = nullptr;
	};

	void Process::ConsoleRecord::Begin(void* window)
	{
		const HWND handle = (HWND)window;

		if (m_windows.contains(window) || !Recorded(handle))
			return;

		Tracked& tracked = m_windows[window];
		tracked.stamp = Console::StampNow();
		tracked.windowClass = ClassOf(handle);
		tracked.title = TitleOf(handle);
		tracked.seen = GetTickCount64();

		if (IsWindowVisible(handle))
		{
			tracked.visibleSince = tracked.seen;
			tracked.everVisible = true;
		};

		Resolve(window, tracked);
		Arm();
	};

	void Process::ConsoleRecord::Shown(void* window)
	{
		if (const auto earlier = m_windows.find(window);
			earlier != m_windows.end()
			&& earlier->second.written
			&& earlier->second.visibleSince == 0)
			m_windows.erase(earlier);

		Begin(window);

		const auto found = m_windows.find(window);

		if (found == m_windows.end())
			return;

		Tracked& tracked = found->second;

		if (tracked.visibleSince == 0)
			tracked.visibleSince = GetTickCount64();

		tracked.everVisible = true;
		tracked.title = TitleOf((HWND)window);

		if (!tracked.resolved)
			Resolve(window, tracked);
	};

	void Process::ConsoleRecord::Hidden(void* window)
	{
		const auto found = m_windows.find(window);

		if (found == m_windows.end() || found->second.written)
			return;

		Tracked& tracked = found->second;

		if (tracked.visibleSince != 0)
			tracked.visibleMs += (int64_t)(GetTickCount64() - tracked.visibleSince);

		tracked.visibleSince = 0;
		tracked.title = TitleOf((HWND)window);
		Resolve(window, tracked);
		Write(tracked, hidden_state);
		Arm();
	};

	void Process::ConsoleRecord::Destroyed(void* window)
	{
		const auto found = m_windows.find(window);

		if (found == m_windows.end())
			return;

		Tracked& tracked = found->second;

		if (!tracked.written)
		{
			if (tracked.visibleSince != 0)
				tracked.visibleMs += (int64_t)(GetTickCount64() - tracked.visibleSince);

			Write(tracked, destroyed_state);
		};

		m_windows.erase(found);
		Arm();
	};

	void Process::ConsoleRecord::Resolve(
		void* window,
		Tracked& tracked)
	{
		if (!IsWindow((HWND)window))
			return;

		DWORD ownerId = 0;
		GetWindowThreadProcessId((HWND)window, &ownerId);

		if (!tracked.ownerRead)
		{
			const HANDLE owner = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ownerId);

			if (owner != nullptr)
			{
				tracked.owner = Console::ReadFacts(owner);
				tracked.ownerRead = true;
				CloseHandle(owner);
			};
		};

		Console::ForEachHeldProcess(
			window,
			[&tracked, ownerId](void* process, unsigned long id)
			{
				if (id != ownerId
					&& !Known(tracked.clients, id, Process::StartTime(process)))
					tracked.clients.push_back(Console::ReadFacts(process));
			});

		tracked.resolved = !tracked.clients.empty();
	};

	void Process::ConsoleRecord::Write(
		Tracked& tracked,
		const std::string& state)
	{
		int64_t visibleMs = tracked.visibleMs;

		if (tracked.visibleSince != 0)
			visibleMs += (int64_t)(GetTickCount64() - tracked.visibleSince);

		Console::WindowLine line;
		line.stamp = tracked.stamp;
		line.windowClass = tracked.windowClass;
		line.title = tracked.title;
		line.shown = tracked.everVisible;
		line.visibleMs = visibleMs;
		line.state = state;
		line.owner = tracked.owner;
		line.clients = tracked.clients;

		Console::AppendCapped(m_file, Console::FormatLine(line), m_limits.cap);
		tracked.written = true;
	};

	void Process::ConsoleRecord::Tick()
	{
		const uint64_t now = GetTickCount64();

		for (auto& [window, tracked] : m_windows)
		{
			if (tracked.written)
				continue;

			if (!tracked.resolved
				&& now - tracked.seen < (uint64_t)m_limits.resolve.count())
				Resolve(window, tracked);

			if (now - tracked.seen >= (uint64_t)m_limits.open.count())
			{
				Resolve(window, tracked);
				Write(tracked, open_state);
			};
		};

		Arm();
	};

	void Process::ConsoleRecord::Arm()
	{
		const uint64_t now = GetTickCount64();
		uint64_t delay = UINT64_MAX;

		for (const auto& [window, tracked] : m_windows)
		{
			if (tracked.written)
				continue;

			const uint64_t age = now - tracked.seen;
			const uint64_t open = (uint64_t)m_limits.open.count();
			const uint64_t resolve = (uint64_t)m_limits.resolve.count();
			uint64_t next = open > age ? open - age : 0;

			if (!tracked.resolved
				&& age < resolve)
				next = std::min<uint64_t>(next, (uint64_t)m_limits.retry.count());

			delay = std::min(delay, next);
		};

		if (delay == UINT64_MAX)
		{
			if (m_timer != no_timer)
				KillTimer(nullptr, m_timer);

			m_timer = no_timer;

			return;
		};

		m_timer = SetTimer(nullptr, m_timer, (UINT)std::max<uint64_t>(delay, shortest_delay_ms), nullptr);
	};

	void __stdcall Process::ConsoleRecord::OnEvent(
		void*,
		unsigned long event,
		void* window,
		long object,
		long child,
		unsigned long,
		unsigned long)
	{
		if (t_recording == nullptr || object != OBJID_WINDOW || child != CHILDID_SELF)
			return;

		if (event == EVENT_OBJECT_CREATE)
			t_recording->Begin(window);
		else if (event == EVENT_OBJECT_SHOW)
			t_recording->Shown(window);
		else if (event == EVENT_OBJECT_HIDE)
			t_recording->Hidden(window);
		else if (event == EVENT_OBJECT_DESTROY)
			t_recording->Destroyed(window);
	};
};
