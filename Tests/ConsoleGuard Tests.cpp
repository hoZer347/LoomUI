#include "doctest.h"

#include "ConsoleGuard.h"
#include "LoomProcess.h"
#include "Testing/Load.h"
#include "Tests/Helpers/WmiLaunch.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <regex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <objbase.h>
#include <TlHelp32.h>

using Loom::Testing::load_slack;

extern std::filesystem::path test_executable;

int FakeRecordedWindows(int count, char** arguments);

#pragma region Fake Terminal Windows

namespace
{
	constexpr const wchar_t* console_class = L"ConsoleWindowClass";
	constexpr const wchar_t* pseudo_class = L"PseudoConsoleWindow";
	constexpr const wchar_t* terminal_class = L"CASCADIA_HOSTING_WINDOW_CLASS";
	constexpr size_t class_capacity = 64;
	constexpr auto wait_limit = std::chrono::seconds(10) * load_slack;
	constexpr auto wait_step = std::chrono::milliseconds(5);
	constexpr auto helper_step = std::chrono::milliseconds(10);
	constexpr auto show_delay = std::chrono::milliseconds(50);
	constexpr const wchar_t* shown_property = L"Shown";
	constexpr int helper_failed = 2;
	constexpr int helper_not_owned = 3;
	constexpr int window_size = 100;

	struct Windows final
	{
		HWND found = nullptr;
		size_t count = 0;
		const wchar_t* named = nullptr;
	};

	bool HasClass(HWND window, const wchar_t* expected)
	{
		wchar_t name[class_capacity]{ };

		return GetClassNameW(window, name, static_cast<int>(class_capacity)) > 0 && std::wstring_view(name) == expected;
	};

	Windows Find(const wchar_t* named)
	{
		Windows windows;
		windows.named = named;

		EnumWindows([](HWND window, LPARAM parameter) -> BOOL
		{
			Windows& windows = *reinterpret_cast<Windows*>(parameter);

			if (HasClass(window, windows.named))
			{
				windows.found = window;
				windows.count++;
			};

			return TRUE;
		}, reinterpret_cast<LPARAM>(&windows));

		return windows;
	};

	HWND Make(const wchar_t* named, DWORD style)
	{
		const HINSTANCE instance = GetModuleHandleW(nullptr);

		WNDCLASSW description{ };
		description.lpfnWndProc = DefWindowProcW;
		description.hInstance = instance;
		description.lpszClassName = named;
		RegisterClassW(&description);

		return CreateWindowExW(0, named, L"", style, 0, 0, window_size, window_size, nullptr, nullptr, instance, nullptr);
	};

	void Pump()
	{
		MSG message;

		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		{
			TranslateMessage(&message);
			DispatchMessageW(&message);
		};
	};

	bool Wait(const std::function<bool()>& done)
	{
		const auto deadline = std::chrono::steady_clock::now() + wait_limit;

		while (std::chrono::steady_clock::now() < deadline)
		{
			Pump();

			if (done())
				return true;

			std::this_thread::sleep_for(helper_step);
		};

		return false;
	};

	// A real Terminal window also exists for a moment before it is shown.
	void ShowTerminal(HWND terminal)
	{
		const auto shown = std::chrono::steady_clock::now() + show_delay;

		Wait([shown]() { return std::chrono::steady_clock::now() >= shown; });
		ShowWindow(terminal, SW_SHOWNOACTIVATE);
		SetPropW(terminal, shown_property, terminal);
	};

	void Linger()
	{
		MSG message;

		while (GetMessageW(&message, nullptr, 0, 0) > 0)
		{
			TranslateMessage(&message);
			DispatchMessageW(&message);
		};
	};
};

int FakeConsoleWindows(int count, char** arguments)
{
	const std::string_view kind = count > 2 ? arguments[2] : "";

	if (kind == "terminal" && count > 3)
	{
		const size_t pseudos = static_cast<size_t>(std::atoi(arguments[3]));
		const HWND terminal = Make(terminal_class, WS_OVERLAPPEDWINDOW);

		if (!terminal)
			return helper_failed;

		const auto owned = [terminal, pseudos]()
		{
			size_t each = 0;

			for (HWND window = nullptr; (window = FindWindowExW(nullptr, window, pseudo_class, nullptr)) != nullptr; )
				if (GetWindow(window, GW_OWNER) == terminal)
					each++;

			return each >= pseudos;
		};

		if (!Wait(owned))
			return helper_failed;

		ShowTerminal(terminal);
		Linger();

		return 0;
	};

	if (kind == "idle")
	{
		Linger();

		return 0;
	};

	if (kind == "terminal-now")
	{
		const HWND terminal = Make(terminal_class, WS_OVERLAPPEDWINDOW);

		if (!terminal)
			return helper_failed;

		ShowTerminal(terminal);
		Linger();

		return 0;
	};

	if (kind == "terminal-holding" && count > 3)
	{
		const HANDLE client = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, static_cast<DWORD>(std::atoi(arguments[3])));

		if (!client)
			return helper_failed;

		const HWND terminal = Make(terminal_class, WS_OVERLAPPEDWINDOW);

		if (!terminal)
			return helper_failed;

		ShowTerminal(terminal);
		Linger();
		CloseHandle(client);

		return 0;
	};

	if (kind == "terminal-busy" && count > 3)
	{
		std::vector<HANDLE> events(static_cast<size_t>(std::atoi(arguments[3])));

		for (HANDLE& each : events)
			each = CreateEventW(nullptr, TRUE, FALSE, nullptr);

		const HWND terminal = Make(terminal_class, WS_OVERLAPPEDWINDOW);

		if (!terminal)
			return helper_failed;

		ShowTerminal(terminal);
		Linger();

		for (const HANDLE each : events)
			CloseHandle(each);

		return 0;
	};

	if (kind == "pseudo")
	{
		if (!Wait([]() { return Find(terminal_class).found != nullptr; }))
			return helper_failed;

		const HWND terminal = Find(terminal_class).found;
		const HWND pseudo = Make(pseudo_class, WS_POPUP);

		if (!pseudo)
			return helper_failed;

		SetWindowLongPtrW(pseudo, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(terminal));

		if (GetWindow(pseudo, GW_OWNER) != terminal)
			return helper_not_owned;

		ShowWindow(pseudo, SW_SHOWNOACTIVATE);
		Linger();

		return 0;
	};

	return FakeRecordedWindows(count, arguments);
};

#pragma endregion

#pragma region Helpers

namespace
{
	constexpr auto settle = std::chrono::milliseconds(500);
	constexpr auto repeats = 50;
	constexpr DWORD all_access = GENERIC_ALL;
	constexpr wchar_t stays_open[] = L"conhost.exe cmd.exe /c ping -n 20 127.0.0.1 >nul";
	constexpr size_t pseudo_windows = 2;
	constexpr auto hide_bound = std::chrono::milliseconds(1000 * load_slack);
	constexpr auto hold_time = std::chrono::milliseconds(3500);
	constexpr auto poll_step = std::chrono::milliseconds(10);
	constexpr DWORD no_demo = 0;
	constexpr std::string_view hid_console = "hid window of class ConsoleWindowClass";
	constexpr const char* stamp_pattern = R"(^\d\d:\d\d:\d\d\.\d{3} \S)";
	constexpr size_t stamp_length = 13;
	constexpr int terminal_handles = 4000;
	constexpr auto measure_time = std::chrono::seconds(2);
	constexpr double guard_cpu_limit = 0.05;
	constexpr double filetime_per_second = 1e7;

	double ProcessSeconds()
	{
		FILETIME created, exited, kernel, user;
		GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);

		const auto seconds = [](const FILETIME& time)
		{
			ULARGE_INTEGER value{ };
			value.LowPart = time.dwLowDateTime;
			value.HighPart = time.dwHighDateTime;

			return static_cast<double>(value.QuadPart) / filetime_per_second;
		};

		return seconds(kernel) + seconds(user);
	};

	struct Demo final
	{
		std::atomic<DWORD> process = no_demo;

		std::function<bool(unsigned long)> Shown()
		{
			return [this](unsigned long each) { return process.load() != no_demo && each == process.load(); };
		};
	};

	std::wstring Holding(DWORD client, bool handoff)
	{
		return L"terminal-holding " + std::to_wstring(client) + (handoff ? L" -Embedding" : L"");
	};

	std::wstring UniqueName()
	{
		GUID guid{ };
		CoCreateGuid(&guid);

		wchar_t text[64]{ };
		StringFromGUID2(guid, text, static_cast<int>(std::size(text)));

		return std::wstring(L"CorrinConsoleGuardTest") + text;
	};

	struct Scene final
	{
		Scene()
		{
			name = UniqueName();
			desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, all_access, nullptr);
			job = CreateJobObjectW(nullptr, nullptr);
			other = CreateJobObjectW(nullptr, nullptr);
		};

		~Scene()
		{
			for (const HANDLE each : { job, other })
				if (each)
				{
					TerminateJobObject(each, 1);
					CloseHandle(each);
				};

			if (desktop)
				CloseDesktop(desktop);
		};

		Scene(const Scene&) = delete;
		Scene& operator=(const Scene&) = delete;

		bool Ready() const
		{
			return desktop && job && other;
		};

		DWORD Launch(
			const std::wstring& line,
			DWORD flags,
			bool inJob,
			const Loom::Process::Marker* marker = nullptr) const
		{
			std::wstring command = line;
			std::wstring desktopName = name;

			STARTUPINFOW startup{ };
			startup.cb = sizeof(startup);
			startup.lpDesktop = desktopName.data();

			PROCESS_INFORMATION information{ };

			if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, flags | CREATE_SUSPENDED, nullptr, nullptr, &startup, &information))
				return 0;

			const bool ok = (marker == nullptr || Loom::Process::SetMarker(information.hProcess, *marker))
				&& AssignProcessToJobObject(inJob ? job : other, information.hProcess);

			if (ok)
				ResumeThread(information.hThread);
			else
				TerminateProcess(information.hProcess, 1);

			CloseHandle(information.hThread);
			CloseHandle(information.hProcess);

			return ok ? information.dwProcessId : 0;
		};

		DWORD LaunchHelper(const wchar_t* arguments, bool inJob) const
		{
			return Launch(L"\"" + test_executable.wstring() + L"\" --fake-console " + arguments, DETACHED_PROCESS, inJob);
		};

		std::vector<HWND> Windows(const wchar_t* only) const
		{
			struct State final
			{
				const wchar_t* only;
				std::vector<HWND> windows;
			} state{ only, { } };

			EnumDesktopWindows(desktop, [](HWND window, LPARAM parameter) -> BOOL
			{
				State& found = *reinterpret_cast<State*>(parameter);

				const bool wanted = found.only != nullptr
					? HasClass(window, found.only)
					: HasClass(window, console_class) || HasClass(window, pseudo_class) || HasClass(window, terminal_class);

				if (wanted)
					found.windows.push_back(window);

				return TRUE;
			}, reinterpret_cast<LPARAM>(&state));

			return state.windows;
		};

		HWND Terminal() const
		{
			const std::vector<HWND> windows = Windows(terminal_class);

			return windows.empty() ? nullptr : windows.front();
		};

		bool TerminalVisible() const
		{
			const HWND terminal = Terminal();

			return terminal && IsWindowVisible(terminal);
		};

		bool TerminalHidden() const
		{
			const HWND terminal = Terminal();

			return terminal && GetPropW(terminal, shown_property) && !IsWindowVisible(terminal);
		};

		bool InJob(HWND window) const
		{
			DWORD process = 0;
			GetWindowThreadProcessId(window, &process);

			const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);

			if (!handle)
				return false;

			BOOL in = FALSE;
			IsProcessInJob(handle, job, &in);
			CloseHandle(handle);

			return in != FALSE;
		};

		bool Has(bool inJob, bool visibleOnly) const
		{
			for (const HWND window : Windows(nullptr))
				if (InJob(window) == inJob && (IsWindowVisible(window) || !visibleOnly))
					return true;

			return false;
		};

		bool Owned(size_t pseudos) const
		{
			return Terminal() && Windows(pseudo_class).size() == pseudos;
		};

		std::wstring name;
		HDESK desktop = nullptr;
		HANDLE job = nullptr;
		HANDLE other = nullptr;
	};

	bool Observe(const Scene& scene, bool& seen, const std::function<bool()>& done)
	{
		const auto deadline = std::chrono::steady_clock::now() + wait_limit;

		while (std::chrono::steady_clock::now() < deadline)
		{
			seen = seen || scene.TerminalVisible();

			if (done())
				return true;

			std::this_thread::sleep_for(poll_step);
		};

		return false;
	};

	void Watch(const Scene& scene, bool& seen, std::chrono::milliseconds length)
	{
		const auto end = std::chrono::steady_clock::now() + length;

		while (std::chrono::steady_clock::now() < end)
		{
			seen = seen || scene.TerminalVisible();
			std::this_thread::sleep_for(poll_step);
		};
	};

	bool Eventually(const std::function<bool()>& done, std::chrono::milliseconds limit = wait_limit)
	{
		const auto deadline = std::chrono::steady_clock::now() + limit;

		while (std::chrono::steady_clock::now() < deadline)
		{
			if (done())
				return true;

			std::this_thread::sleep_for(wait_step);
		};

		return false;
	};

	// A console window exists for a moment before it is first shown, so one that is not visible may not have been hidden yet.
	class ConsoleHides final
	{
	public:
		ConsoleHides() = default;
		ConsoleHides(const ConsoleHides&) = delete;
		ConsoleHides& operator=(const ConsoleHides&) = delete;

		std::function<void(const std::string& line)> Log()
		{
			return [this](const std::string& line)
			{
				if (line.size() > stamp_length && std::string_view(line).substr(stamp_length).starts_with(hid_console))
					m_hid = true;
			};
		};

		bool Any() const
		{
			return m_hid;
		};

	private:
		std::atomic<bool> m_hid = false;
	};

	class GuardLines final
	{
	public:
		GuardLines() = default;
		GuardLines(const GuardLines&) = delete;
		GuardLines& operator=(const GuardLines&) = delete;

		std::function<void(const std::string& line)> Log()
		{
			return [this](const std::string& line)
			{
				const std::lock_guard lock(m_mutex);
				m_lines.push_back(line);
			};
		};

		std::vector<std::string> All() const
		{
			const std::lock_guard lock(m_mutex);

			return m_lines;
		};

	private:
		mutable std::mutex m_mutex;
		std::vector<std::string> m_lines;
	};
};

#pragma endregion

TEST_CASE("Without a guard a job process that opens a console shows a console window")
{
	Scene scene;
	REQUIRE(scene.Ready());
	REQUIRE(scene.Launch(stays_open, DETACHED_PROCESS, true));

	CHECK(Eventually([&scene]() { return scene.Has(true, true); }));
};

TEST_CASE("A ConsoleGuard hides the console window a job process opens")
{
	Scene scene;
	REQUIRE(scene.Ready());

	ConsoleHides hides;
	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop, { }, hides.Log());

	REQUIRE(scene.Launch(stays_open, DETACHED_PROCESS, true));
	REQUIRE(Eventually([&hides]() { return hides.Any(); }));
	CHECK(Eventually([&scene]() { return !scene.Has(true, true); }));

	std::this_thread::sleep_for(settle);

	CHECK_FALSE(scene.Has(true, true));
	CHECK(scene.Has(true, false));
};

TEST_CASE("Every line a ConsoleGuard logs starts with the time it was logged")
{
	Scene scene;
	REQUIRE(scene.Ready());

	ConsoleHides hides;
	GuardLines lines;
	const std::function<void(const std::string& line)> toHides = hides.Log();
	const std::function<void(const std::string& line)> toLines = lines.Log();
	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop, { }, [&toHides, &toLines](const std::string& line)
	{
		toHides(line);
		toLines(line);
	});

	REQUIRE(scene.Launch(stays_open, DETACHED_PROCESS, true));
	REQUIRE(Eventually([&hides]() { return hides.Any(); }));

	const std::regex stamped(stamp_pattern);
	const std::vector<std::string> logged = lines.All();
	REQUIRE_FALSE(logged.empty());

	for (const std::string& line : logged)
		CHECK_MESSAGE(std::regex_search(line, stamped), line);
};

TEST_CASE("A ConsoleGuard leaves the console window of a process outside the job visible")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);

	REQUIRE(scene.Launch(stays_open, DETACHED_PROCESS, false));
	REQUIRE(Eventually([&scene]() { return scene.Has(false, true); }));

	std::this_thread::sleep_for(settle);

	CHECK(scene.Has(false, true));
};

TEST_CASE("A ConsoleGuard is created and destroyed many times without hanging")
{
	Scene scene;
	REQUIRE(scene.Ready());

	for (int each = 0; each < repeats; each++)
		const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);

	CHECK(scene.Ready());
};

TEST_CASE("Without a guard a Terminal window of job processes is shown")
{
	Scene scene;
	REQUIRE(scene.Ready());
	REQUIRE(scene.LaunchHelper(L"terminal 2", true));
	REQUIRE(scene.LaunchHelper(L"pseudo", true));
	REQUIRE(scene.LaunchHelper(L"pseudo", true));
	REQUIRE(Eventually([&scene]() { return scene.Owned(pseudo_windows); }));

	CHECK(Eventually([&scene]() { return scene.TerminalVisible(); }));
};

TEST_CASE("A ConsoleGuard hides a Terminal window whose pseudo consoles are all in the job")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);

	REQUIRE(scene.LaunchHelper(L"terminal 2", true));
	REQUIRE(scene.LaunchHelper(L"pseudo", true));
	REQUIRE(scene.LaunchHelper(L"pseudo", true));
	REQUIRE(Eventually([&scene]() { return scene.Owned(pseudo_windows); }));
	REQUIRE(Eventually([&scene]() { return scene.TerminalHidden(); }, hide_bound));

	std::this_thread::sleep_for(settle);

	CHECK_FALSE(scene.TerminalVisible());
};

TEST_CASE("A ConsoleGuard shows a hidden Terminal window again once a pseudo console outside the job joins it")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);

	REQUIRE(scene.LaunchHelper(L"terminal 2", true));
	REQUIRE(scene.LaunchHelper(L"pseudo", true));
	REQUIRE(scene.LaunchHelper(L"pseudo", true));
	REQUIRE(Eventually([&scene]() { return scene.Owned(pseudo_windows); }));
	REQUIRE(Eventually([&scene]() { return scene.TerminalHidden(); }, hide_bound));

	std::this_thread::sleep_for(settle);
	REQUIRE_FALSE(scene.TerminalVisible());

	REQUIRE(scene.LaunchHelper(L"pseudo", false));
	REQUIRE(Eventually([&scene]() { return scene.Owned(pseudo_windows + 1); }));
	CHECK(Eventually([&scene]() { return scene.TerminalVisible(); }, hide_bound));

	std::this_thread::sleep_for(settle);
	CHECK(scene.TerminalVisible());
};

TEST_CASE("A ConsoleGuard leaves a Terminal window visible when a pseudo console is outside the job")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);

	REQUIRE(scene.LaunchHelper(L"terminal 2", true));
	REQUIRE(scene.LaunchHelper(L"pseudo", true));
	REQUIRE(scene.LaunchHelper(L"pseudo", false));
	REQUIRE(Eventually([&scene]() { return scene.Owned(pseudo_windows); }));
	REQUIRE(Eventually([&scene]() { return scene.TerminalVisible(); }));

	std::this_thread::sleep_for(settle);

	CHECK(scene.TerminalVisible());
};

TEST_CASE("A ConsoleGuard keeps a Terminal window outside the job hidden until its pseudo console in the job appears")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);

	bool seen = false;

	REQUIRE(scene.LaunchHelper(L"pseudo", true));
	REQUIRE(scene.LaunchHelper(L"terminal-now -Embedding", false));
	REQUIRE(Observe(scene, seen, [&scene]() { return scene.Owned(1); }));
	CHECK(Eventually([&scene]() { return scene.TerminalHidden(); }, hide_bound));

	seen = false;
	Watch(scene, seen, settle);

	CHECK_FALSE(seen);
};

TEST_CASE("A ConsoleGuard shows a held Terminal window when its pseudo console is outside the job")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);

	REQUIRE(scene.LaunchHelper(L"idle", true));
	REQUIRE(scene.LaunchHelper(L"pseudo", false));
	REQUIRE(scene.LaunchHelper(L"terminal-now -Embedding", false));
	REQUIRE(Eventually([&scene]() { return scene.Owned(1); }));

	std::this_thread::sleep_for(settle);

	REQUIRE(Eventually([&scene]() { return scene.TerminalVisible(); }));

	std::this_thread::sleep_for(settle);

	CHECK(scene.TerminalVisible());
};

TEST_CASE("A ConsoleGuard shows a held Terminal window again when no pseudo console appears")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);

	REQUIRE(scene.LaunchHelper(L"idle", true));
	REQUIRE(scene.LaunchHelper(L"terminal-now -Embedding", false));
	REQUIRE(Eventually([&scene]() { return scene.Terminal() != nullptr; }));

	std::this_thread::sleep_for(hold_time);

	REQUIRE(Eventually([&scene]() { return scene.TerminalVisible(); }));

	std::this_thread::sleep_for(settle);

	CHECK(scene.TerminalVisible());
};

TEST_CASE("A ConsoleGuard shows a Terminal window normally when no job process started recently")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);

	REQUIRE(scene.LaunchHelper(L"terminal-now -Embedding", false));
	REQUIRE(Eventually([&scene]() { return scene.TerminalVisible(); }));

	std::this_thread::sleep_for(settle);

	CHECK(scene.TerminalVisible());
};

TEST_CASE("A ConsoleGuard never holds a Terminal window that was not started for a handoff")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);

	REQUIRE(scene.LaunchHelper(L"idle", true));
	REQUIRE(scene.LaunchHelper(L"terminal-now", false));
	REQUIRE(Eventually([&scene]() { return scene.TerminalVisible(); }));

	bool hidden = false;
	const auto end = std::chrono::steady_clock::now() + hold_time;

	while (std::chrono::steady_clock::now() < end)
	{
		hidden = hidden || !scene.TerminalVisible();
		std::this_thread::sleep_for(poll_step);
	};

	CHECK_FALSE(hidden);
};

TEST_CASE("A ConsoleGuard keeps a handed off Terminal window hidden when its job console sits on another desktop")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);
	const DWORD client = scene.LaunchHelper(L"idle", true);
	bool seen = false;

	REQUIRE(client != no_demo);
	REQUIRE(scene.LaunchHelper(Holding(client, true).c_str(), false));
	REQUIRE(Observe(scene, seen, [&scene]() { return scene.Terminal() != nullptr; }));
	CHECK(Eventually([&scene]() { return scene.TerminalHidden(); }, hide_bound));

	seen = false;
	Watch(scene, seen, hold_time + settle);
	CHECK_FALSE(seen);
};

TEST_CASE("A ConsoleGuard hides a Terminal window of a running Terminal when it hosts a job console")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);
	const DWORD client = scene.LaunchHelper(L"idle", true);
	bool seen = false;

	REQUIRE(client != no_demo);
	REQUIRE(scene.LaunchHelper(Holding(client, false).c_str(), false));
	REQUIRE(Observe(scene, seen, [&scene]() { return scene.Terminal() != nullptr; }));
	CHECK(Eventually([&scene]() { return scene.TerminalHidden(); }, hide_bound));

	seen = false;
	Watch(scene, seen, hold_time + settle);
	CHECK_FALSE(seen);
};

TEST_CASE("A ConsoleGuard shows a held Terminal window when the console it hosts is outside the job")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);
	const DWORD client = scene.LaunchHelper(L"idle", false);

	REQUIRE(client != no_demo);
	REQUIRE(scene.LaunchHelper(L"idle", true));
	REQUIRE(scene.LaunchHelper(Holding(client, true).c_str(), false));
	REQUIRE(Eventually([&scene]() { return scene.Terminal() != nullptr; }));

	std::this_thread::sleep_for(hold_time);
	REQUIRE(Eventually([&scene]() { return scene.TerminalVisible(); }, hide_bound));

	std::this_thread::sleep_for(settle);
	CHECK(scene.TerminalVisible());
};

TEST_CASE("A ConsoleGuard shows a Terminal window hosting the demo's console")
{
	Scene scene;
	REQUIRE(scene.Ready());

	Demo demo;
	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop, demo.Shown());
	const DWORD client = scene.LaunchHelper(L"idle", true);

	REQUIRE(client != no_demo);
	demo.process = client;
	REQUIRE(scene.LaunchHelper(Holding(client, true).c_str(), false));
	REQUIRE(Eventually([&scene]() { return scene.TerminalVisible(); }));

	std::this_thread::sleep_for(hold_time);
	CHECK(scene.TerminalVisible());
};

TEST_CASE("A ConsoleGuard shows a hidden Terminal window once the console it hosts becomes the demo")
{
	Scene scene;
	REQUIRE(scene.Ready());

	Demo demo;
	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop, demo.Shown());
	const DWORD client = scene.LaunchHelper(L"idle", true);

	REQUIRE(client != no_demo);
	REQUIRE(scene.LaunchHelper(Holding(client, true).c_str(), false));
	REQUIRE(Eventually([&scene]() { return scene.Terminal() != nullptr; }));
	REQUIRE(Eventually([&scene]() { return scene.TerminalHidden(); }, hide_bound));

	std::this_thread::sleep_for(hold_time);
	REQUIRE_FALSE(scene.TerminalVisible());

	demo.process = client;
	CHECK(Eventually([&scene]() { return scene.TerminalVisible(); }, hide_bound));

	std::this_thread::sleep_for(settle);
	CHECK(scene.TerminalVisible());
};

TEST_CASE("A ConsoleGuard shows a job console window once it belongs to the demo")
{
	Scene scene;
	REQUIRE(scene.Ready());

	Demo demo;
	ConsoleHides hides;
	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop, demo.Shown(), hides.Log());

	const DWORD root = scene.Launch(stays_open, DETACHED_PROCESS, true);
	REQUIRE(root);
	REQUIRE(Eventually([&hides]() { return hides.Any(); }));
	REQUIRE(Eventually([&scene]() { return !scene.Has(true, true); }));

	demo.process = root;
	CHECK(Eventually([&scene]() { return scene.Has(true, true); }, hide_bound));

	std::this_thread::sleep_for(settle);
	CHECK(scene.Has(true, true));
};

TEST_CASE("A ConsoleGuard stays cheap while a Terminal process holding thousands of handles is on screen")
{
	Scene scene;
	REQUIRE(scene.Ready());
	REQUIRE(scene.LaunchHelper((L"terminal-busy " + std::to_wstring(terminal_handles)).c_str(), false));
	REQUIRE(Eventually([&scene]() { return scene.TerminalVisible(); }));

	const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);
	std::this_thread::sleep_for(settle);

	const double before = ProcessSeconds();
	std::this_thread::sleep_for(measure_time);
	const double share = (ProcessSeconds() - before) / std::chrono::duration<double>(measure_time).count();

	MESSAGE("guard CPU share of one core: ", share);
	CHECK(scene.TerminalVisible());
	CHECK(share < guard_cpu_limit);
};

#pragma region Escaped Processes

namespace
{
	constexpr wchar_t escapes_quietly[] = L"cmd.exe /c ping -n 300 127.0.0.1 >nul";
	constexpr wchar_t power_shell[] = LR"(WindowsPowerShell\v1.0\powershell.exe)";
	constexpr char brokered_escape_command[] = "ping.exe -n 300 127.0.0.1";
	constexpr wchar_t lingering_console_program[] = L"ping.exe -n 300 127.0.0.1";
	constexpr wchar_t console_host[] = L"conhost.exe";
	constexpr char agent_lingers[] = "Start-Sleep -Seconds 60";
	constexpr DWORD escapee_access = PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE;
	constexpr DWORD end_limit_ms = 10000 * load_slack;
	constexpr DWORD ended_code = 1;
	constexpr size_t line_capacity = 64;

	struct Agent final
	{
		Agent(const Scene& scene, const std::filesystem::path& executable, const std::vector<std::string>& arguments)
			: started(Loom::Process::Launch(executable, arguments, { }, launched, error, scene.name))
		{
		};

		~Agent()
		{
			if (launched.job != nullptr)
				TerminateJobObject(launched.job, ended_code);

			for (void* const handle : { launched.input, launched.output, launched.job, launched.process })
				if (handle != nullptr)
					CloseHandle(handle);
		};

		Agent(const Agent&) = delete;
		Agent& operator=(const Agent&) = delete;

		Loom::Process::Launched launched{ };
		std::string error;
		const bool started;
	};

	struct Escapee final
	{
		explicit Escapee(HANDLE opened)
			: process(opened)
		{
		};

		~Escapee()
		{
			if (process == nullptr)
				return;

			if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
				TerminateProcess(process, ended_code);

			CloseHandle(process);
		};

		Escapee(const Escapee&) = delete;
		Escapee& operator=(const Escapee&) = delete;

		bool InJob(HANDLE job) const
		{
			BOOL inside = FALSE;

			return IsProcessInJob(process, job, &inside) && inside;
		};

		bool Ends() const
		{
			return WaitForSingleObject(process, end_limit_ms) == WAIT_OBJECT_0;
		};

		const HANDLE process;
	};

	std::vector<BYTE> DefaultDacl(HANDLE process)
	{
		HANDLE token = nullptr;

		if (!OpenProcessToken(process, TOKEN_QUERY, &token))
			return { };

		DWORD size = 0;
		GetTokenInformation(token, TokenDefaultDacl, nullptr, 0, &size);

		std::vector<BYTE> information(size);
		const bool read = size > 0 && GetTokenInformation(token, TokenDefaultDacl, information.data(), size, &size);
		CloseHandle(token);

		if (!read)
			return { };

		const PACL acl = reinterpret_cast<const TOKEN_DEFAULT_DACL*>(information.data())->DefaultDacl;

		if (acl == nullptr)
			return { };

		const BYTE* const start = reinterpret_cast<const BYTE*>(acl);

		return std::vector<BYTE>(start, start + acl->AclSize);
	};

	HANDLE EscapeFrom(const Scene& scene, HANDLE agent, const wchar_t* line, DWORD flags)
	{
		std::vector<BYTE> dacl = DefaultDacl(agent);

		if (dacl.empty())
			return nullptr;

		TOKEN_DEFAULT_DACL inheritedDacl{ reinterpret_cast<PACL>(dacl.data()) };
		std::wstring command = line;
		std::wstring desktopName = scene.name;

		STARTUPINFOW startup{ };
		startup.cb = sizeof(startup);
		startup.lpDesktop = desktopName.data();

		PROCESS_INFORMATION information{ };

		if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, flags | CREATE_SUSPENDED, nullptr, nullptr, &startup, &information))
			return nullptr;

		HANDLE token = nullptr;
		const bool inherited = OpenProcessToken(information.hProcess, TOKEN_ADJUST_DEFAULT, &token)
			&& SetTokenInformation(token, TokenDefaultDacl, &inheritedDacl, sizeof(inheritedDacl));

		if (token)
			CloseHandle(token);

		if (inherited)
			ResumeThread(information.hThread);
		else
			TerminateProcess(information.hProcess, ended_code);

		CloseHandle(information.hThread);

		if (inherited)
			return information.hProcess;

		CloseHandle(information.hProcess);

		return nullptr;
	};

	// Starts it as Git Bash does: its token has lost the launch's marker, and only its environment still names the launch.
	HANDLE EscapeStripped(
		const Scene& scene,
		const Loom::Process::Marker& marker,
		const wchar_t* line,
		const DWORD flags)
	{
		std::wstring environment = Loom::Process::EnvironmentWith(marker);
		std::wstring command = line;
		std::wstring desktopName = scene.name;

		STARTUPINFOW startup{ };
		startup.cb = sizeof(startup);
		startup.lpDesktop = desktopName.data();

		PROCESS_INFORMATION information{ };

		if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, flags | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, environment.data(), nullptr, &startup, &information))
			return nullptr;

		TOKEN_DEFAULT_DACL none{ };
		HANDLE token = nullptr;
		const bool stripped = OpenProcessToken(information.hProcess, TOKEN_ADJUST_DEFAULT, &token)
			&& SetTokenInformation(token, TokenDefaultDacl, &none, sizeof(none));

		if (token != nullptr)
			CloseHandle(token);

		if (stripped)
			ResumeThread(information.hThread);
		else
			TerminateProcess(information.hProcess, ended_code);

		CloseHandle(information.hThread);

		if (stripped)
			return information.hProcess;

		CloseHandle(information.hProcess);

		return nullptr;
	};

	bool ConsoleVisible(const Scene& scene)
	{
		for (const HWND window : scene.Windows(console_class))
			if (IsWindowVisible(window))
				return true;

		return false;
	};

	std::string FirstLine(void* output)
	{
		std::string line;
		char each = 0;
		size_t read = 0;

		while (line.size() < line_capacity && Loom::Process::ReadPipe(output, &each, 1, read) && read == 1 && each != '\n')
			if (each != '\r')
				line += each;

		return line;
	};

	std::filesystem::path PowerShell()
	{
		wchar_t system[MAX_PATH]{ };
		GetSystemDirectoryW(system, MAX_PATH);

		return std::filesystem::path(system) / power_shell;
	};

	bool Born(HANDLE process, FILETIME& born)
	{
		FILETIME ended{ };
		FILETIME kernel{ };
		FILETIME user{ };

		return GetProcessTimes(process, &born, &ended, &kernel, &user);
	};

	bool BornSince(DWORD id, const FILETIME& since)
	{
		const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);

		if (process == nullptr)
			return false;

		FILETIME born{ };
		const bool bornSince = Born(process, born) && CompareFileTime(&born, &since) >= 0;
		CloseHandle(process);

		return bornSince;
	};

	// A console program that has a console, shown or not, has a console host child; a detached one has none.
	bool HasConsoleHost(HANDLE process)
	{
		FILETIME born{ };

		if (!Born(process, born))
			return false;

		const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);

		if (snapshot == INVALID_HANDLE_VALUE)
			return false;

		const DWORD id = GetProcessId(process);
		PROCESSENTRY32W entry{ };
		entry.dwSize = sizeof(entry);
		bool found = false;

		for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry))
			found = entry.th32ParentProcessID == id
				&& _wcsicmp(entry.szExeFile, console_host) == 0
				&& BornSince(entry.th32ProcessID, born);

		CloseHandle(snapshot);

		return found;
	};
};

TEST_CASE("The default DACL an escapee inherits is a whole ACL of its own, the same as the token's")
{
	const std::vector<BYTE> dacl = DefaultDacl(GetCurrentProcess());
	REQUIRE_FALSE(dacl.empty());

	const PACL copied = reinterpret_cast<PACL>(const_cast<BYTE*>(dacl.data()));
	CHECK(IsValidAcl(copied));
	CHECK(copied->AclSize == dacl.size());

	HANDLE token = nullptr;
	REQUIRE(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token));

	DWORD size = 0;
	GetTokenInformation(token, TokenDefaultDacl, nullptr, 0, &size);
	std::vector<BYTE> information(size);
	const bool read = GetTokenInformation(token, TokenDefaultDacl, information.data(), size, &size);
	CloseHandle(token);
	REQUIRE(read);

	const PACL original = reinterpret_cast<const TOKEN_DEFAULT_DACL*>(information.data())->DefaultDacl;
	REQUIRE(original != nullptr);
	REQUIRE(original->AclSize == dacl.size());
	CHECK(std::memcmp(original, dacl.data(), dacl.size()) == 0);
};

TEST_CASE("A ConsoleGuard hides the console window of a process an agent started outside its job")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Agent agent(scene, test_executable, { "--fake-console", "idle" });
	REQUIRE_MESSAGE(agent.started, agent.error);

	ConsoleHides hides;
	const Loom::Process::ConsoleGuard guard(agent.launched.job, scene.desktop, { }, hides.Log(), agent.launched.marker);
	const Escapee escapee(EscapeFrom(scene, agent.launched.process, stays_open, DETACHED_PROCESS));
	REQUIRE(escapee.process);
	REQUIRE(Eventually([&hides]() { return hides.Any(); }));
	CHECK(Eventually([&scene]() { return !ConsoleVisible(scene); }));

	std::this_thread::sleep_for(settle);
	CHECK_FALSE(ConsoleVisible(scene));
};

TEST_CASE("A ConsoleGuard hides the console window of an escaped process that only its environment ties to the agent")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Agent agent(scene, test_executable, { "--fake-console", "idle" });
	REQUIRE_MESSAGE(agent.started, agent.error);

	ConsoleHides hides;
	const Loom::Process::ConsoleGuard guard(agent.launched.job, scene.desktop, { }, hides.Log(), agent.launched.marker);
	const Escapee escapee(EscapeStripped(scene, agent.launched.marker, stays_open, DETACHED_PROCESS));
	REQUIRE(escapee.process);
	REQUIRE_FALSE(Loom::Process::MarkerOfProcess(escapee.process).has_value());
	REQUIRE(Eventually([&hides]() { return hides.Any(); }));
	CHECK(Eventually([&scene]() { return !ConsoleVisible(scene); }));

	std::this_thread::sleep_for(settle);
	CHECK_FALSE(ConsoleVisible(scene));
};

TEST_CASE("A ConsoleGuard leaves the console window of a process started outside the job by someone else visible")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Agent agent(scene, test_executable, { "--fake-console", "idle" });
	REQUIRE_MESSAGE(agent.started, agent.error);

	const Loom::Process::ConsoleGuard guard(agent.launched.job, scene.desktop, { }, { }, agent.launched.marker);
	const Escapee stranger(EscapeFrom(scene, GetCurrentProcess(), stays_open, DETACHED_PROCESS));
	REQUIRE(stranger.process);
	REQUIRE(Eventually([&scene]() { return ConsoleVisible(scene); }));

	std::this_thread::sleep_for(settle);
	CHECK(ConsoleVisible(scene));
	CHECK_FALSE(stranger.InJob(agent.launched.job));
};

TEST_CASE("A process an agent started outside its job ends when the agent's job ends")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Agent agent(scene, test_executable, { "--fake-console", "idle" });
	REQUIRE_MESSAGE(agent.started, agent.error);

	const Escapee escapee(EscapeFrom(scene, agent.launched.process, escapes_quietly, CREATE_NO_WINDOW));
	REQUIRE(escapee.process);

	{
		const Loom::Process::ConsoleGuard guard(agent.launched.job, scene.desktop, { }, { }, agent.launched.marker);

		CHECK(Eventually([&escapee, &agent]() { return escapee.InJob(agent.launched.job); }));
		TerminateJobObject(agent.launched.job, ended_code);
	}

	CHECK(escapee.Ends());
};

TEST_CASE("An escaped process that only its environment ties to the agent ends when the agent's job ends")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Agent agent(scene, test_executable, { "--fake-console", "idle" });
	REQUIRE_MESSAGE(agent.started, agent.error);

	const Escapee escapee(EscapeStripped(scene, agent.launched.marker, escapes_quietly, CREATE_NO_WINDOW));
	REQUIRE(escapee.process);

	{
		const Loom::Process::ConsoleGuard guard(agent.launched.job, scene.desktop, { }, { }, agent.launched.marker);

		CHECK(Eventually([&escapee, &agent]() { return escapee.InJob(agent.launched.job); }));
		TerminateJobObject(agent.launched.job, ended_code);
	}

	CHECK(escapee.Ends());
};

TEST_CASE("A process an agent started through WMI is taken into its job and ends with it")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Agent agent(scene, PowerShell(), { "-NoProfile", "-NonInteractive", "-Command", Loom::Testing::WmiStartScript(brokered_escape_command) + agent_lingers });
	REQUIRE_MESSAGE(agent.started, agent.error);

	const std::string line = FirstLine(agent.launched.output);
	const DWORD made = static_cast<DWORD>(std::strtoul(line.c_str(), nullptr, 10));
	REQUIRE(made != 0);

	const Escapee escapee(OpenProcess(escapee_access, FALSE, made));
	REQUIRE(escapee.process);

	{
		const Loom::Process::ConsoleGuard guard(agent.launched.job, scene.desktop, { }, { }, agent.launched.marker);

		CHECK(Eventually([&escapee, &agent]() { return escapee.InJob(agent.launched.job); }));
		TerminateJobObject(agent.launched.job, ended_code);
	}

	CHECK(escapee.Ends());
};

TEST_CASE("A console program the WMI test helpers start has no console")
{
	Scene scene;
	REQUIRE(scene.Ready());

	std::wstring windowlessLine = lingering_console_program;
	STARTUPINFOW startup{ };
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION information{ };
	REQUIRE(CreateProcessW(nullptr, windowlessLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &information));
	CloseHandle(information.hThread);

	const Escapee windowless(information.hProcess);
	CHECK(Eventually([&windowless]() { return HasConsoleHost(windowless.process); }));

	const Escapee direct(OpenProcess(escapee_access, FALSE, Loom::Testing::StartThroughWmi(lingering_console_program)));
	REQUIRE(direct.process);

	const Agent agent(scene, PowerShell(), { "-NoProfile", "-NonInteractive", "-Command", Loom::Testing::WmiStartScript(brokered_escape_command) + agent_lingers });
	REQUIRE_MESSAGE(agent.started, agent.error);

	const DWORD made = static_cast<DWORD>(std::strtoul(FirstLine(agent.launched.output).c_str(), nullptr, 10));
	REQUIRE(made != 0);

	const Escapee scripted(OpenProcess(escapee_access, FALSE, made));
	REQUIRE(scripted.process);

	std::this_thread::sleep_for(settle);

	CHECK_FALSE(HasConsoleHost(direct.process));
	CHECK_FALSE(HasConsoleHost(scripted.process));
};

TEST_CASE("A ConsoleGuard leaves alone the launch a member inherited its marker from outside the job")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Agent outsider(scene, test_executable, { "--fake-console", "idle" });
	REQUIRE_MESSAGE(outsider.started, outsider.error);

	REQUIRE(scene.Launch(L"\"" + test_executable.wstring() + L"\" --fake-console idle", DETACHED_PROCESS, true, &outsider.launched.marker));

	{
		const Loom::Process::ConsoleGuard guard(scene.job, scene.desktop);
		std::this_thread::sleep_for(settle);
	}

	BOOL inside = FALSE;
	CHECK(WaitForSingleObject(outsider.launched.process, 0) == WAIT_TIMEOUT);
	CHECK((IsProcessInJob(outsider.launched.process, scene.job, &inside) && !inside));
};

#pragma endregion
