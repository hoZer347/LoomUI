#include "doctest.h"

#include "AudioGuard.h"
#include "Text.h"
#include "Testing/Load.h"
#include "Testing/OuterMute.h"
#include "Testing/TempFolder.h"
#include "Tests/Helpers/WmiLaunch.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

using Loom::Testing::load_slack;

extern std::filesystem::path test_executable;

namespace
{
	using Microsoft::WRL::ComPtr;
	using Guard = Loom::Process::AudioGuard;

	constexpr const wchar_t* player_name = L"Silent Player.exe";
	constexpr const wchar_t* local_app_data = L"LOCALAPPDATA";
	constexpr const wchar_t* ledger_relative = L"Corrin Code\\audio-mutes.json";
	constexpr const wchar_t* crashed_player_name = L"Crashed Player.exe";
	constexpr const char* crash_session = "left by a crash";
	constexpr const wchar_t* raced_player_name = L"Raced Player.exe";
	constexpr int race_rounds = 5;
	constexpr int64_t other_start = 1;
	constexpr DWORD long_play_ms = 60000;
	constexpr DWORD short_play_ms = 4000;
	constexpr DWORD probe_play_ms = 300;
	constexpr DWORD audio_error = 3;
	constexpr const wchar_t* go_event_prefix = L"Local\\LoomUIAudioGuardTestGo.";
	constexpr DWORD player_access = PROCESS_SET_QUOTA | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE;
	constexpr auto wait_limit = std::chrono::seconds(10) * load_slack;
	constexpr auto hold_time = std::chrono::milliseconds(2500);
	constexpr auto poll_step = std::chrono::milliseconds(50);

	std::filesystem::path BuiltPlayer()
	{
		return test_executable.parent_path() / player_name;
	};

	// Played from the temp folder: a running Corrin Code mutes what WMI starts from a worktree.
	const std::filesystem::path& PlayerPath()
	{
		static const Loom::Testing::TempFolder staged{ "Loom UI AudioGuard Player " };
		static const std::filesystem::path path = []()
		{
			const std::filesystem::path copy = staged.folder / player_name;

			std::filesystem::copy_file(BuiltPlayer(), copy);

			return copy;
		}();

		return path;
	};

	std::function<bool(unsigned long)> InJob(HANDLE job)
	{
		return [job](unsigned long process)
		{
			const HANDLE opened = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
			BOOL inside = FALSE;

			if (opened == nullptr)
				return false;

			const bool read = IsProcessInJob(opened, job, &inside) != FALSE;

			CloseHandle(opened);

			return read && inside != FALSE;
		};
	};

	std::function<bool(unsigned long)> Only(DWORD pid)
	{
		return [pid](unsigned long process) { return process == pid; };
	};

	bool Nothing(unsigned long)
	{
		return false;
	};

	bool WaitFor(const std::function<bool()>& condition)
	{
		const auto end = std::chrono::steady_clock::now() + wait_limit;

		while (std::chrono::steady_clock::now() < end)
		{
			if (condition())
				return true;

			std::this_thread::sleep_for(poll_step);
		}

		return condition();
	};

	bool HoldsFor(const std::function<bool()>& condition)
	{
		const auto end = std::chrono::steady_clock::now() + hold_time;

		while (std::chrono::steady_clock::now() < end)
		{
			if (!condition())
				return false;

			std::this_thread::sleep_for(poll_step);
		}

		return true;
	};

	// The path the guard itself records for a process.
	std::filesystem::path ImagePath(HANDLE process)
	{
		std::wstring path(MAX_PATH, L'\0');
		DWORD size = static_cast<DWORD>(path.size());

		path.resize(QueryFullProcessImageNameW(process, 0, path.data(), &size) ? size : 0);

		return path;
	};

	struct ComScope final
	{
		ComScope() : m_result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) { };
		~ComScope() { if (SUCCEEDED(m_result)) CoUninitialize(); };

		ComScope(const ComScope&) = delete;
		ComScope& operator=(const ComScope&) = delete;

	private:
		HRESULT m_result;
	};

	// Mutes the process's sessions on the default render device, as a crashed guard leaves them, or unmutes them.
	bool MuteByHand(
		DWORD pid,
		bool mute = true)
	{
		const ComScope com;
		ComPtr<IMMDeviceEnumerator> enumerator;
		ComPtr<IMMDevice> device;
		ComPtr<IAudioSessionManager2> manager;
		ComPtr<IAudioSessionEnumerator> sessions;
		int count = 0;
		bool muted = false;

		if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))
			|| FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))
			|| FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)manager.GetAddressOf()))
			|| FAILED(manager->GetSessionEnumerator(&sessions))
			|| FAILED(sessions->GetCount(&count)))
			return false;

		for (int index = 0; index < count; ++index)
		{
			ComPtr<IAudioSessionControl> control;
			ComPtr<IAudioSessionControl2> detail;
			ComPtr<ISimpleAudioVolume> volume;
			DWORD owner = 0;

			if (SUCCEEDED(sessions->GetSession(index, &control))
				&& SUCCEEDED(control.As(&detail))
				&& SUCCEEDED(detail->GetProcessId(&owner))
				&& owner == pid
				&& SUCCEEDED(control.As(&volume)))
				muted = SUCCEEDED(volume->SetMute(mute, nullptr)) || muted;
		}

		return muted;
	};

	bool SameFile(const std::filesystem::path& first, const std::filesystem::path& second)
	{
		std::error_code error;

		return std::filesystem::equivalent(first, second, error);
	};

	struct Player final
	{
		Player(DWORD duration, HANDLE job, const std::filesystem::path& exe = PlayerPath())
		{
			static std::atomic<unsigned> counter = 0;

			const std::wstring event = std::wstring(go_event_prefix) + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(counter++);

			go = CreateEventW(nullptr, TRUE, FALSE, event.c_str());

			if (go == nullptr)
				return;

			const std::wstring command = L"\"" + exe.wstring() + L"\" " + std::to_wstring(duration) + L" " + event;
			const DWORD started = Loom::Testing::StartThroughWmi(command);
			const HANDLE opened = started != 0 ? OpenProcess(player_access, FALSE, started) : nullptr;

			if (opened == nullptr)
				return;

			if (!SameFile(ImagePath(opened), exe)
				|| (job != nullptr && !AssignProcessToJobObject(job, opened))
				|| !SetEvent(go))
			{
				TerminateProcess(opened, 1);
				CloseHandle(opened);
				return;
			}

			process = opened;
			pid = started;
		};

		~Player()
		{
			if (process != nullptr)
			{
				// A mute left on it would pass to the next player of the same exe.
				if (IsMuted())
					MuteByHand(pid, false);

				TerminateProcess(process, 1);
				WaitForSingleObject(process, INFINITE);
				CloseHandle(process);
			}

			if (go != nullptr)
				CloseHandle(go);
		};

		Player(const Player&) = delete;
		Player& operator=(const Player&) = delete;

		bool Started() const
		{
			return process != nullptr;
		};

		std::optional<DWORD> Wait() const
		{
			if (WaitForSingleObject(process, static_cast<DWORD>(std::chrono::milliseconds(wait_limit).count() + long_play_ms)) != WAIT_OBJECT_0)
				return std::nullopt;

			DWORD code = 0;
			GetExitCodeProcess(process, &code);

			return code;
		};

		bool HasSession() const
		{
			return Guard::Muted(pid).has_value();
		};

		bool IsMuted() const
		{
			return Guard::Muted(pid).value_or(false);
		};

		bool IsHeard() const
		{
			return !Guard::Muted(pid).value_or(true);
		};

		HANDLE process = nullptr;
		DWORD pid = 0;

	private:
		// Held for the player's life, so the event is still there whenever the player opens it.
		HANDLE go = nullptr;
	};

	// Points the ledger at a scratch folder, so the tests never read or write the real one.
	struct Scene final
	{
		Scene()
		{
			std::wstring saved(MAX_PATH, L'\0');
			const DWORD length = GetEnvironmentVariableW(local_app_data, saved.data(), static_cast<DWORD>(saved.size()));

			saved.resize(length < saved.size() ? length : 0);
			m_saved = saved;
			SetEnvironmentVariableW(local_app_data, folder.folder.c_str());
			job = CreateJobObjectW(nullptr, nullptr);
		};

		~Scene()
		{
			if (job != nullptr)
			{
				TerminateJobObject(job, 1);
				CloseHandle(job);
			}

			SetEnvironmentVariableW(local_app_data, m_saved.empty() ? nullptr : m_saved.c_str());
		};

		Scene(const Scene&) = delete;
		Scene& operator=(const Scene&) = delete;

		std::filesystem::path Ledger() const
		{
			return folder.folder / ledger_relative;
		};

		size_t LedgerEntries() const
		{
			std::ifstream stream(Ledger(), std::ios::binary);
			const nlohmann::json ledger = nlohmann::json::parse(stream, nullptr, false);

			return ledger.is_array() ? ledger.size() : 0;
		};

		void WriteLedger(
			const std::filesystem::path& exe,
			DWORD pid,
			std::optional<int64_t> start = std::nullopt) const
		{
			std::filesystem::create_directories(Ledger().parent_path());
			nlohmann::json entry = nlohmann::json::object();
			entry["exe"] = Loom::Text::Narrow(exe.wstring());
			entry["pid"] = pid;
			entry["session"] = crash_session;

			if (start.has_value())
				entry["start"] = *start;

			nlohmann::json ledger = nlohmann::json::array();
			ledger.push_back(entry);
			std::ofstream stream(Ledger(), std::ios::binary | std::ios::trunc);

			stream << ledger.dump();
		};

		Loom::Testing::TempFolder folder{ "Loom UI AudioGuard " };
		HANDLE job = nullptr;

	private:
		std::wstring m_saved;
	};

	// Silent Player needs a render device; a machine with none cannot run these tests.
	bool AudioAvailable()
	{
		REQUIRE(std::filesystem::exists(BuiltPlayer()));

		const Player probe(probe_play_ms, nullptr);

		return probe.Started() && probe.Wait().value_or(audio_error) != audio_error;
	};

	// The audio tests check a player is heard, which a mute from outside, as in a Corrin Code task, would defeat.
	bool HearableAudio()
	{
		if (!AudioAvailable())
		{
			MESSAGE("No audio device, so the AudioGuard tests are skipped.");
			return false;
		}

		static const bool muted = []()
		{
			const Player probe(long_play_ms, nullptr);

			return probe.Started()
				&& WaitFor([&probe]() { return probe.HasSession(); })
				&& !HoldsFor([&probe]() { return probe.IsHeard(); });
		}();

		if (muted)
		{
			MESSAGE("This process tree is muted from outside, as in a Corrin Code task, so this AudioGuard test is skipped.");
			return false;
		}

		return true;
	};
};

TEST_SUITE("AudioGuard")
{
	TEST_CASE("AudioGuard mutes a process it owns and leaves it muted when destroyed")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		REQUIRE(scene.job != nullptr);

		const Player player(long_play_ms, scene.job);
		REQUIRE(player.Started());

		{
			const Guard guard(InJob(scene.job));

			CHECK(WaitFor([&player]() { return player.IsMuted(); }));
			CHECK(std::filesystem::exists(scene.Ledger()));
		}

		CHECK(HoldsFor([&player]() { return player.IsMuted(); }));
		CHECK(scene.LedgerEntries() == 1);
	}

	TEST_CASE("AudioGuard mutes a process it owns that is in no job and leaves the same exe heard elsewhere")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		const Player owned(long_play_ms, nullptr);
		const Player other(long_play_ms, nullptr);
		REQUIRE(owned.Started());
		REQUIRE(other.Started());

		const Guard guard(Only(owned.pid));

		CHECK(WaitFor([&owned]() { return owned.IsMuted(); }));
		REQUIRE(WaitFor([&other]() { return other.HasSession(); }));
		CHECK(HoldsFor([&owned, &other]() { return owned.IsMuted() && other.IsHeard(); }));
	}

	TEST_CASE("AudioGuard keeps a process muted when another guard of it goes, and clears the mute once it ends")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		std::optional<Player> owned;
		owned.emplace(long_play_ms, nullptr);
		REQUIRE(owned->Started());

		std::optional<Guard> first;
		first.emplace(Only(owned->pid));
		REQUIRE(WaitFor([&owned]() { return owned->IsMuted(); }));

		const Guard second(Only(owned->pid));
		CHECK(HoldsFor([&owned]() { return owned->IsMuted(); }));
		CHECK(scene.LedgerEntries() == 1);

		first.reset();
		CHECK(HoldsFor([&owned]() { return owned->IsMuted(); }));

		owned.reset();
		CHECK(WaitFor([&scene]() { return !std::filesystem::exists(scene.Ledger()); }));

		const Player next(long_play_ms, nullptr);
		REQUIRE(next.Started());
		REQUIRE(WaitFor([&next]() { return next.HasSession(); }));
		CHECK(HoldsFor([&next]() { return next.IsHeard(); }));
	}

	TEST_CASE("AudioGuard takes over a live process an earlier guard muted")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		std::optional<Player> owned;
		owned.emplace(long_play_ms, nullptr);
		REQUIRE(owned->Started());

		{
			const Guard earlier(Only(owned->pid));
			REQUIRE(WaitFor([&owned]() { return owned->IsMuted(); }));
		}

		const Guard later(Nothing);
		CHECK(HoldsFor([&owned]() { return owned->IsMuted(); }));

		owned.reset();
		CHECK(WaitFor([&scene]() { return !std::filesystem::exists(scene.Ledger()); }));

		const Player next(long_play_ms, nullptr);
		REQUIRE(next.Started());
		REQUIRE(WaitFor([&next]() { return next.HasSession(); }));
		CHECK(HoldsFor([&next]() { return next.IsHeard(); }));
	}

	TEST_CASE("AudioGuard does not take a process for one in its ledger that had the same id")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		const Player reused(long_play_ms, nullptr);
		REQUIRE(reused.Started());
		REQUIRE(WaitFor([&reused]() { return reused.HasSession(); }));
		REQUIRE(MuteByHand(reused.pid));

		scene.WriteLedger(ImagePath(reused.process), reused.pid, other_start);

		const Guard guard(Nothing);

		CHECK(WaitFor([&reused]() { return reused.IsHeard(); }));
		CHECK(HoldsFor([&reused]() { return reused.IsHeard(); }));
	}

	TEST_CASE("AudioGuard gives the sound back to a process that becomes exempt after it was muted")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		const Player demo(long_play_ms, nullptr);
		REQUIRE(demo.Started());

		std::atomic<bool> registered = false;
		const Guard guard(
			Only(demo.pid),
			[&registered](unsigned long) { return registered.load(); });

		REQUIRE(WaitFor([&demo]() { return demo.IsMuted(); }));

		registered = true;
		CHECK(WaitFor([&demo]() { return demo.IsHeard(); }));
		CHECK(WaitFor([&scene]() { return !std::filesystem::exists(scene.Ledger()); }));

		registered = false;
		CHECK(HoldsFor([&demo]() { return demo.IsHeard(); }));
	}

	TEST_CASE("AudioGuard leaves processes outside its job and exempt ones heard")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		REQUIRE(scene.job != nullptr);

		const Player outside(long_play_ms, nullptr);
		const Player exempt(long_play_ms, scene.job);
		REQUIRE(outside.Started());
		REQUIRE(exempt.Started());

		const DWORD exemptPid = exempt.pid;
		const Guard guard(InJob(scene.job), [exemptPid](unsigned long process) { return process == exemptPid; });

		REQUIRE(WaitFor([&outside, &exempt]() { return outside.HasSession() && exempt.HasSession(); }));
		CHECK(HoldsFor([&outside]() { return outside.IsHeard(); }));
		CHECK(HoldsFor([&exempt]() { return exempt.IsHeard(); }));
	}

	TEST_CASE("AudioGuard does not leave a mute behind for the next run of the same exe")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		REQUIRE(scene.job != nullptr);

		const Guard guard(InJob(scene.job));
		{
			const Player first(short_play_ms, scene.job);
			REQUIRE(first.Started());
			CHECK(WaitFor([&first]() { return first.IsMuted(); }));
			CHECK(first.Wait().has_value());
		}

		CHECK(WaitFor([&scene]() { return !std::filesystem::exists(scene.Ledger()); }));

		const Player next(long_play_ms, nullptr);
		REQUIRE(next.Started());
		REQUIRE(WaitFor([&next]() { return next.HasSession(); }));
		CHECK(HoldsFor([&next]() { return next.IsHeard(); }));
	}

	TEST_CASE("AudioGuard undoes a mute a crashed guard left in its ledger")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		REQUIRE(scene.job != nullptr);

		const std::filesystem::path exe = scene.folder.folder / crashed_player_name;
		std::filesystem::copy_file(PlayerPath(), exe);

		DWORD crashed = 0;
		{
			const Player gone(probe_play_ms, nullptr, exe);
			REQUIRE(gone.Started());
			crashed = gone.pid;
			CHECK(gone.Wait().has_value());
		}

		const Player leftover(long_play_ms, nullptr, exe);
		REQUIRE(leftover.Started());
		REQUIRE(WaitFor([&leftover]() { return leftover.HasSession(); }));
		REQUIRE(MuteByHand(leftover.pid));
		REQUIRE(leftover.IsMuted());

		scene.WriteLedger(ImagePath(leftover.process), crashed);

		const Guard guard(InJob(scene.job));

		CHECK(WaitFor([&leftover]() { return leftover.IsHeard(); }));
		CHECK(WaitFor([&scene]() { return !std::filesystem::exists(scene.Ledger()); }));
	}

	TEST_CASE("AudioGuard keeps its mute off a same exe process outside its job started as its own ends")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		REQUIRE(scene.job != nullptr);

		const std::filesystem::path exe = scene.folder.folder / raced_player_name;
		std::filesystem::copy_file(PlayerPath(), exe);

		const Guard guard(InJob(scene.job));

		for (int round = 0; round < race_rounds; round++)
		{
			CAPTURE(round);

			std::optional<Player> guarded;
			guarded.emplace(long_play_ms, scene.job, exe);
			REQUIRE(guarded->Started());
			REQUIRE(WaitFor([&guarded]() { return guarded->IsMuted(); }));

			guarded.reset();

			const Player outside(long_play_ms, nullptr, exe);
			REQUIRE(outside.Started());
			REQUIRE(WaitFor([&outside]() { return outside.HasSession(); }));

			CHECK(WaitFor([&outside]() { return outside.IsHeard(); }));
			CHECK(HoldsFor([&outside]() { return outside.IsHeard(); }));
		}
	}

	TEST_CASE("AudioGuard leaves a mute the user sets on a process outside its job")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		REQUIRE(scene.job != nullptr);

		const Guard guard(InJob(scene.job));
		const Player guarded(long_play_ms, scene.job);
		REQUIRE(guarded.Started());
		REQUIRE(WaitFor([&guarded]() { return guarded.IsMuted(); }));

		const Player outside(long_play_ms, nullptr);
		REQUIRE(outside.Started());
		REQUIRE(WaitFor([&outside]() { return outside.IsHeard(); }));

		REQUIRE(MuteByHand(outside.pid));
		CHECK(HoldsFor([&outside]() { return outside.IsMuted(); }));
	}

	TEST_CASE("AudioGuard undoes a crashed guard's mute in every session of that exe")
	{
		if (!HearableAudio())
			return;

		const Scene scene;
		REQUIRE(scene.job != nullptr);

		const std::filesystem::path exe = scene.folder.folder / crashed_player_name;
		std::filesystem::copy_file(PlayerPath(), exe);

		DWORD crashed = 0;
		{
			const Player gone(probe_play_ms, nullptr, exe);
			REQUIRE(gone.Started());
			crashed = gone.pid;
			CHECK(gone.Wait().has_value());
		}

		const Player first(long_play_ms, nullptr, exe);
		const Player second(long_play_ms, nullptr, exe);
		REQUIRE(first.Started());
		REQUIRE(second.Started());
		REQUIRE(WaitFor([&first, &second]() { return first.HasSession() && second.HasSession(); }));
		REQUIRE(MuteByHand(first.pid));
		REQUIRE(MuteByHand(second.pid));

		scene.WriteLedger(ImagePath(first.process), crashed);

		const Guard guard(InJob(scene.job));

		CHECK(WaitFor([&first, &second]() { return first.IsHeard() && second.IsHeard(); }));
	}

	TEST_CASE("MutedFromOutside sees a guard muting the job its probe runs in")
	{
		if (!AudioAvailable())
			return;

		const Scene scene;
		REQUIRE(scene.job != nullptr);
		const Guard guard(InJob(scene.job));

		CHECK(Loom::Testing::MutedFromOutside(PlayerPath(), scene.job));
	}

	TEST_CASE("MutedFromOutside hears a probe nothing mutes")
	{
		if (!HearableAudio())
			return;

		if (Loom::Testing::MutedFromOutside(PlayerPath()))
		{
			MESSAGE("A guard outside this process mutes what it starts, as in a Corrin Code task, so this test is skipped.");
			return;
		}

		const Scene scene;
		REQUIRE(scene.job != nullptr);

		CHECK_FALSE(Loom::Testing::MutedFromOutside(PlayerPath(), scene.job));
	}
};
