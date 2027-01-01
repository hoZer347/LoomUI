#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>


namespace Loom
{
	/**
	* Loom::Process
	* - Starts a child with no window, its pipes and a job object that ends it
	*   with its owner, and tells whether a process by id and start time still
	*   does anything
	* - Handles are void* so this header stays free of Windows.h
	*/
	struct Process final
	{
		class ConsoleGuard;
		class AudioGuard;
		class ConsoleRecord;

		// Which launch made a process: the launcher and when it started, the launch's number, and
		// whether the process is contained (ended with its launch) or detached (left running, hidden).
		struct Marker
		{
			uint32_t launcher = 0;
			int64_t launcherStart = 0;
			uint32_t sequence = 0;
			uint32_t kind = 0;

			bool operator==(const Marker&) const = default;
		};

		static constexpr uint32_t contained_kind = 0;
		static constexpr uint32_t detached_kind = 1;

		// A running child, its job and the ends of its pipes. The child dies with the job.
		// input and output are overlapped, for ReadPipe and WritePipe only.
		struct Launched
		{
			void* process = nullptr;
			void* job = nullptr;
			void* input = nullptr;
			void* output = nullptr;
			Marker marker{ };
		};

		// Writes every byte of the line to a plain file (not a pipe from CreateOwnPipe), or returns false.
		static bool WriteAll(void* file, std::string_view line);

		// A one-way pipe. own is this side, overlapped and not inherited, reading when reads is true, else writing.
		// child is the other end, synchronous and inheritable. On failure both are null and GetLastError says why.
		static bool CreateOwnPipe(
			void*& own,
			void*& child,
			bool reads);

		// Reads what is there from an overlapped pipe. False at its end, on an error, or once the stop event is set (the last error is then ERROR_OPERATION_ABORTED).
		static bool ReadPipe(
			void* pipe,
			char* data,
			size_t size,
			size_t& read,
			void* stop = nullptr);

		// Writes the whole line to an overlapped pipe. False on an error, or once the stop event is set while the write waits (ERROR_OPERATION_ABORTED); one that completes at once still goes.
		static bool WritePipe(
			void* pipe,
			std::string_view line,
			void* stop = nullptr);

		// Starts the executable hidden in a job that kills it on close, with its input and output
		// (and error) on pipes. Its environment is the caller's with LOOM_LAUNCH set to the launch's marker
		// (EnvironmentWith). A desktop name puts it on that desktop. An extra job also holds the child
		// from its first instruction, as the parent of the job that kills it. On failure error says why.
		static bool Launch(
			const std::filesystem::path& executable,
			const std::vector<std::string>& arguments,
			const std::filesystem::path& workingDirectory,
			Launched& launched,
			std::string& error,
			const std::wstring& desktop = {},
			void* extraJob = nullptr);

		// Another account to start a child as, with its profile loaded.
		struct Logon final
		{
			// A local account's name, with "." as its domain unless one is given.
			std::wstring user;
			std::wstring domain = L".";
			std::wstring password;

			// The child's environment as name=value entries, each ended by a null, and a final null. Empty inherits the caller's.
			std::wstring environment;

			// Overwrites the password and the environment, which can hold a login token.
			void Wipe();
		};

		// Starts the executable hidden and outside any job the caller runs in, if that job lets it.
		// With a logon it starts as that account, hidden, through the secondary logon service.
		// A job, without a logon, holds the child from its first instruction.
		// process is the child's handle, which the caller closes. On failure error says why.
		static bool StartDetached(
			const std::filesystem::path& executable,
			const std::vector<std::wstring>& arguments,
			const std::filesystem::path& workingDirectory,
			void*& process,
			std::string& error,
			const Logon* logon = nullptr,
			void* job = nullptr);

		// How CommandLineToArgvW reads an argument back.
		static void AppendQuoted(std::wstring& line, const std::wstring& argument);

		static std::string SystemError(unsigned long code);

		// When the process started, in file time ticks, or 0 if that cannot be read.
		static int64_t StartTime(void* process);

		// The recorded parent of the process, or 0 when it has none or that one started later: Windows reuses the id of a parent that ended.
		static unsigned long TrueParentOf(
			unsigned long process,
			const std::unordered_map<unsigned long, unsigned long>& parents,
			const std::function<int64_t(unsigned long)>& startOf);

		struct Listed
		{
			uint32_t id;
			uint32_t parent;
			int64_t created;
			std::wstring image;
		};

		// Every process with its start time and the id of the process that made it, which may have ended and had its id reused, from one system call. Empty if it cannot be read.
		static std::vector<Listed> List();

		// Whether the process with this id and start time is doing anything. One
		// down to its last thread is frozen, and can never answer or finish.
		static bool Alive(uint32_t id, int64_t startTime);

		// The same for many (id, start time) pairs, reading the system's threads once for all.
		static std::vector<bool> AliveAll(const std::vector<std::pair<uint32_t, int64_t>>& processes);

		// Ends the process with this id and start time, and waits briefly for it to go.
		static void Terminate(uint32_t id, int64_t startTime);

		// A process in a job: its id, start time and executable name.
		struct Member
		{
			uint32_t id = 0;
			int64_t startTime = 0;
			std::wstring name;
		};

		// Takes into the job each process whose parent is in it and started before it, however it got out
		// (a packaged app such as the Store's pwsh starts outside its caller's job), until none is left,
		// then returns the job's processes. A console's own conhost.exe is left out.
		static std::vector<Member> Adopt(void* job);

		// The marker in the process's token default DACL, which its children inherit, or none.
		static std::optional<Marker> MarkerOfProcess(void* process);

		// The caller's environment as a block for CreateProcessW (CREATE_UNICODE_ENVIRONMENT): name=value entries
		// sorted by name without case, each ended by a null, and a final null, with LOOM_LAUNCH set to
		// "<launcher> <launcherStart> <sequence> <kind>" in decimal in place of any other. Programs that replace
		// their token's default DACL (Git Bash) still pass this on to their children.
		static std::wstring EnvironmentWith(const Marker& marker);

		// The launch of the process: its token's marker, else the LOOM_LAUNCH in its environment, or none. The
		// handle needs PROCESS_QUERY_LIMITED_INFORMATION, and PROCESS_VM_READ for the environment.
		static std::optional<Marker> LaunchOfProcess(void* process);


		// A marker of the kind for a new launch from this process.
		static Marker NewMarker(uint32_t kind);

		// Puts the marker in the process's token default DACL in place of any other. False if it cannot.
		static bool SetMarker(void* process, const Marker& marker);

		// Whether both come from one launch, whatever their kind.
		static bool SameLaunch(const Marker& first, const Marker& second);

		static std::string MarkerText(const Marker& marker);

		// Whether the launcher the marker names still runs.
		static bool LauncherAlive(const Marker& marker);

		struct Orphan
		{
			uint32_t id = 0;
			Marker marker;
			std::string image;
			bool ended = false;
			int concealed = 0;
		};

		// Ends contained processes whose launcher is gone, and conceals the windows of any orphan.
		static std::vector<Orphan> SweepOrphans(const std::function<void(const std::string&)>& log = { });
	};
};
