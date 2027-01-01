#include "doctest.h"

#include "Testing/Load.h"

#include "ConsoleGuard.h"
#include "Files.h"
#include "LoomProcess.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <shellapi.h>

using Loom::Testing::load_slack;

using Loom::Process;

extern std::filesystem::path test_executable;

#pragma region Child

namespace
{
	constexpr auto child_hang = std::chrono::seconds(60);
	constexpr int child_failed = 2;
	constexpr int first_extra = 4;
	constexpr std::string_view to_output = "-";
	constexpr const wchar_t* console_command = L"conhost.exe cmd.exe /c ping -n 20 127.0.0.1 >nul";
	constexpr const wchar_t* hang_argument = L"--hang";
	constexpr const wchar_t* console_host_name = L"conhost.exe";

	void Tell(const std::string& target, const std::string& text)
	{
		if (target == to_output)
		{
			std::cout << text << std::endl;
			return;
		};

		Loom::Files::AppendWhole(target, text + "\n");
	};

	// A console member's host can join the job a moment after its member does, so counts leave it out.
	size_t Started(const std::vector<Process::Member>& members)
	{
		return (size_t)std::ranges::count_if(members, [](const Process::Member& member)
		{
			return _wcsicmp(member.name.c_str(), console_host_name) != 0;
		});
	};

	DWORD Start(std::wstring command, DWORD flags)
	{
		STARTUPINFOW startup{ };
		startup.cb = sizeof(startup);

		PROCESS_INFORMATION information{ };

		if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &startup, &information))
			return 0;

		CloseHandle(information.hThread);
		CloseHandle(information.hProcess);

		return information.dwProcessId;
	};

	std::wstring HangCommand()
	{
		std::wstring line;
		Process::AppendQuoted(line, test_executable.wstring());

		return line + L" " + hang_argument;
	};

	std::wstring ChainCommand(const std::vector<std::wstring>& targets)
	{
		if (targets.empty())
			return HangCommand();

		std::wstring line;
		Process::AppendQuoted(line, test_executable.wstring());
		line += L" --process-child chain";

		for (const std::wstring& target : targets)
		{
			line += L' ';
			Process::AppendQuoted(line, target);
		};

		return line;
	};
};

// --process-child <kind> <target> [extra...], telling what it found to the file target, or to its output for -.
int ProcessChild(int count, char** arguments)
{
	if (count < first_extra)
		return child_failed;

	const std::string_view kind = arguments[2];
	const std::string target = arguments[3];

	if (kind == "arguments")
	{
		for (int argument = first_extra; argument < count; argument++)
			Tell(target, arguments[argument]);

		return 0;
	};

	if (kind == "folder")
	{
		Tell(target, std::filesystem::current_path().string());
		return 0;
	};

	if (kind == "error" && count > first_extra)
	{
		std::cerr << arguments[first_extra] << std::endl;
		return 0;
	};

	if (kind == "variable" && count > first_extra)
	{
		const char* const value = std::getenv(arguments[first_extra]);

		Tell(target, value != nullptr ? value : "");
		std::this_thread::sleep_for(child_hang);
		return 0;
	};

	if (kind == "console")
	{
		const HWND window = GetConsoleWindow();

		Tell(target, window != nullptr && IsWindowVisible(window) ? "visible" : "hidden");
		return 0;
	};

	if (kind == "spawn")
	{
		Tell(target, std::to_string(Start(HangCommand(), CREATE_NO_WINDOW)));
		std::this_thread::sleep_for(child_hang);
		return 0;
	};

	if (kind == "chain")
	{
		std::vector<std::wstring> rest;

		for (int argument = first_extra; argument < count; argument++)
			rest.push_back(std::filesystem::path(arguments[argument]).wstring());

		Tell(target, std::to_string(Start(ChainCommand(rest), CREATE_NO_WINDOW)));
		std::this_thread::sleep_for(child_hang);
		return 0;
	};

	if (kind == "detach")
	{
		void* process = nullptr;
		std::string error;

		Tell(target, Process::StartDetached(test_executable, { hang_argument }, std::filesystem::current_path(), process, error) ? std::to_string(GetProcessId(process)) : "0");
		std::this_thread::sleep_for(child_hang);
		return 0;
	};

	if (kind == "conhost")
	{
		for (std::string line; std::getline(std::cin, line); )
			Tell(target, std::to_string(Start(console_command, DETACHED_PROCESS)));

		return 0;
	};

	return child_failed;
};

#pragma endregion

#pragma region Helpers

namespace
{
	constexpr auto wait_limit = std::chrono::seconds(10) * load_slack;
	constexpr auto wait_step = std::chrono::milliseconds(10);
	constexpr auto settle = std::chrono::milliseconds(500);
	constexpr DWORD wait_limit_ms = DWORD(std::chrono::duration_cast<std::chrono::milliseconds>(wait_limit).count());
	constexpr DWORD settle_ms = DWORD(settle.count());
	constexpr DWORD read_size = 4096;
	constexpr UINT ended_code = 1;
	constexpr size_t big_payload = 1024 * 1024;
	constexpr int launches = 8;
	constexpr size_t guarded_consoles = 2;
	constexpr int exit_code = 7;
	constexpr int64_t other_start = 1;
	constexpr size_t class_capacity = 64;
	constexpr size_t path_capacity = 1024;
	constexpr const wchar_t* console_class = L"ConsoleWindowClass";
	constexpr const wchar_t* launch_variable = L"LOOM_LAUNCH";
	constexpr const wchar_t* kept_variable = L"LOOM_TEST_KEPT";
	constexpr const wchar_t* kept_value = L"k\u00e9pt";

	std::vector<std::wstring> Entries(const std::wstring& block)
	{
		std::vector<std::wstring> entries;

		for (const wchar_t* entry = block.c_str(); *entry != L'\0'; entry += entries.back().size() + 1)
			entries.push_back(entry);

		return entries;
	};

	struct Variable final
	{
		Variable(
			const wchar_t* name,
			const wchar_t* value)
			: m_name(name)
		{
			wchar_t before[path_capacity]{ };
			const DWORD length = GetEnvironmentVariableW(name, before, DWORD(std::size(before)));

			if (length > 0 && length < std::size(before))
				m_before = before;

			SetEnvironmentVariableW(name, value);
		};

		~Variable()
		{
			SetEnvironmentVariableW(m_name, m_before.has_value() ? m_before->c_str() : nullptr);
		};

		Variable(const Variable&) = delete;
		Variable& operator=(const Variable&) = delete;

	private:
		const wchar_t* const m_name;
		std::optional<std::wstring> m_before;
	};

	std::atomic<int> made = 0;

	bool Eventually(const std::function<bool()>& done, std::chrono::milliseconds limit = wait_limit)
	{
		const auto deadline = std::chrono::steady_clock::now() + limit;

		while (std::chrono::steady_clock::now() < deadline)
		{
			if (done())
				return true;

			std::this_thread::sleep_for(wait_step);
		};

		return done();
	};

	std::string WithoutReturns(std::string text)
	{
		std::erase(text, '\r');

		return text;
	};

	std::vector<std::string> Lines(const std::string& text)
	{
		std::vector<std::string> lines;
		size_t start = 0;

		for (size_t end = text.find('\n'); end != std::string::npos; end = text.find('\n', start))
		{
			lines.push_back(text.substr(start, end - start));
			start = end + 1;
		};

		return lines;
	};

	DWORD IdIn(const std::string& line)
	{
		return DWORD(std::strtoul(line.c_str(), nullptr, 10));
	};

	struct Event final
	{
		~Event()
		{
			CloseHandle(handle);
		};

		void* const handle = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	};

	struct OwnPipe final
	{
		explicit OwnPipe(bool reads)
			: made(Process::CreateOwnPipe(own, child, reads))
		{
		};

		~OwnPipe()
		{
			for (void* const handle : { own, child })
				if (handle != nullptr)
					CloseHandle(handle);
		};

		OwnPipe(const OwnPipe&) = delete;
		OwnPipe& operator=(const OwnPipe&) = delete;

		void* own = nullptr;
		void* child = nullptr;
		bool made = false;
	};

	bool Inheritable(void* handle)
	{
		DWORD flags = 0;

		return GetHandleInformation(handle, &flags) && (flags & HANDLE_FLAG_INHERIT) != 0;
	};

	std::optional<std::string> Read(void* output, bool firstLine = false)
	{
		const Event stop;
		std::string text;
		std::atomic<bool> done = false;

		std::thread reader([output, firstLine, &text, &done, &stop]()
		{
			std::array<char, read_size> buffer{ };
			const size_t size = firstLine ? 1 : read_size;
			size_t read = 0;

			while (Process::ReadPipe(output, buffer.data(), size, read, stop.handle))
			{
				text.append(buffer.data(), read);

				if (firstLine && text.back() == '\n')
					break;
			};

			done = true;
		});

		Eventually([&done]() { return done.load(); });
		const bool ended = done;
		SetEvent(stop.handle);
		reader.join();

		text = WithoutReturns(text);

		if (firstLine && !text.ends_with('\n'))
			return std::nullopt;

		if (!ended)
			return std::nullopt;

		if (firstLine)
			text.pop_back();

		return text;
	};

	std::string ReadLine(void* output)
	{
		return Read(output, true).value_or("");
	};

	bool IsConsole(HWND window)
	{
		std::array<wchar_t, class_capacity> name{ };

		return GetClassNameW(window, name.data(), int(name.size())) > 0 && std::wstring_view(name.data()) == console_class;
	};

	std::wstring UniqueName()
	{
		return L"Loom Process Tests " + std::to_wstring(GetCurrentProcessId()) + L" " + std::to_wstring(made++);
	};

	std::string ThisDesktop()
	{
		std::array<wchar_t, class_capacity> name{ };
		DWORD length = 0;

		GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, name.data(), DWORD(sizeof(name)), &length);

		return std::filesystem::path(name.data()).string();
	};

	bool OwnJobsLetGo()
	{
		BOOL inside = FALSE;

		if (!IsProcessInJob(GetCurrentProcess(), nullptr, &inside) || !inside)
			return true;

		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{ };

		if (!QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation, &limits, sizeof(limits), nullptr))
			return false;

		return (limits.BasicLimitInformation.LimitFlags & (JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK)) != 0;
	};

	struct Child final
	{
		explicit Child(
			const std::vector<std::string>& arguments,
			const std::wstring& desktop = { },
			const std::filesystem::path& folder = { })
			: started(Process::Launch(test_executable, arguments, folder, launched, error, desktop))
		{
		};

		~Child()
		{
			if (launched.job != nullptr)
				TerminateJobObject(launched.job, ended_code);

			for (void* const handle : { launched.input, launched.output, launched.job, launched.process })
				if (handle != nullptr)
					CloseHandle(handle);
		};

		Child(const Child&) = delete;
		Child& operator=(const Child&) = delete;

		bool Ends() const
		{
			return WaitForSingleObject(launched.process, wait_limit_ms) == WAIT_OBJECT_0;
		};

		DWORD ExitCode() const
		{
			DWORD code = STILL_ACTIVE;

			if (Ends())
				GetExitCodeProcess(launched.process, &code);

			return code;
		};

		void Close(void*& handle)
		{
			CloseHandle(handle);
			handle = nullptr;
		};

		Process::Launched launched{ };
		std::string error{ };
		bool started = false;
	};

	struct Descendant final
	{
		Descendant(DWORD id, int64_t since)
			: handle(id == 0 ? nullptr : OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id))
		{
			if (handle == nullptr)
				return;

			std::array<wchar_t, path_capacity> image{ };
			DWORD length = DWORD(image.size());
			std::error_code ignored;

			ours = QueryFullProcessImageNameW(handle, 0, image.data(), &length)
				&& std::filesystem::equivalent(image.data(), test_executable, ignored)
				&& Process::StartTime(handle) >= since;
		};

		~Descendant()
		{
			if (handle == nullptr)
				return;

			if (ours)
				TerminateProcess(handle, ended_code);

			CloseHandle(handle);
		};

		Descendant(const Descendant&) = delete;
		Descendant& operator=(const Descendant&) = delete;

		bool Ends(DWORD within) const
		{
			return WaitForSingleObject(handle, within) == WAIT_OBJECT_0;
		};

		bool In(HANDLE job) const
		{
			BOOL inside = FALSE;

			return IsProcessInJob(handle, job, &inside) && inside;
		};

		HANDLE handle = nullptr;
		bool ours = false;
	};

	struct Desktop final
	{
		Desktop()
			: name(UniqueName())
			, handle(CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr))
		{
		};

		~Desktop()
		{
			if (handle != nullptr)
				CloseDesktop(handle);
		};

		Desktop(const Desktop&) = delete;
		Desktop& operator=(const Desktop&) = delete;

		size_t Consoles(bool visibleOnly) const
		{
			struct Search final
			{
				bool visibleOnly;
				size_t found;
			} search{ visibleOnly, 0 };

			EnumDesktopWindows(handle, [](HWND window, LPARAM parameter) -> BOOL
			{
				Search& search = *reinterpret_cast<Search*>(parameter);

				if (IsConsole(window) && (!search.visibleOnly || IsWindowVisible(window)))
					search.found++;

				return TRUE;
			}, reinterpret_cast<LPARAM>(&search));

			return search.found;
		};

		bool StaysHidden() const
		{
			const auto end = std::chrono::steady_clock::now() + settle;

			while (std::chrono::steady_clock::now() < end)
			{
				if (Consoles(true) > 0)
					return false;

				std::this_thread::sleep_for(wait_step);
			};

			return true;
		};

		std::wstring name;
		HDESK handle = nullptr;
	};

	struct ConsoleShows final
	{
		explicit ConsoleShows(HDESK desktop)
		{
			std::promise<DWORD> announce;
			std::future<DWORD> announced = announce.get_future();

			watcher = std::thread([this, desktop, announce = std::move(announce)]() mutable { Watch(desktop, std::move(announce)); });
			thread = announced.get();
		};

		~ConsoleShows()
		{
			if (thread != 0)
				PostThreadMessageW(thread, WM_QUIT, 0, 0);

			watcher.join();
		};

		ConsoleShows(const ConsoleShows&) = delete;
		ConsoleShows& operator=(const ConsoleShows&) = delete;

		size_t Count() const
		{
			return count.load();
		};

		std::atomic<size_t> count = 0;
		std::thread watcher;
		DWORD thread = 0;

	private:
		static inline thread_local ConsoleShows* t_watching = nullptr;

		void Watch(
			HDESK desktop,
			std::promise<DWORD> announce)
		{
			MSG message;
			PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

			const HWINEVENTHOOK hook = SetThreadDesktop(desktop)
				? SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, &ConsoleShows::OnShow, 0, 0, WINEVENT_OUTOFCONTEXT)
				: nullptr;

			t_watching = this;
			announce.set_value(hook != nullptr ? GetCurrentThreadId() : 0);

			if (hook == nullptr)
				return;

			while (GetMessageW(&message, nullptr, 0, 0) > 0)
				DispatchMessageW(&message);

			UnhookWinEvent(hook);
			t_watching = nullptr;
		};

		static void CALLBACK OnShow(
			HWINEVENTHOOK,
			DWORD,
			HWND window,
			LONG object,
			LONG child,
			DWORD,
			DWORD)
		{
			if (t_watching != nullptr
				&& object == OBJID_WINDOW
				&& child == CHILDID_SELF
				&& IsConsole(window))
				t_watching->count++;
		};
	};

	struct Record final
	{
		Record()
			: path(std::filesystem::temp_directory_path() / ("Loom UI Process " + std::to_string(made++) + " Tests " + std::to_string(GetCurrentProcessId())))
		{
		};

		~Record()
		{
			std::error_code ignored;
			std::filesystem::remove(path, ignored);
		};

		Record(const Record&) = delete;
		Record& operator=(const Record&) = delete;

		std::string FirstLine() const
		{
			std::string line;

			Eventually([this, &line]()
			{
				std::ifstream file(path);
				const std::string text = WithoutReturns(std::string(std::istreambuf_iterator<char>(file), { }));
				const size_t end = text.find('\n');

				if (end == std::string::npos)
					return false;

				line = text.substr(0, end);
				return true;
			});

			return line;
		};

		std::filesystem::path path;
	};

	struct LeavableJob final
	{
		LeavableJob()
			: handle(CreateJobObjectW(nullptr, nullptr))
		{
			JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{ };
			limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;

			ready = handle != nullptr && SetInformationJobObject(handle, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
		};

		~LeavableJob()
		{
			Close();

			if (process != nullptr)
				CloseHandle(process);
		};

		LeavableJob(const LeavableJob&) = delete;
		LeavableJob& operator=(const LeavableJob&) = delete;

		bool Start(const std::vector<std::wstring>& arguments)
		{
			std::wstring line;
			Process::AppendQuoted(line, test_executable.wstring());

			for (const std::wstring& argument : arguments)
			{
				line += L' ';
				Process::AppendQuoted(line, argument);
			};

			STARTUPINFOW startup{ };
			startup.cb = sizeof(startup);

			PROCESS_INFORMATION information{ };

			if (!CreateProcessW(test_executable.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &startup, &information))
				return false;

			const bool assigned = AssignProcessToJobObject(handle, information.hProcess) != FALSE;

			if (assigned)
				ResumeThread(information.hThread);
			else
				TerminateProcess(information.hProcess, ended_code);

			CloseHandle(information.hThread);
			process = information.hProcess;

			return assigned;
		};

		void Close()
		{
			if (handle != nullptr)
				CloseHandle(handle);

			handle = nullptr;
		};

		HANDLE handle = nullptr;
		HANDLE process = nullptr;
		bool ready = false;
	};
};

#pragma endregion

TEST_SUITE("Loom Process")
{
	TEST_CASE("wiping a logon clears its password and its environment, which can hold a login token")
	{
		Loom::Process::Logon logon;
		logon.password = L"secret";
		logon.environment = std::wstring(L"CLAUDE_CODE_OAUTH_TOKEN=token") + L'\0' + L'\0';

		logon.Wipe();

		CHECK(logon.password.empty());
		CHECK(logon.environment.empty());
	};

	TEST_CASE("a launched child's output carries what it prints, and its exit code")
	{
		Child child({ "--print", "printed", std::to_string(exit_code) });

		REQUIRE(child.started);
		CHECK(Read(child.launched.output) == "printed\n");
		CHECK(child.ExitCode() == DWORD(exit_code));
	};

	TEST_CASE("an environment made for a launch keeps the caller's and names that launch alone")
	{
		const Variable stale(launch_variable, L"1 2 3 0");
		const Variable kept(kept_variable, kept_value);

		const std::vector<std::wstring> entries = Entries(Process::EnvironmentWith(Process::NewMarker(Process::contained_kind)));
		const std::wstring prefix = std::wstring(launch_variable) + L"=";

		CHECK(std::count(entries.begin(), entries.end(), std::wstring(kept_variable) + L"=" + kept_value) == 1);
		CHECK(std::count(entries.begin(), entries.end(), prefix + L"1 2 3 0") == 0);
		CHECK(std::count_if(entries.begin(), entries.end(), [&prefix](const std::wstring& entry) { return entry.starts_with(prefix); }) == 1);
	};

	TEST_CASE("a launch is read from a child's environment when its token has lost the marker")
	{
		const Process::Marker marker = Process::NewMarker(Process::detached_kind);
		std::wstring environment = Process::EnvironmentWith(marker);

		for (const bool valid : { true, false })
		{
			const Variable broken(launch_variable, L"12 x");
			std::wstring command = HangCommand();
			STARTUPINFOW startup{ };
			startup.cb = sizeof(startup);
			PROCESS_INFORMATION information{ };

			REQUIRE(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, valid ? environment.data() : nullptr, nullptr, &startup, &information));

			HANDLE token = nullptr;
			TOKEN_DEFAULT_DACL none{ };
			CHECK(OpenProcessToken(information.hProcess, TOKEN_ADJUST_DEFAULT, &token));
			CHECK(SetTokenInformation(token, TokenDefaultDacl, &none, sizeof(none)));
			CloseHandle(token);
			ResumeThread(information.hThread);

			const std::optional<Process::Marker> read = Process::LaunchOfProcess(information.hProcess);

			CHECK_FALSE(Process::MarkerOfProcess(information.hProcess).has_value());
			CHECK(read.has_value() == valid);

			if (read.has_value())
				CHECK(*read == marker);

			TerminateProcess(information.hProcess, ended_code);
			CloseHandle(information.hThread);
			CloseHandle(information.hProcess);
		};
	};

	TEST_CASE("a sweep ends a process whose environment alone names a contained launch from a launcher that is gone, and no other")
	{
		const auto start = [](const Process::Marker& marker)
		{
			std::wstring environment = Process::EnvironmentWith(marker);
			std::wstring command = HangCommand();
			STARTUPINFOW startup{ };
			startup.cb = sizeof(startup);
			PROCESS_INFORMATION information{ };

			REQUIRE(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, environment.data(), nullptr, &startup, &information));

			HANDLE token = nullptr;
			TOKEN_DEFAULT_DACL none{ };
			CHECK(OpenProcessToken(information.hProcess, TOKEN_ADJUST_DEFAULT, &token));
			CHECK(SetTokenInformation(token, TokenDefaultDacl, &none, sizeof(none)));
			CloseHandle(token);
			ResumeThread(information.hThread);
			CloseHandle(information.hThread);

			return information.hProcess;
		};

		const Process::Marker live = Process::NewMarker(Process::contained_kind);
		const HANDLE launcher = start(live);
		const uint32_t launcherId = GetProcessId(launcher);
		const int64_t launcherStart = Process::StartTime(launcher);
		const HANDLE orphan = start({ launcherId, launcherStart, live.sequence, Process::contained_kind });
		const HANDLE detached = start({ launcherId, launcherStart, live.sequence, Process::detached_kind });
		const HANDLE owned = start(live);

		Process::SweepOrphans();
		CHECK(WaitForSingleObject(orphan, 0) == WAIT_TIMEOUT);

		TerminateProcess(launcher, ended_code);
		REQUIRE(WaitForSingleObject(launcher, wait_limit_ms) == WAIT_OBJECT_0);

		Process::SweepOrphans();
		CHECK(WaitForSingleObject(orphan, wait_limit_ms) == WAIT_OBJECT_0);
		CHECK(WaitForSingleObject(detached, 0) == WAIT_TIMEOUT);
		CHECK(WaitForSingleObject(owned, 0) == WAIT_TIMEOUT);

		for (const HANDLE process : { launcher, orphan, detached, owned })
		{
			TerminateProcess(process, ended_code);
			CloseHandle(process);
		};
	};

	TEST_CASE("a launched child carries its launch in its environment as in its token")
	{
		Child child({ "--process-child", "variable", "-", "LOOM_LAUNCH" });
		REQUIRE(child.started);

		const std::optional<Process::Marker> marker = Process::MarkerOfProcess(child.launched.process);
		REQUIRE(marker.has_value());

		CHECK(ReadLine(child.launched.output) == std::to_string(marker->launcher) + " " + std::to_string(marker->launcherStart) + " " + std::to_string(marker->sequence) + " " + std::to_string(marker->kind));
	};

	TEST_CASE("what is written to a launched child's input reaches it in order, and writing nothing succeeds")
	{
		Child child({ "--echo" });

		REQUIRE(child.started);
		CHECK(Process::WritePipe(child.launched.input, ""));
		CHECK(Process::WritePipe(child.launched.input, "first\nsecond\n"));

		child.Close(child.launched.input);

		CHECK(Read(child.launched.output) == "first\nsecond\n");
	};

	TEST_CASE("a write far larger than the pipe arrives whole while the child reads it")
	{
		Child child({ "--echo" });

		REQUIRE(child.started);

		const std::string payload = std::string(big_payload, 'x') + "\n";
		std::atomic<bool> written = false;

		std::thread writer([&child, &payload, &written]()
		{
			written = Process::WritePipe(child.launched.input, payload);
			child.Close(child.launched.input);
		});

		const std::optional<std::string> echoed = Read(child.launched.output);
		writer.join();

		CHECK(written);
		REQUIRE(echoed.has_value());
		CHECK(echoed->size() == payload.size());
		CHECK(*echoed == payload);
	};

	TEST_CASE("writing to a child that has exited fails")
	{
		Child child({ "--print", "gone", "0" });

		REQUIRE(child.started);
		REQUIRE(Read(child.launched.output).has_value());
		REQUIRE(child.Ends());

		CHECK_FALSE(Process::WritePipe(child.launched.input, "late\n"));
	};

	TEST_CASE("a launched child's error output arrives on its output")
	{
		Child child({ "--process-child", "error", std::string(to_output), "complaint" });

		REQUIRE(child.started);
		CHECK(Read(child.launched.output) == "complaint\n");
	};

	TEST_CASE("arguments reach a launched child exactly as given")
	{
		const std::vector<std::string> given = { "plain", "with space", "", "trailing\\", "quote\"inside", "slashes\\\\\"quote", "ends with slashes\\\\", "tab\there" };

		std::vector<std::string> arguments = { "--process-child", "arguments", std::string(to_output) };
		arguments.insert(arguments.end(), given.begin(), given.end());

		Child child(arguments);

		REQUIRE(child.started);

		const std::optional<std::string> told = Read(child.launched.output);

		REQUIRE(told.has_value());
		CHECK(Lines(*told) == given);
	};

	TEST_CASE("a quoted argument reads back the same through CommandLineToArgvW")
	{
		const std::vector<std::wstring> given = { L"plain", L"with space", L"", L"trailing\\", L"quote\"inside", L"slashes\\\\\"quote", L"\\\\", L"café", L"\"" };

		std::wstring line;
		Process::AppendQuoted(line, L"program");

		for (const std::wstring& argument : given)
		{
			line += L' ';
			Process::AppendQuoted(line, argument);
		};

		int count = 0;
		wchar_t** const parsed = CommandLineToArgvW(line.c_str(), &count);

		REQUIRE(parsed != nullptr);
		REQUIRE(count == int(given.size()) + 1);

		for (size_t index = 0; index < given.size(); index++)
			CHECK(std::wstring(parsed[index + 1]) == given[index]);

		LocalFree(parsed);
	};

	TEST_CASE("a launched child works in the folder given, or in the caller's with none")
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path();

		Child given({ "--process-child", "folder", std::string(to_output) }, { }, folder);
		Child none({ "--process-child", "folder", std::string(to_output) });

		REQUIRE(given.started);
		REQUIRE(none.started);

		std::error_code ignored;

		CHECK(std::filesystem::equivalent(ReadLine(given.launched.output), folder, ignored));
		CHECK(std::filesystem::equivalent(ReadLine(none.launched.output), std::filesystem::current_path(), ignored));
	};

	TEST_CASE("a launch of a missing executable fails, says why and hands back nothing")
	{
		Process::Launched launched{ };
		std::string error;

		CHECK_FALSE(Process::Launch(test_executable.parent_path() / "missing.exe", { }, { }, launched, error));
		CHECK_FALSE(error.empty());
		CHECK(launched.process == nullptr);
		CHECK(launched.job == nullptr);
		CHECK(launched.input == nullptr);
		CHECK(launched.output == nullptr);
	};

	TEST_CASE("a launched child has no console window")
	{
		const Desktop desktop;
		REQUIRE(desktop.handle != nullptr);

		Child child({ "--process-child", "console", std::string(to_output) }, desktop.name);

		REQUIRE(child.started);
		CHECK(ReadLine(child.launched.output) == "hidden");
	};

	TEST_CASE("a launched child runs on the desktop named, and on the caller's with none")
	{
		const Desktop desktop;
		REQUIRE(desktop.handle != nullptr);

		Child named({ "--desktop" }, desktop.name);
		Child none({ "--desktop" });

		REQUIRE(named.started);
		REQUIRE(none.started);
		CHECK(ReadLine(named.launched.output) == std::filesystem::path(desktop.name).string());
		CHECK(ReadLine(none.launched.output) == ThisDesktop());
	};

	TEST_CASE("a launched child is in its job, and closing the job ends it and every process it started")
	{
		Child child({ "--process-child", "spawn", std::string(to_output) });

		REQUIRE(child.started);

		BOOL inside = FALSE;
		CHECK((IsProcessInJob(child.launched.process, child.launched.job, &inside) && inside));

		const Descendant grandchild(IdIn(ReadLine(child.launched.output)), Process::StartTime(child.launched.process));

		REQUIRE(grandchild.ours);
		REQUIRE(grandchild.In(child.launched.job));

		child.Close(child.launched.job);

		CHECK(child.Ends());
		CHECK(grandchild.Ends(wait_limit_ms));
	};

	TEST_CASE("adopting a job takes in every process its members started that got out, however deep, and closing it then ends them")
	{
		const Record childRecord;
		const Record grandchildRecord;
		const Descendant parent(Start(ChainCommand({ childRecord.path.wstring(), grandchildRecord.path.wstring() }), CREATE_NO_WINDOW), Process::StartTime(GetCurrentProcess()));

		REQUIRE(parent.ours);

		const Descendant child(IdIn(childRecord.FirstLine()), Process::StartTime(parent.handle));
		const Descendant grandchild(IdIn(grandchildRecord.FirstLine()), Process::StartTime(child.handle));

		REQUIRE(child.ours);
		REQUIRE(grandchild.ours);

		HANDLE job = CreateJobObjectW(nullptr, nullptr);
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{ };
		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;

		REQUIRE(job != nullptr);
		REQUIRE(SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)));

		const HANDLE assignable = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, GetProcessId(parent.handle));

		REQUIRE(assignable != nullptr);
		REQUIRE(AssignProcessToJobObject(job, assignable));
		CloseHandle(assignable);

		REQUIRE(parent.In(job));
		REQUIRE_FALSE(child.In(job));
		REQUIRE_FALSE(grandchild.In(job));

		const std::vector<Process::Member> members = Process::Adopt(job);

		CHECK(child.In(job));
		CHECK(grandchild.In(job));
		REQUIRE(Started(members) == 3);

		for (const Descendant* const descendant : { &parent, &child, &grandchild })
		{
			const uint32_t id = GetProcessId(descendant->handle);
			const auto member = std::ranges::find(members, id, &Process::Member::id);

			REQUIRE(member != members.end());
			CHECK(member->startTime == Process::StartTime(descendant->handle));
			CHECK(member->name == test_executable.filename().wstring());
		};

		CloseHandle(job);

		CHECK(parent.Ends(wait_limit_ms));
		CHECK(child.Ends(wait_limit_ms));
		CHECK(grandchild.Ends(wait_limit_ms));
	};

	TEST_CASE("adopting a job leaves out a process no member started, and a job with none gives none")
	{
		const int64_t since = Process::StartTime(GetCurrentProcess());
		const Descendant member(Start(HangCommand(), CREATE_NO_WINDOW), since);
		const Descendant stranger(Start(HangCommand(), CREATE_NO_WINDOW), since);

		REQUIRE(member.ours);
		REQUIRE(stranger.ours);

		const HANDLE job = CreateJobObjectW(nullptr, nullptr);
		const HANDLE empty = CreateJobObjectW(nullptr, nullptr);

		REQUIRE(job != nullptr);
		REQUIRE(empty != nullptr);

		const HANDLE assignable = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, GetProcessId(member.handle));

		REQUIRE(assignable != nullptr);
		REQUIRE(AssignProcessToJobObject(job, assignable));
		CloseHandle(assignable);

		const std::vector<Process::Member> members = Process::Adopt(job);

		REQUIRE(Started(members) == 1);
		CHECK(std::ranges::find(members, GetProcessId(member.handle), &Process::Member::id) != members.end());
		CHECK_FALSE(stranger.In(job));
		CHECK(Process::Adopt(empty).empty());

		CloseHandle(empty);
		CloseHandle(job);
	};

	TEST_CASE("launches on many threads at once each read only their own output to its end")
	{
		std::vector<std::unique_ptr<Child>> hanging(launches);
		std::vector<std::optional<std::string>> outputs(launches);
		std::vector<DWORD> codes(launches, STILL_ACTIVE);
		std::vector<std::thread> threads;

		for (int index = 0; index < launches; index++)
			threads.emplace_back([index, &hanging, &outputs, &codes]()
			{
				hanging[index] = std::make_unique<Child>(std::vector<std::string>{ "--hang" });

				Child printing({ "--print", std::to_string(index), std::to_string(index) });

				if (!printing.started)
					return;

				outputs[index] = Read(printing.launched.output);
				codes[index] = printing.ExitCode();
			});

		for (std::thread& thread : threads)
			thread.join();

		for (int index = 0; index < launches; index++)
		{
			CHECK(hanging[index]->started);
			CHECK(outputs[index] == std::to_string(index) + "\n");
			CHECK(codes[index] == DWORD(index));
		};
	};

	TEST_CASE("a read of a silent child's output ends once its stop event is set")
	{
		Child child({ "--hang" });
		const Event stop;

		REQUIRE(child.started);

		std::atomic<bool> reading = false;
		std::atomic<bool> got = true;
		std::atomic<DWORD> error = ERROR_SUCCESS;

		std::thread reader([&child, &stop, &reading, &got, &error]()
		{
			char letter = 0;
			size_t read = 0;

			reading = true;
			got = Process::ReadPipe(child.launched.output, &letter, 1, read, stop.handle);
			error = GetLastError();
		});

		REQUIRE(Eventually([&reading]() { return reading.load(); }));
		std::this_thread::sleep_for(settle);

		const auto start = std::chrono::steady_clock::now();
		SetEvent(stop.handle);
		reader.join();

		CHECK(std::chrono::steady_clock::now() - start < wait_limit);
		CHECK_FALSE(got);
		CHECK(error == ERROR_OPERATION_ABORTED);
	};

	TEST_CASE("a write to a pipe nobody reads ends once its stop event is set")
	{
		const OwnPipe pipe(false);
		const Event stop;

		REQUIRE(pipe.made);

		const std::string payload(big_payload, 'x');
		std::atomic<bool> writing = false;
		std::atomic<bool> written = true;
		std::atomic<DWORD> error = ERROR_SUCCESS;

		std::thread writer([&pipe, &stop, &payload, &writing, &written, &error]()
		{
			writing = true;
			written = Process::WritePipe(pipe.own, payload, stop.handle);
			error = GetLastError();
		});

		REQUIRE(Eventually([&writing]() { return writing.load(); }));
		std::this_thread::sleep_for(settle);

		const auto start = std::chrono::steady_clock::now();
		SetEvent(stop.handle);
		writer.join();

		CHECK(std::chrono::steady_clock::now() - start < wait_limit);
		CHECK_FALSE(written);
		CHECK(error == ERROR_OPERATION_ABORTED);
	};

	TEST_CASE("once stopped a pipe is not read, and only a write that would wait is given up")
	{
		const OwnPipe output(true);
		const OwnPipe input(false);
		const Event stop;

		REQUIRE(output.made);
		REQUIRE(input.made);
		REQUIRE(Process::WriteAll(output.child, "kept"));
		SetEvent(stop.handle);

		std::array<char, read_size> buffer{ };
		size_t read = 0;

		CHECK_FALSE(Process::ReadPipe(output.own, buffer.data(), buffer.size(), read, stop.handle));
		CHECK(GetLastError() == ERROR_OPERATION_ABORTED);
		REQUIRE(Process::ReadPipe(output.own, buffer.data(), buffer.size(), read));
		CHECK(std::string_view(buffer.data(), read) == "kept");

		CHECK(Process::WritePipe(input.own, "last words", stop.handle));
		CHECK_FALSE(Process::WritePipe(input.own, std::string(big_payload, 'x'), stop.handle));
	};

	TEST_CASE("a pipe's own end stays out of children, its child end goes to them, and closing either ends the other")
	{
		OwnPipe output(true);

		REQUIRE(output.made);
		CHECK_FALSE(Inheritable(output.own));
		CHECK(Inheritable(output.child));

		REQUIRE(Process::WriteAll(output.child, "last words"));
		CloseHandle(output.child);
		output.child = nullptr;

		CHECK(Read(output.own) == "last words");

		OwnPipe input(false);

		REQUIRE(input.made);
		CHECK_FALSE(Inheritable(input.own));
		CHECK(Inheritable(input.child));

		CloseHandle(input.child);
		input.child = nullptr;

		CHECK_FALSE(Process::WritePipe(input.own, "late"));
	};

	TEST_CASE("reads stopped the moment they start all end")
	{
		constexpr int rounds = 2000;

		for (int round = 0; round < rounds; round++)
		{
			const OwnPipe pipe(true);
			const Event stop;

			REQUIRE(pipe.made);

			std::thread reader([&pipe, &stop]()
			{
				char letter = 0;
				size_t read = 0;

				Process::ReadPipe(pipe.own, &letter, 1, read, stop.handle);
			});

			SetEvent(stop.handle);
			reader.join();
		};
	};

	TEST_CASE("the process list names each process's parent")
	{
		const Child child({ "--hang" });

		REQUIRE(child.started);

		const std::vector<Process::Listed> listed = Process::List();
		const auto found = std::ranges::find(listed, (uint32_t)GetProcessId(child.launched.process), &Process::Listed::id);

		REQUIRE(found != listed.end());
		CHECK(found->parent == GetCurrentProcessId());
	};

	TEST_CASE("a start time is read from a process, and is 0 with none")
	{
		Child child({ "--hang" });

		REQUIRE(child.started);

		const int64_t start = Process::StartTime(child.launched.process);

		CHECK(start != 0);
		CHECK(Process::StartTime(GetCurrentProcess()) <= start);
		CHECK(Process::StartTime(nullptr) == 0);
	};

	TEST_CASE("a child with threads at work is alive under its own start time only, and not once ended")
	{
		Child child({ "--threads" });

		REQUIRE(child.started);

		const uint32_t id = GetProcessId(child.launched.process);
		const int64_t start = Process::StartTime(child.launched.process);

		CHECK(Eventually([id, start]() { return Process::Alive(id, start); }));
		CHECK_FALSE(Process::Alive(id, other_start));

		Process::Terminate(id, other_start);

		CHECK(WaitForSingleObject(child.launched.process, settle_ms) == WAIT_TIMEOUT);

		Process::Terminate(id, start);

		CHECK(child.Ends());
		CHECK_FALSE(Process::Alive(id, start));
		CHECK_FALSE(Process::Alive(0, 0));
	};

	TEST_CASE("many processes are checked at once, in the order asked, and none asked gives none")
	{
		Child child({ "--threads" });

		REQUIRE(child.started);

		const uint32_t id = GetProcessId(child.launched.process);
		const int64_t start = Process::StartTime(child.launched.process);
		const std::vector<std::pair<uint32_t, int64_t>> asked = { { 0, 0 }, { id, other_start }, { id, start }, { GetCurrentProcessId(), 0 } };

		REQUIRE(Eventually([id, start]() { return Process::Alive(id, start); }));

		const std::vector<bool> alive = Process::AliveAll(asked);

		REQUIRE(alive.size() == asked.size());
		CHECK_FALSE(alive[0]);
		CHECK_FALSE(alive[1]);
		CHECK(alive[2]);
		CHECK_FALSE(alive[3]);
		CHECK(Process::AliveAll({ }).empty());
	};

	TEST_CASE("terminating nothing, or a process already gone, does nothing")
	{
		Process::Terminate(0, 0);

		Child child({ "--hang" });

		REQUIRE(child.started);

		const uint32_t id = GetProcessId(child.launched.process);
		const int64_t start = Process::StartTime(child.launched.process);

		Process::Terminate(id, start);
		Process::Terminate(id, start);

		CHECK(child.Ends());
	};

	TEST_CASE("a system error reads as the system's message")
	{
		CHECK_FALSE(Process::SystemError(ERROR_FILE_NOT_FOUND).empty());
		CHECK(Process::SystemError(ERROR_FILE_NOT_FOUND) == std::system_category().message(ERROR_FILE_NOT_FOUND));
	};

	TEST_CASE("a detached start runs the child hidden with the arguments given, and hands back its process")
	{
		const Record console;
		const Record told;
		const std::filesystem::path folder = std::filesystem::temp_directory_path();

		void* hidden = nullptr;
		void* arguments = nullptr;
		std::string error;

		REQUIRE(Process::StartDetached(test_executable, { L"--process-child", L"console", console.path.wstring() }, folder, hidden, error));
		REQUIRE(Process::StartDetached(test_executable, { L"--process-child", L"arguments", told.path.wstring(), L"with space", L"quote\"inside" }, folder, arguments, error));

		CHECK(console.FirstLine() == "hidden");
		CHECK(told.FirstLine() == "with space");

		for (void* const process : { hidden, arguments })
		{
			CHECK(WaitForSingleObject(process, wait_limit_ms) == WAIT_OBJECT_0);
			CloseHandle(process);
		};
	};

	TEST_CASE("a recorded parent that started after its child is another process with a reused id")
	{
		constexpr unsigned long parent = 100;
		constexpr unsigned long child = 104;
		constexpr unsigned long orphan = 108;
		constexpr int64_t early = 1;
		constexpr int64_t late = 2;
		constexpr int64_t unreadable = 0;
		const std::unordered_map<unsigned long, unsigned long> parents{ { child, parent } };

		const auto parentOf = [&parents](unsigned long process, int64_t parentStart, int64_t childStart)
		{
			return Process::TrueParentOf(
				process,
				parents,
				[parentStart, childStart](unsigned long id)
				{
					return id == parent ? parentStart : childStart;
				});
		};

		CHECK(parentOf(child, late, early) == 0);
		CHECK(parentOf(child, early, late) == parent);
		CHECK(parentOf(child, early, early) == parent);
		CHECK(parentOf(child, unreadable, early) == parent);
		CHECK(parentOf(child, late, unreadable) == parent);
		CHECK(parentOf(orphan, early, late) == 0);
	};

	TEST_CASE("a detached start works in the folder given, and carries its exit code")
	{
		const Record given;
		const std::filesystem::path folder = std::filesystem::temp_directory_path();

		void* inFolder = nullptr;
		void* printing = nullptr;
		std::string error;

		REQUIRE(Process::StartDetached(test_executable, { L"--process-child", L"folder", given.path.wstring() }, folder, inFolder, error));
		REQUIRE(Process::StartDetached(test_executable, { L"--print", L"printed", std::to_wstring(exit_code) }, folder, printing, error));

		std::error_code ignored;

		CHECK(std::filesystem::equivalent(given.FirstLine(), folder, ignored));

		DWORD code = STILL_ACTIVE;
		CHECK(WaitForSingleObject(printing, wait_limit_ms) == WAIT_OBJECT_0);
		GetExitCodeProcess(printing, &code);
		CHECK(code == DWORD(exit_code));

		for (void* const process : { inFolder, printing })
		{
			WaitForSingleObject(process, wait_limit_ms);
			CloseHandle(process);
		};
	};

	TEST_CASE("a detached start with no folder works in the caller's, as a launch does")
	{
		const Record none;

		void* process = nullptr;
		std::string error;

		REQUIRE(Process::StartDetached(test_executable, { L"--process-child", L"folder", none.path.wstring() }, { }, process, error));

		std::error_code ignored;

		CHECK(std::filesystem::equivalent(none.FirstLine(), std::filesystem::current_path(), ignored));
		CHECK(WaitForSingleObject(process, wait_limit_ms) == WAIT_OBJECT_0);

		CloseHandle(process);
	};

	TEST_CASE("a detached start of a missing executable fails, says why and hands back nothing")
	{
		void* process = nullptr;
		std::string error;

		CHECK_FALSE(Process::StartDetached(test_executable.parent_path() / "missing.exe", { }, { }, process, error));
		CHECK_FALSE(error.empty());
		CHECK(process == nullptr);
	};

	TEST_CASE("a detached start leaves a job that lets it, and outlives that job")
	{
		LeavableJob job;
		const Record record;

		REQUIRE(job.ready);
		REQUIRE(job.Start({ L"--process-child", L"detach", record.path.wstring() }));

		const Descendant grandchild(IdIn(record.FirstLine()), Process::StartTime(job.process));

		REQUIRE(grandchild.ours);

		if (grandchild.In(job.handle))
		{
			CHECK_FALSE(OwnJobsLetGo());
			return;
		};

		job.Close();

		CHECK(WaitForSingleObject(job.process, wait_limit_ms) == WAIT_OBJECT_0);
		CHECK_FALSE(grandchild.Ends(settle_ms));
	};

	TEST_CASE("a detached start from a job that forbids leaving still starts, and ends with that job")
	{
		const Record record;
		Child child({ "--process-child", "detach", record.path.string() });

		REQUIRE(child.started);

		const Descendant grandchild(IdIn(record.FirstLine()), Process::StartTime(child.launched.process));

		REQUIRE(grandchild.ours);
		CHECK(grandchild.In(child.launched.job));

		child.Close(child.launched.job);

		CHECK(grandchild.Ends(wait_limit_ms));
	};

	TEST_CASE("without a guard a console a launched child opens shows on its desktop")
	{
		const Desktop desktop;
		REQUIRE(desktop.handle != nullptr);

		Child child({ "--process-child", "conhost", std::string(to_output) }, desktop.name);

		REQUIRE(child.started);
		REQUIRE(Process::WritePipe(child.launched.input, "\n"));
		REQUIRE(IdIn(ReadLine(child.launched.output)) != 0);

		CHECK(Eventually([&desktop]() { return desktop.Consoles(true) == 1; }));
	};

	TEST_CASE("a guard on a launched child's job hides every console the child opens")
	{
		const Desktop desktop;
		REQUIRE(desktop.handle != nullptr);

		Child child({ "--process-child", "conhost", std::string(to_output) }, desktop.name);

		REQUIRE(child.started);

		const ConsoleShows shows(desktop.handle);
		REQUIRE(shows.thread != 0);

		const Process::ConsoleGuard guard(child.launched.job, desktop.handle, { }, { }, child.launched.marker);

		for (size_t opened = 1; opened <= guarded_consoles; opened++)
		{
			REQUIRE(Process::WritePipe(child.launched.input, "\n"));
			REQUIRE(IdIn(ReadLine(child.launched.output)) != 0);
			REQUIRE(Eventually([&desktop, opened]() { return desktop.Consoles(false) == opened; }));
			REQUIRE(Eventually([&shows, opened]() { return shows.Count() >= opened; }));

			CHECK(Eventually([&desktop]() { return desktop.Consoles(true) == 0; }));
			CHECK(desktop.StaysHidden());
		};
	};

	TEST_CASE("a guard leaves visible the console of a child in another job")
	{
		const Desktop desktop;
		REQUIRE(desktop.handle != nullptr);

		Child guarded({ "--hang" }, desktop.name);
		Child other({ "--process-child", "conhost", std::string(to_output) }, desktop.name);

		REQUIRE(guarded.started);
		REQUIRE(other.started);

		const Process::ConsoleGuard guard(guarded.launched.job, desktop.handle, { }, { }, guarded.launched.marker);

		REQUIRE(Process::WritePipe(other.launched.input, "\n"));
		REQUIRE(IdIn(ReadLine(other.launched.output)) != 0);
		REQUIRE(Eventually([&desktop]() { return desktop.Consoles(true) == 1; }));

		std::this_thread::sleep_for(settle);

		CHECK(desktop.Consoles(true) == 1);
	};

	TEST_CASE("once its guard ends, a console the job opens shows again")
	{
		const Desktop desktop;
		REQUIRE(desktop.handle != nullptr);

		Child child({ "--process-child", "conhost", std::string(to_output) }, desktop.name);

		REQUIRE(child.started);

		const ConsoleShows shows(desktop.handle);
		REQUIRE(shows.thread != 0);

		{
			const Process::ConsoleGuard guard(child.launched.job, desktop.handle, { }, { }, child.launched.marker);

			REQUIRE(Process::WritePipe(child.launched.input, "\n"));
			REQUIRE(IdIn(ReadLine(child.launched.output)) != 0);
			REQUIRE(Eventually([&desktop]() { return desktop.Consoles(false) == 1; }));
			REQUIRE(Eventually([&shows]() { return shows.Count() >= 1; }));
			REQUIRE(Eventually([&desktop]() { return desktop.Consoles(true) == 0; }));
		};

		REQUIRE(Process::WritePipe(child.launched.input, "\n"));
		REQUIRE(IdIn(ReadLine(child.launched.output)) != 0);

		CHECK(Eventually([&desktop]() { return desktop.Consoles(true) == 1; }));
	};
};
