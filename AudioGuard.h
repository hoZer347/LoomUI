#pragma once

#include "LoomProcess.h"

#include <functional>
#include <optional>
#include <thread>


namespace Loom
{
	/**
	* Loom::Process::AudioGuard
	* - Mutes the audio sessions of every process in a job, except those the exempt callback
	*   names, and never touches system volume, endpoint volume or other processes
	* - Each mute is undone when its process exits, its session ends or the guard is destroyed,
	*   and is kept in a ledger file so a later guard undoes what a crash left muted
	*/
	class Process::AudioGuard final
	{
	public:
		explicit AudioGuard(void* job, std::function<bool(unsigned long process)> exempt = { });
		~AudioGuard();

		AudioGuard(const AudioGuard&) = delete;
		AudioGuard& operator=(const AudioGuard&) = delete;

		// Whether every audio session of the process is muted, or nothing when it has none.
		static std::optional<bool> Muted(unsigned long pid);

	private:
		void Run();

		void* m_job;
		std::function<bool(unsigned long process)> m_exempt;
		void* m_stop;
		std::thread m_worker;
	};
};
