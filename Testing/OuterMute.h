#pragma once

#include "AudioGuard.h"
#include "Testing/Load.h"

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

namespace Loom::Testing
{
	namespace OuterMuteDetail
	{
		constexpr DWORD probe_play_ms = 60000;
		constexpr auto session_limit = std::chrono::seconds(10) * load_slack;
		constexpr auto mute_limit = std::chrono::milliseconds(1100) * load_slack;
		constexpr auto probe_step = std::chrono::milliseconds(50);

		template <typename Condition>
		bool Within(std::chrono::milliseconds limit, const Condition& condition)
		{
			const auto end = std::chrono::steady_clock::now() + limit;

			while (!condition())
			{
				if (std::chrono::steady_clock::now() >= end)
					return false;

				std::this_thread::sleep_for(probe_step);
			}

			return true;
		};

		inline bool Probe(const std::filesystem::path& player, void* job)
		{
			std::wstring command = L"\"" + player.wstring() + L"\" " + std::to_wstring(probe_play_ms);
			STARTUPINFOW startup{ };
			startup.cb = sizeof(startup);
			PROCESS_INFORMATION information{ };

			if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup, &information))
				return false;

			const DWORD pid = information.dwProcessId;
			bool muted = false;

			if (job == nullptr || AssignProcessToJobObject(job, information.hProcess))
			{
				ResumeThread(information.hThread);

				if (Within(session_limit, [pid]() { return Process::AudioGuard::Muted(pid).has_value(); }))
					muted = Within(mute_limit, [pid]() { return Process::AudioGuard::Muted(pid).value_or(false); });
			}

			TerminateProcess(information.hProcess, 1);
			WaitForSingleObject(information.hProcess, INFINITE);
			CloseHandle(information.hThread);
			CloseHandle(information.hProcess);

			return muted;
		};
	};

	// True when something outside this process, such as a Corrin Code task's host, mutes the player.
	inline bool MutedFromOutside(const std::filesystem::path& player, void* job = nullptr)
	{
		if (job != nullptr)
			return OuterMuteDetail::Probe(player, job);

		static const bool muted = OuterMuteDetail::Probe(player, nullptr);

		return muted;
	};
};
