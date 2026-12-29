#include "Files.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <system_error>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <wincrypt.h>
#include <dpapi.h>


namespace Loom::Files
{
	namespace
	{
		constexpr std::chrono::milliseconds replace_retry{ 1 };
		constexpr const char* partial_extension = ".tmp";
		constexpr char carriage_return = '\r';

		constexpr size_t sddl_mask_digits = 12;
		constexpr std::wstring_view sid_prefix = L"S-1-";
		constexpr DWORD read_chunk = 1 << 16;
		constexpr char line_feed = '\n';

		constexpr DWORD replace_hold_wait = 1000;
		constexpr std::wstring_view replace_mutex_prefix = L"Local\\Loom.Files.Replace.";
		constexpr uint64_t fnv_offset = 14695981039346656037ull;
		constexpr uint64_t fnv_prime = 1099511628211ull;
		constexpr unsigned byte_mask = 0xFF;
		constexpr unsigned byte_bits = 8;
		constexpr int hash_digits = 16;
		constexpr int nibble_bits = 4;
		constexpr uint64_t nibble_mask = 0xF;
	};

	std::string ReadWhole(const std::filesystem::path& file)
	{
		const auto open = [&file]()
		{
			return CreateFileW(
				file.c_str(),
				GENERIC_READ,
				FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
				nullptr,
				OPEN_EXISTING,
				FILE_ATTRIBUTE_NORMAL,
				nullptr);
		};

		HANDLE handle = open();

		// A file being replaced opens as missing, or as denied when its old copy is deleted during the open.
		if (const DWORD error = GetLastError(); handle == INVALID_HANDLE_VALUE
			&& (error == ERROR_FILE_NOT_FOUND || error == ERROR_ACCESS_DENIED))
		{
			const ReplaceHold hold(file.parent_path());
			handle = open();
		};

		if (handle == INVALID_HANDLE_VALUE)
			return { };

		std::string text;
		DWORD read = 0;

		do
		{
			const size_t had = text.size();
			text.resize(had + read_chunk);

			if (!ReadFile(handle, text.data() + had, read_chunk, &read, nullptr))
				read = 0;

			text.resize(had + read);
		}
		while (read > 0);

		CloseHandle(handle);

		return text;
	};

	std::vector<std::string> ReadLines(const std::filesystem::path& file)
	{
		const std::string text = ReadWhole(file);
		std::vector<std::string> lines;
		size_t start = 0;

		while (start < text.size())
		{
			const size_t end = text.find(line_feed, start);
			const size_t stop = end == std::string::npos ? text.size() : end;
			std::string line = text.substr(start, stop - start);

			if (!line.empty() && line.back() == carriage_return)
				line.pop_back();

			lines.push_back(std::move(line));
			start = stop + 1;
		};

		return lines;
	};

	std::wstring CurrentUserSid()
	{
		HANDLE token = nullptr;

		if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
			return { };

		DWORD size = 0;
		GetTokenInformation(token, TokenUser, nullptr, 0, &size);

		std::vector<BYTE> user(size);
		LPWSTR sid = nullptr;
		std::wstring text;

		if (size != 0
			&& GetTokenInformation(token, TokenUser, user.data(), size, &size)
			&& ConvertSidToStringSidW(((TOKEN_USER*)user.data())->User.Sid, &sid))
		{
			text = sid;
			LocalFree(sid);
		};

		CloseHandle(token);

		return text;
	};

	bool IsSidText(const std::wstring& sid)
	{
		if (!sid.starts_with(sid_prefix)
			|| sid.find_first_not_of(L"0123456789-", sid_prefix.size()) != std::wstring::npos)
			return false;

		PSID parsed = nullptr;

		if (!ConvertStringSidToSidW(sid.c_str(), &parsed))
			return false;

		LocalFree(parsed);

		return true;
	};

	std::wstring AccessList(const std::vector<std::pair<std::wstring, unsigned long>>& sidRights)
	{
		if (sidRights.empty())
			return { };

		std::wstring list = L"D:P";

		for (const auto& [sid, rights] : sidRights)
		{
			if (!IsSidText(sid))
				return { };

			wchar_t mask[sddl_mask_digits]{ };
			swprintf_s(mask, L"0x%lX", rights);
			list += std::wstring(L"(A;;") + mask + L";;;" + sid + L")";
		};

		return list;
	};

	std::wstring UserOnlyList()
	{
		const std::wstring sid = CurrentUserSid();

		return sid.empty() ? std::wstring() : AccessList({ { sid, FILE_ALL_ACCESS } });
	};

	struct ListedAccess::State final
	{
		~State()
		{
			LocalFree(descriptor);
		};

		PSECURITY_DESCRIPTOR descriptor = nullptr;
		SECURITY_ATTRIBUTES attributes{ sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE };
	};

	ListedAccess::ListedAccess(const std::wstring& sddl) :
		m_state(std::make_unique<State>())
	{
		if (sddl.empty() || !ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &m_state->descriptor, nullptr))
			return;

		m_state->attributes.lpSecurityDescriptor = m_state->descriptor;
	};

	ListedAccess::~ListedAccess() = default;

	void* ListedAccess::Attributes()
	{
		return m_state->descriptor != nullptr ? &m_state->attributes : nullptr;
	};

	void* ListedAccess::Descriptor()
	{
		return m_state->descriptor;
	};

	bool SetAccessList(
		const std::filesystem::path& item,
		const std::wstring& sddl)
	{
		ListedAccess access(sddl);
		BOOL present = FALSE;
		BOOL defaulted = FALSE;
		PACL list = nullptr;

		if (access.Descriptor() == nullptr || !GetSecurityDescriptorDacl(access.Descriptor(), &present, &list, &defaulted) || !present)
			return false;

		std::wstring path = item.wstring();

		return SetNamedSecurityInfoW(
			path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, list, nullptr) == ERROR_SUCCESS;
	};

	bool GrantAccess(
		const std::filesystem::path& item,
		const std::wstring& sid,
		unsigned long rights)
	{
		PSID parsed = nullptr;

		if (!ConvertStringSidToSidW(sid.c_str(), &parsed))
			return false;

		std::wstring path = item.wstring();
		PACL current = nullptr;
		PSECURITY_DESCRIPTOR descriptor = nullptr;
		bool granted = false;

		if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &current, nullptr, &descriptor) == ERROR_SUCCESS)
		{
			EXPLICIT_ACCESSW entry{ };
			entry.grfAccessPermissions = rights;
			entry.grfAccessMode = SET_ACCESS;
			entry.grfInheritance = NO_INHERITANCE;
			entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
			entry.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
			entry.Trustee.ptstrName = (LPWSTR)parsed;

			PACL updated = nullptr;

			if (SetEntriesInAclW(1, &entry, current, &updated) == ERROR_SUCCESS)
			{
				granted = SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, updated, nullptr) == ERROR_SUCCESS;
				LocalFree(updated);
			};
		};

		LocalFree(descriptor);
		LocalFree(parsed);

		return granted;
	};

	std::string Seal(const std::string& text)
	{
		if (text.empty())
			return { };

		DATA_BLOB plain{ (DWORD)text.size(), (BYTE*)text.data() };
		DATA_BLOB sealed{ };

		if (!CryptProtectData(&plain, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &sealed))
			return { };

		std::string result((const char*)sealed.pbData, sealed.cbData);
		LocalFree(sealed.pbData);

		return result;
	};

	std::string Unseal(const std::string& sealed)
	{
		if (sealed.empty())
			return { };

		DATA_BLOB protectedBlob{ (DWORD)sealed.size(), (BYTE*)sealed.data() };
		DATA_BLOB plain{ };

		if (!CryptUnprotectData(&protectedBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain))
			return { };

		std::string result((const char*)plain.pbData, plain.cbData);
		SecureZeroMemory(plain.pbData, plain.cbData);
		LocalFree(plain.pbData);

		return result;
	};

	namespace
	{
		bool WriteSecured(
			const std::filesystem::path& file,
			const std::string& text,
			bool flush,
			SECURITY_ATTRIBUTES* attributes)
		{
			const HANDLE handle = CreateFileW(
				file.c_str(), GENERIC_WRITE, 0, attributes, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

			if (handle == INVALID_HANDLE_VALUE)
				return false;

			DWORD written = 0;
			const bool whole = WriteFile(handle, text.data(), (DWORD)text.size(), &written, nullptr)
				&& written == text.size()
				&& (!flush || FlushFileBuffers(handle));

			CloseHandle(handle);

			return whole;
		};

		bool ReplaceUnderReaders(
			const std::filesystem::path& partial,
			const std::filesystem::path& file)
		{
			const HANDLE handle = CreateFileW(
				partial.c_str(),
				DELETE | SYNCHRONIZE,
				FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
				nullptr,
				OPEN_EXISTING,
				FILE_ATTRIBUTE_NORMAL,
				nullptr);

			if (handle == INVALID_HANDLE_VALUE)
				return false;

			const std::wstring target = std::filesystem::absolute(file).wstring();
			const size_t nameBytes = target.size() * sizeof(wchar_t);
			std::vector<std::byte> buffer(sizeof(FILE_RENAME_INFO) + nameBytes);
			FILE_RENAME_INFO* const info = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
			info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
			info->FileNameLength = static_cast<DWORD>(nameBytes);
			std::memcpy(info->FileName, target.data(), nameBytes);

			const bool renamed = SetFileInformationByHandle(handle, FileRenameInfoEx, info, static_cast<DWORD>(buffer.size()));
			CloseHandle(handle);

			return renamed;
		};
	};

	bool WriteWhole(
		const std::filesystem::path& file,
		const std::string& text,
		bool flush)
	{
		return WriteSecured(file, text, flush, nullptr);
	};

	bool AppendWhole(
		const std::filesystem::path& file,
		std::string_view text)
	{
		const HANDLE handle = CreateFileW(
			file.c_str(),
			FILE_APPEND_DATA,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr,
			OPEN_ALWAYS,
			FILE_ATTRIBUTE_NORMAL,
			nullptr);

		if (handle == INVALID_HANDLE_VALUE)
			return false;

		DWORD written = 0;
		const bool whole = WriteFile(handle, text.data(), (DWORD)text.size(), &written, nullptr)
			&& written == text.size();

		CloseHandle(handle);

		return whole;
	};

	bool WriteAtomic(
		const std::filesystem::path& file,
		const std::string& text,
		const AtomicWrite& how)
	{
		std::error_code code;

		if (how.makeFolder)
			std::filesystem::create_directories(file.parent_path(), code);

		std::filesystem::path partial = how.partial;

		if (partial.empty())
		{
			partial = file;
			partial += "." + std::to_string(GetCurrentProcessId()) + "." + std::to_string(GetCurrentThreadId()) + partial_extension;
		};

		ListedAccess access(how.userOnly ? UserOnlyList() : std::wstring());
		SECURITY_ATTRIBUTES* const attributes = (SECURITY_ATTRIBUTES*)access.Attributes();

		if (how.userOnly)
		{
			if (attributes == nullptr)
				return false;

			std::filesystem::remove(partial, code);
		};

		if (!WriteSecured(partial, text, how.flush, attributes))
		{
			std::filesystem::remove(partial, code);

			return false;
		};

		for (int attempt = 0; attempt < how.attempts; attempt++)
		{
			const DWORD flags = MOVEFILE_WRITE_THROUGH | (how.replace ? MOVEFILE_REPLACE_EXISTING : 0);

			bool moved = false;
			DWORD error = ERROR_SUCCESS;

			{
				const ReplaceHold hold(file.parent_path());

				moved = how.replace && ReplaceUnderReaders(partial, file);

				if (!moved)
				{
					moved = MoveFileExW(partial.c_str(), file.c_str(), flags);
					error = GetLastError();
				};
			};

			if (moved)
				return true;

			if (!how.replace && error == ERROR_ALREADY_EXISTS)
				break;

			if (attempt + 1 < how.attempts)
				std::this_thread::sleep_for(replace_retry);
		};

		std::filesystem::remove(partial, code);

		return false;
	};

	int64_t EpochSeconds(std::chrono::system_clock::time_point time)
	{
		return std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();
	};

	int64_t EpochMilliseconds(std::chrono::system_clock::time_point time)
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
	};

	ReplaceHold::ReplaceHold(const std::filesystem::path& folder)
	{
		std::error_code code;
		std::wstring name = std::filesystem::absolute(folder, code).lexically_normal().wstring();

		while (!name.empty() && (name.back() == L'\\' || name.back() == L'/'))
			name.pop_back();

		uint64_t hash = fnv_offset;

		for (const wchar_t each : name)
		{
			const uint16_t unit = static_cast<uint16_t>(std::towlower(each));

			hash = (hash ^ (unit & byte_mask)) * fnv_prime;
			hash = (hash ^ (unit >> byte_bits)) * fnv_prime;
		};

		std::wstring mutexName(replace_mutex_prefix);

		for (int nibble = hash_digits - 1; nibble >= 0; nibble--)
			mutexName += L"0123456789abcdef"[(hash >> (nibble * nibble_bits)) & nibble_mask];

		const HANDLE handle = CreateMutexW(nullptr, FALSE, mutexName.c_str());

		if (handle == nullptr)
			return;

		m_mutex = handle;

		const DWORD waited = WaitForSingleObject(handle, replace_hold_wait);
		m_taken = waited == WAIT_OBJECT_0 || waited == WAIT_ABANDONED;
	};

	ReplaceHold::~ReplaceHold()
	{
		if (m_mutex == nullptr)
			return;

		if (m_taken)
			ReleaseMutex(m_mutex);

		CloseHandle(m_mutex);
	};

	std::vector<std::filesystem::directory_entry> List(const std::filesystem::path& folder)
	{
		std::vector<std::filesystem::directory_entry> entries;
		std::error_code code;
		const ReplaceHold hold(folder);

		std::filesystem::directory_iterator each(folder.empty() ? std::filesystem::path(".") : folder, code);

		for (; !code && each != std::filesystem::directory_iterator(); each.increment(code))
			entries.push_back(*each);

		return entries;
	};

	std::optional<std::filesystem::file_time_type> WrittenAt(const std::filesystem::path& file)
	{
		std::error_code code;
		std::filesystem::file_time_type written = std::filesystem::last_write_time(file, code);

		if (!code)
			return written;

		const ReplaceHold hold(file.parent_path());
		written = std::filesystem::last_write_time(file, code);

		if (code)
			return std::nullopt;

		return written;
	};

	LockFile::LockFile(const std::filesystem::path& file)
	{
		const HANDLE handle = CreateFileW(
			file.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);

		if (handle != INVALID_HANDLE_VALUE)
			m_file = handle;
	};

	LockFile::LockFile(LockFile&& other) noexcept :
		m_file(std::exchange(other.m_file, nullptr))
	{
	};

	LockFile& LockFile::operator=(LockFile&& other) noexcept
	{
		std::swap(m_file, other.m_file);

		return *this;
	};

	LockFile::~LockFile()
	{
		if (m_file != nullptr)
			CloseHandle(m_file);
	};
};
