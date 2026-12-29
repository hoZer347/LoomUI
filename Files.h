#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>


namespace Loom::Files
{
	/**
	* Loom::Files
	* - Whole-file reads and writes that never throw, and a write that moves
	*   the finished file into place, so a crash leaves the last good one
	* - A cache of the files of a folder, parsed once and parsed again only
	*   when one changes
	* - A lock file Windows gives up however the process ends
	*/

	// A file that cannot be opened reads as empty. Never refused by, nor stopping, a writer moving a new copy over it.
	std::string ReadWhole(const std::filesystem::path& file);

	// Each line without its line ending, the last one even with none. A file that cannot be opened has no lines. Read the way ReadWhole reads.
	std::vector<std::string> ReadLines(const std::filesystem::path& file);

	// Replaces the file's contents, held open alone while written. False when it could not be written whole.
	bool WriteWhole(
		const std::filesystem::path& file,
		const std::string& text,
		bool flush = true);

	// Adds the text at the end of the file, made if missing, in one append-only write, so text from other
	// writers appending at the same time is never overwritten. False when it could not be written whole.
	bool AppendWhole(
		const std::filesystem::path& file,
		std::string_view text);

	// The SID of the account this process runs as, as text. Empty when it cannot be read.
	std::wstring CurrentUserSid();

	// The SDDL of a protected access list that gives this process's account full control and nobody else any.
	// Empty when the account cannot be read.
	std::wstring UserOnlyList();

	// Whether the text is a well-formed SID such as S-1-5-32-546.
	bool IsSidText(const std::wstring& sid);

	// The SDDL of a protected access list that gives each SID the rights beside it, and nobody else any.
	// Empty when a SID is malformed or there are none.
	std::wstring AccessList(const std::vector<std::pair<std::wstring, unsigned long>>& sidRights);

	/**
	* Loom::Files::ListedAccess
	* - A security attributes pointer for CreateFile, CreateNamedPipe, CreateEvent and the like, made from an SDDL
	*   and owned for as long as it lives. Null when the SDDL did not parse
	*/
	class ListedAccess final
	{
	public:
		explicit ListedAccess(const std::wstring& sddl);
		~ListedAccess();

		ListedAccess(const ListedAccess&) = delete;
		ListedAccess& operator=(const ListedAccess&) = delete;

		void* Attributes();

		// The security descriptor for SetKernelObjectSecurity and the like, null when there is none.
		void* Descriptor();

	private:
		struct State;

		std::unique_ptr<State> m_state;
	};

	// Replaces the item's access list with the SDDL's, protected from the folder's. False when it could not be set.
	bool SetAccessList(
		const std::filesystem::path& item,
		const std::wstring& sddl);

	// Adds an allow entry for the SID to the item's access list, ahead of its inherited entries, keeping the rest. False when it could not be set.
	bool GrantAccess(
		const std::filesystem::path& item,
		const std::wstring& sid,
		unsigned long rights);

	// Text only the signed-in user on this machine can read back: DPAPI at user scope. Empty on failure, and so for empty text.
	std::string Seal(const std::string& text);

	// What Seal made from the text. Empty when it was sealed for another user or machine, or is not sealed text.
	std::string Unseal(const std::string& sealed);

	struct AtomicWrite final
	{
		// Written beside the file as "<file>.<process id>.<thread id>.tmp" when empty, so writers never share one.
		std::filesystem::path partial{ };
		bool flush = true;

		// A file whose folder is not there fails to write when this is false.
		bool makeFolder = true;

		// Moving the partial into place is tried this often, a millisecond apart, as a reader that does not share delete may hold the file.
		int attempts = 1;

		// When false, an existing file is never replaced: the write fails and the first writer's file stays.
		bool replace = true;

		// The partial file, and so the file it becomes, is made with a user-only access list, not the folder's. The write fails when none can be made.
		bool userOnly = false;
	};

	// Creates the file's folder, writes a partial file and moves it over the file, even while readers that share delete have it open. The partial does not outlive a failure.
	bool WriteAtomic(
		const std::filesystem::path& file,
		const std::string& text,
		const AtomicWrite& how = { });

	int64_t EpochSeconds(std::chrono::system_clock::time_point time);
	int64_t EpochMilliseconds(std::chrono::system_clock::time_point time);

	/**
	* Loom::Files::ReplaceHold
	* - While it lives, no WriteAtomic of this user's session moves a file into place in the folder
	* - A reader holds it before it believes a file is missing, as a file being replaced cannot be opened or listed for a moment
	* - Waits a bounded time, then goes on without it; the system drops it if the holder's process dies
	*/
	struct ReplaceHold final
	{
		explicit ReplaceHold(const std::filesystem::path& folder);
		ReplaceHold(const ReplaceHold&) = delete;
		ReplaceHold& operator=(const ReplaceHold&) = delete;
		ReplaceHold(ReplaceHold&&) = delete;
		ReplaceHold& operator=(ReplaceHold&&) = delete;
		~ReplaceHold();

	private:
		void* m_mutex = nullptr;
		bool m_taken = false;
	};

	// The folder's entries, listed under a ReplaceHold so none is missed while replaced. Empty when it cannot be listed.
	std::vector<std::filesystem::directory_entry> List(const std::filesystem::path& folder);

	// The file's last write time, even while it is replaced. Nothing when there is no such file.
	std::optional<std::filesystem::file_time_type> WrittenAt(const std::filesystem::path& file);

	/**
	* Loom::Files::LockFile
	* - Holds a file open, and deletes it on close, for as long as it lives
	* - A file already held by another lock leaves this one false
	*/
	struct LockFile final
	{
		LockFile() = default;
		explicit LockFile(const std::filesystem::path& file);
		LockFile(const LockFile&) = delete;
		LockFile& operator=(const LockFile&) = delete;
		LockFile(LockFile&& other) noexcept;
		LockFile& operator=(LockFile&& other) noexcept;
		~LockFile();

		explicit operator bool() const { return m_file != nullptr; };

	private:
		void* m_file = nullptr;
	};

	/**
	* Loom::Files::FolderCache
	* - Lists the files of one extension in each folder it is asked about, and
	*   keeps what the caller parsed from each, until the file changes size or
	*   time
	* - A listing taken a moment ago may be reused when the caller shares
	* - A file written within the settle time is read again next scan, as it may
	*   still be growing; one that is empty keeps what was parsed before
	* - Safe to use from any thread
	*/
	template<typename Value>
	class FolderCache final
	{
	public:
		// Gets the file and the text read from it. Nothing means the file holds no value.
		using Parse = std::function<std::optional<Value>(const std::filesystem::path&, const std::string&)>;

		// Gets the file's name without its extension.
		using Wanted = std::function<bool(const std::string&)>;

		FolderCache(
			std::string extension,
			std::chrono::milliseconds shareAge,
			std::chrono::milliseconds settle) :
			m_extension(std::move(extension)),
			m_shareAge(shareAge),
			m_settle(settle)
		{
		};

		FolderCache(const FolderCache&) = delete;
		FolderCache& operator=(const FolderCache&) = delete;

		std::vector<Value> Scan(
			const std::filesystem::path& folder,
			const Wanted& wanted,
			const Parse& parse,
			bool share)
		{
			const std::scoped_lock lock(m_mutex);
			Folder& scan = m_folders[folder];

			if (!share || !scan.listed || std::chrono::steady_clock::now() - scan.taken > m_shareAge)
				Relist(folder, scan);

			std::vector<Value> values;

			for (const Listed& each : scan.listing)
			{
				if (!wanted(each.file.stem().string()))
					continue;

				Parsed& parsed = scan.parsed[each.file];

				if (!parsed.known || parsed.written != each.written || parsed.size != each.size)
				{
					const std::string text = ReadWhole(each.file);
					const bool readable = !text.empty();
					std::optional<Value> fresh = parse(each.file, text);

					if (readable || !parsed.value)
						parsed.value = std::move(fresh);

					parsed.known = readable && std::filesystem::file_time_type::clock::now() - each.written > m_settle;
					parsed.written = each.written;
					parsed.size = each.size;
				};

				if (parsed.value)
					values.push_back(*parsed.value);
			};

			return values;
		};

		// The next shared scan lists the folder again.
		void Forget(const std::filesystem::path& folder)
		{
			const std::scoped_lock lock(m_mutex);

			if (const auto found = m_folders.find(folder); found != m_folders.end())
				found->second.listed = false;
		};

		// Tells it the file was just written: its parse is dropped, and a file the listing did not have makes the next shared scan list again.
		void Written(
			const std::filesystem::path& folder,
			const std::filesystem::path& file)
		{
			const std::scoped_lock lock(m_mutex);
			const auto found = m_folders.find(folder);

			if (found == m_folders.end() || !found->second.listed)
				return;

			Folder& scan = found->second;
			bool present = false;

			for (const Listed& each : scan.listing)
				present = present || each.file == file;

			scan.parsed.erase(file);

			if (!present)
				scan.listed = false;
		};

	private:
		struct Listed final
		{
			std::filesystem::path file;
			std::filesystem::file_time_type written;
			uintmax_t size = 0;
		};

		struct Parsed final
		{
			std::filesystem::file_time_type written;
			uintmax_t size = 0;
			bool known = false;
			std::optional<Value> value;
		};

		struct Folder final
		{
			std::chrono::steady_clock::time_point taken{ };
			bool listed = false;
			std::vector<Listed> listing;
			std::map<std::filesystem::path, Parsed> parsed;
		};

		void Relist(
			const std::filesystem::path& folder,
			Folder& scan) const
		{
			std::error_code code;

			scan.listing.clear();

			for (const std::filesystem::directory_entry& entry : List(folder))
				if (entry.path().extension() == m_extension)
					scan.listing.push_back({ entry.path(), entry.last_write_time(code), entry.file_size(code) });

			std::set<std::filesystem::path> present;

			for (const Listed& each : scan.listing)
				present.insert(each.file);

			std::erase_if(scan.parsed, [&present](const auto& each) { return !present.contains(each.first); });

			scan.taken = std::chrono::steady_clock::now();
			scan.listed = true;
		};

		std::string m_extension;
		std::chrono::milliseconds m_shareAge;
		std::chrono::milliseconds m_settle;
		std::mutex m_mutex;
		std::map<std::filesystem::path, Folder> m_folders{ };
	};
};
