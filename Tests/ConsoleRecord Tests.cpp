#include "doctest.h"

#include "ConsoleRecord.h"
#include "LoomProcess.h"
#include "Testing/Load.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <objbase.h>

using Loom::Testing::load_slack;

extern std::filesystem::path test_executable;

#pragma region Fake Windows

namespace
{
	constexpr const wchar_t* other_class = L"CorrinOtherWindowClass";
	constexpr const wchar_t* console_class = L"ConsoleWindowClass";
	constexpr const wchar_t* terminal_class = L"CASCADIA_HOSTING_WINDOW_CLASS";
	constexpr int window_size = 100;
	constexpr int helper_failed = 2;
	constexpr auto helper_step = std::chrono::milliseconds(10);
	constexpr int first_class_argument = 3;
	constexpr int shown_argument = 4;
	constexpr int client_argument = 5;
	constexpr int life_argument = 6;
	constexpr int helper_arguments = 7;

	const wchar_t* ClassNamed(std::string_view kind)
	{
		if (kind == "console")
			return console_class;

		return kind == "terminal" ? terminal_class : other_class;
	};

	void PumpUntil(std::chrono::milliseconds life)
	{
		const auto end = std::chrono::steady_clock::now() + life;
		MSG message;

		while (life.count() == 0 || std::chrono::steady_clock::now() < end)
		{
			while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
			{
				TranslateMessage(&message);
				DispatchMessageW(&message);
			};

			std::this_thread::sleep_for(helper_step);
		};
	};
};

// Makes one window of the class named, shown or not, holding a handle to a client process when one is named, and
// destroys it after the life in milliseconds, or stays until it is ended when the life is 0.
int FakeRecordedWindows(int count, char** arguments)
{
	if (count < helper_arguments || std::string_view(arguments[2]) != "record-window")
		return helper_failed;

	const wchar_t* named = ClassNamed(arguments[first_class_argument]);
	const HINSTANCE instance = GetModuleHandleW(nullptr);
	const DWORD client = static_cast<DWORD>(std::atoi(arguments[client_argument]));
	const HANDLE held = client != 0 ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, client) : nullptr;

	if (client != 0 && !held)
		return helper_failed;

	WNDCLASSW description{ };
	description.lpfnWndProc = DefWindowProcW;
	description.hInstance = instance;
	description.lpszClassName = named;
	RegisterClassW(&description);

	const HWND window = CreateWindowExW(0, named, L"recorded", WS_OVERLAPPEDWINDOW, 0, 0, window_size, window_size, nullptr, nullptr, instance, nullptr);

	if (!window)
		return helper_failed;

	if (std::string_view(arguments[shown_argument]) == "1")
		ShowWindow(window, SW_SHOWNOACTIVATE);

	PumpUntil(std::chrono::milliseconds(std::atoi(arguments[life_argument])));
	DestroyWindow(window);

	if (held)
		CloseHandle(held);

	return 0;
};

#pragma endregion

#pragma region Helpers

namespace
{
	constexpr auto wait_limit = std::chrono::seconds(10) * load_slack;
	constexpr auto wait_step = std::chrono::milliseconds(10);
	constexpr DWORD all_access = GENERIC_ALL;
	constexpr int short_life_ms = 600;
	constexpr int client_outlived_ms = 2500;
	constexpr auto open_limit = std::chrono::milliseconds(300);
	constexpr uintmax_t small_cap = 100;
	constexpr const char* stamp_pattern = R"(^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3} \| )";
	constexpr wchar_t brief_client[] = L"cmd.exe /c ping -n 2 127.0.0.1 >nul";

	std::wstring UniqueName()
	{
		GUID guid{ };
		CoCreateGuid(&guid);

		wchar_t text[64]{ };
		StringFromGUID2(guid, text, static_cast<int>(std::size(text)));

		return std::wstring(L"CorrinConsoleRecordTest") + text;
	};

	bool Eventually(const std::function<bool()>& done)
	{
		const auto deadline = std::chrono::steady_clock::now() + wait_limit;

		while (std::chrono::steady_clock::now() < deadline)
		{
			if (done())
				return true;

			std::this_thread::sleep_for(wait_step);
		};

		return false;
	};

	std::string Read(const std::filesystem::path& file)
	{
		std::ifstream in(file, std::ios::binary);
		std::ostringstream text;
		text << in.rdbuf();

		return text.str();
	};

	size_t Lines(const std::string& text)
	{
		return static_cast<size_t>(std::count(text.begin(), text.end(), '\n'));
	};

	bool DropTokenMarker(HANDLE process)
	{
		HANDLE token = nullptr;
		TOKEN_DEFAULT_DACL none{ };

		if (!OpenProcessToken(process, TOKEN_ADJUST_DEFAULT, &token))
			return false;

		const bool dropped = SetTokenInformation(token, TokenDefaultDacl, &none, sizeof(none)) != FALSE;
		CloseHandle(token);

		return dropped;
	};

	struct Scene final
	{
		Scene()
		{
			name = UniqueName();
			desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, all_access, nullptr);
			job = CreateJobObjectW(nullptr, nullptr);
			folder = std::filesystem::temp_directory_path() / name;
			log = folder / "console-windows.log";
			std::filesystem::create_directories(folder);
		};

		~Scene()
		{
			if (job)
			{
				TerminateJobObject(job, 1);
				CloseHandle(job);
			};

			if (desktop)
				CloseDesktop(desktop);

			std::error_code error;
			std::filesystem::remove_all(folder, error);
		};

		Scene(const Scene&) = delete;
		Scene& operator=(const Scene&) = delete;

		bool Ready() const
		{
			return desktop && job;
		};

		DWORD Launch(
			const std::wstring& line,
			DWORD flags = DETACHED_PROCESS,
			const Loom::Process::Marker* environmentLaunch = nullptr) const
		{
			std::wstring environment = environmentLaunch ? Loom::Process::EnvironmentWith(*environmentLaunch) : std::wstring();
			std::wstring command = line;
			std::wstring desktopName = name;

			STARTUPINFOW startup{ };
			startup.cb = sizeof(startup);
			startup.lpDesktop = desktopName.data();

			PROCESS_INFORMATION information{ };

			if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, flags | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, environmentLaunch ? environment.data() : nullptr, nullptr, &startup, &information))
				return 0;

			const bool ok = AssignProcessToJobObject(job, information.hProcess) != FALSE
				&& (!environmentLaunch || DropTokenMarker(information.hProcess));

			if (ok)
				ResumeThread(information.hThread);
			else
				TerminateProcess(information.hProcess, 1);

			CloseHandle(information.hThread);
			CloseHandle(information.hProcess);

			return ok ? information.dwProcessId : 0;
		};

		DWORD Window(
			const char* kind,
			bool shown,
			DWORD client,
			int life,
			const Loom::Process::Marker* environmentLaunch = nullptr) const
		{
			return Launch(L"\"" + test_executable.wstring() + L"\" --fake-console record-window " + std::wstring(kind, kind + std::strlen(kind))
				+ (shown ? L" 1 " : L" 0 ") + std::to_wstring(client) + L" " + std::to_wstring(life), DETACHED_PROCESS, environmentLaunch);
		};

		std::string Logged() const
		{
			std::filesystem::path rolled = log;
			rolled += ".old";

			return Read(rolled) + Read(log);
		};

		bool Logs(const std::string& text) const
		{
			return Logged().find(text) != std::string::npos;
		};

		HWND Find(const wchar_t* named) const
		{
			struct State final
			{
				const wchar_t* named;
				HWND found;
			} state{ named, nullptr };

			EnumDesktopWindows(desktop, [](HWND window, LPARAM parameter) -> BOOL
			{
				State& state = *reinterpret_cast<State*>(parameter);
				wchar_t name[64]{ };

				if (GetClassNameW(window, name, static_cast<int>(std::size(name))) > 0 && std::wstring_view(name) == state.named)
					state.found = window;

				return TRUE;
			}, reinterpret_cast<LPARAM>(&state));

			return state.found;
		};

		std::wstring name;
		std::filesystem::path folder;
		std::filesystem::path log;
		HDESK desktop = nullptr;
		HANDLE job = nullptr;
	};

	std::string OwnerText(DWORD process)
	{
		return "owner " + test_executable.filename().string() + ":" + std::to_string(process);
	};

	bool Gone(DWORD process)
	{
		const HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, process);

		if (!handle)
			return true;

		const bool ended = WaitForSingleObject(handle, 0) == WAIT_OBJECT_0;
		CloseHandle(handle);

		return ended;
	};
};

#pragma endregion

TEST_CASE("A ConsoleRecord writes a shown window with its process, command line and parent chain")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleRecord record(scene.log, scene.desktop);
	const DWORD helper = scene.Window("console", true, 0, short_life_ms);
	REQUIRE(helper);
	REQUIRE(Eventually([&scene]() { return Lines(scene.Logged()) > 0; }));

	const std::string line = scene.Logged();
	INFO(line);

	CHECK(std::regex_search(line, std::regex(stamp_pattern)));
	CHECK(line.find("ConsoleWindowClass") != std::string::npos);
	CHECK(line.find("visible for ") != std::string::npos);
	CHECK(line.find("never visible") == std::string::npos);
	CHECK(line.find(OwnerText(helper)) != std::string::npos);
	CHECK(line.find("--fake-console record-window console 1") != std::string::npos);
	CHECK(line.find("parents " + test_executable.filename().string() + ":" + std::to_string(GetCurrentProcessId())) != std::string::npos);
	CHECK(line.find("no client found") != std::string::npos);
};

TEST_CASE("A ConsoleRecord names the launch of a process whose token lost the marker")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::Marker launch = Loom::Process::NewMarker(Loom::Process::contained_kind);
	const Loom::Process::ConsoleRecord record(scene.log, scene.desktop);
	REQUIRE(scene.Window("console", true, 0, short_life_ms, &launch));
	REQUIRE(Eventually([&scene]() { return Lines(scene.Logged()) > 0; }));

	INFO(scene.Logged());
	CHECK(scene.Logs(Loom::Process::MarkerText(launch)));
};

TEST_CASE("A ConsoleRecord keeps the client of a window after the client has ended")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleRecord record(scene.log, scene.desktop);
	const DWORD client = scene.Launch(brief_client, CREATE_NO_WINDOW);
	REQUIRE(client);
	REQUIRE(scene.Window("terminal", true, client, client_outlived_ms));
	REQUIRE(Eventually([&scene]() { return scene.Logs("CASCADIA_HOSTING_WINDOW_CLASS"); }));

	const std::string line = scene.Logged();
	INFO(line);

	REQUIRE(Eventually([client]() { return Gone(client); }));
	CHECK(line.find("CASCADIA_HOSTING_WINDOW_CLASS") != std::string::npos);
	CHECK(line.find("client cmd.exe:" + std::to_string(client)) != std::string::npos);
	CHECK(line.find("ping -n 2 127.0.0.1") != std::string::npos);
	CHECK(line.find("parents " + test_executable.filename().string() + ":" + std::to_string(GetCurrentProcessId())) != std::string::npos);
	CHECK(line.find("no client found") == std::string::npos);
};

TEST_CASE("A ConsoleRecord writes a window that was never shown as not visible")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleRecord record(scene.log, scene.desktop);
	const DWORD helper = scene.Window("terminal", false, 0, short_life_ms);
	REQUIRE(helper);
	REQUIRE(Eventually([&scene]() { return Lines(scene.Logged()) > 0; }));

	const std::string line = scene.Logged();
	INFO(line);

	CHECK(line.find("never visible") != std::string::npos);
	CHECK(line.find("visible for") == std::string::npos);
	CHECK(line.find(OwnerText(helper)) != std::string::npos);
};

TEST_CASE("A ConsoleRecord writes a window again when it is shown after its line said never visible")
{
	Scene scene;
	REQUIRE(scene.Ready());

	Loom::Process::ConsoleRecord::Limits limits;
	limits.open = open_limit;

	const Loom::Process::ConsoleRecord record(scene.log, scene.desktop, limits);
	REQUIRE(scene.Window("console", false, 0, 0));
	REQUIRE(Eventually([&scene]() { return scene.Logs("never visible"); }));

	const HWND window = scene.Find(console_class);
	REQUIRE(window);

	std::thread([&scene, window]()
	{
		if (SetThreadDesktop(scene.desktop))
			ShowWindowAsync(window, SW_SHOWNOACTIVATE);
	}).join();

	INFO(scene.Logged());
	CHECK(Eventually([&scene]() { return scene.Logs("visible for "); }));
	CHECK(Lines(scene.Logged()) == 2);
};

TEST_CASE("A ConsoleRecord leaves the window and its process as they were")
{
	Scene scene;
	REQUIRE(scene.Ready());

	Loom::Process::ConsoleRecord::Limits limits;
	limits.open = open_limit;

	const Loom::Process::ConsoleRecord record(scene.log, scene.desktop, limits);
	const DWORD helper = scene.Window("console", true, 0, 0);
	REQUIRE(helper);
	REQUIRE(Eventually([&scene]() { return scene.Find(console_class) != nullptr && IsWindowVisible(scene.Find(console_class)); }));

	const HWND window = scene.Find(console_class);
	RECT before{ };
	GetWindowRect(window, &before);
	const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
	const LONG_PTR extended = GetWindowLongPtrW(window, GWL_EXSTYLE);

	REQUIRE(Eventually([&scene]() { return scene.Logs("still open"); }));

	RECT after{ };
	GetWindowRect(window, &after);

	CHECK(IsWindow(window));
	CHECK(IsWindowVisible(window));
	CHECK(EqualRect(&before, &after));
	CHECK(GetWindowLongPtrW(window, GWL_STYLE) == style);
	CHECK(GetWindowLongPtrW(window, GWL_EXSTYLE) == extended);
	CHECK_FALSE(Gone(helper));
};

TEST_CASE("A ConsoleRecord rolls its file to the old one at the cap and replaces the last old one")
{
	Scene scene;
	REQUIRE(scene.Ready());

	Loom::Process::ConsoleRecord::Limits limits;
	limits.cap = small_cap;

	const Loom::Process::ConsoleRecord record(scene.log, scene.desktop, limits);
	std::vector<DWORD> helpers;

	for (int each = 0; each < 3; each++)
	{
		helpers.push_back(scene.Window("console", true, 0, short_life_ms));
		REQUIRE(helpers.back());
		REQUIRE(Eventually([&scene, &helpers]() { return scene.Logs(OwnerText(helpers.back())); }));
	};

	std::filesystem::path rolled = scene.log;
	rolled += ".old";
	const std::string current = Read(scene.log);
	const std::string old = Read(rolled);

	CHECK(Lines(current) == 1);
	CHECK(Lines(old) == 1);
	CHECK(current.find(OwnerText(helpers[2])) != std::string::npos);
	CHECK(old.find(OwnerText(helpers[1])) != std::string::npos);
	CHECK(old.find(OwnerText(helpers[0])) == std::string::npos);
};

TEST_CASE("A ConsoleRecord ignores windows of other classes")
{
	Scene scene;
	REQUIRE(scene.Ready());

	const Loom::Process::ConsoleRecord record(scene.log, scene.desktop);
	REQUIRE(scene.Window("other", true, 0, short_life_ms));

	const DWORD sentinel = scene.Window("console", true, 0, short_life_ms);
	REQUIRE(sentinel);
	REQUIRE(Eventually([&scene, sentinel]() { return scene.Logs(OwnerText(sentinel)); }));

	const std::string logged = scene.Logged();

	CHECK(Lines(logged) == 1);
	CHECK(logged.find("CorrinOtherWindowClass") == std::string::npos);
};
