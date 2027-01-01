#pragma once

#include "LoomProcess.h"

#include <functional>
#include <optional>
#include <thread>


namespace Loom
{
	/**
	* Loom::Process::AudioGuard
	* - Mutes the audio sessions of every process the owns callback names, except those the
	*   exempt callback names (which always wins), and never touches system volume, endpoint
	*   volume or other processes. Membership of a job is not used: a packaged shell starts its
	*   children outside the caller's job.
	* - Every host and the app may each run one with the same callbacks: they agree on what is
	*   owned, share one ledger entry per session and need no leader
	* - A mute is undone when its process exits, its session ends or the process turns exempt,
	*   and is kept in a ledger file (with the process's start time) so a later guard undoes
	*   what a crash left muted and carries on with what a guard that left kept muted
	* - Destroying the guard makes one last pass, then leaves every process that still lives
	*   muted with its ledger entry, for another or a later guard
	* - It wakes at once for a new or changed audio device, polls otherwise, and recovers
	*   when the audio service restarts
	*/
	class Process::AudioGuard final
	{
	public:
		explicit AudioGuard(
			std::function<bool(unsigned long process)> owns,
			std::function<bool(unsigned long process)> exempt = { });
		~AudioGuard();

		AudioGuard(const AudioGuard&) = delete;
		AudioGuard& operator=(const AudioGuard&) = delete;

		// Whether every audio session of the process is muted, or nothing when it has none.
		static std::optional<bool> Muted(unsigned long pid);

	private:
		void Run();

		std::function<bool(unsigned long process)> m_owns;
		std::function<bool(unsigned long process)> m_exempt;
		void* m_stop;
		std::thread m_worker;
	};
};
