#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <vector>

#include <Windows.h>
#include <aclapi.h>


namespace Loom::Testing
{
	// Whether the file's access list is cut off from its folder's and lets in the signed-in user alone.
	inline bool IsUserOnly(const std::filesystem::path& file)
	{
		constexpr DWORD lone_entry = 1;

		PACL list = nullptr;
		PSECURITY_DESCRIPTOR descriptor = nullptr;

		if (GetNamedSecurityInfoW(file.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &list, nullptr, &descriptor) != ERROR_SUCCESS)
			return false;

		const std::unique_ptr<void, decltype(&LocalFree)> ownedDescriptor(descriptor, &LocalFree);
		SECURITY_DESCRIPTOR_CONTROL control = 0;
		DWORD revision = 0;
		void* entry = nullptr;

		if (list == nullptr
			|| !GetSecurityDescriptorControl(descriptor, &control, &revision)
			|| (control & SE_DACL_PROTECTED) == 0
			|| list->AceCount != lone_entry
			|| !GetAce(list, 0, &entry))
			return false;

		const auto* allowed = (const ACCESS_ALLOWED_ACE*)entry;
		HANDLE token = nullptr;

		if (allowed->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
			return false;

		const std::unique_ptr<void, decltype(&CloseHandle)> ownedToken(token, &CloseHandle);
		DWORD size = 0;
		GetTokenInformation(token, TokenUser, nullptr, 0, &size);
		std::vector<std::byte> user(size);

		return size != 0
			&& GetTokenInformation(token, TokenUser, user.data(), size, &size)
			&& EqualSid((PSID)&allowed->SidStart, ((const TOKEN_USER*)user.data())->User.Sid);
	};
};
