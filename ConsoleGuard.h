#pragma once

#include "LoomProcess.h"

#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>


namespace Loom
{
	class Process::ConsoleGuard final
	{
	public:
		// Hides what the job's processes open, and what any process of the same launch opens outside the job.
		// The launch is given as marker, and a launch made from a process inside the job is learned from its
		// members. A marker whose launcher is outside the job is never learned. A contained process outside the
		// job joins it, or is kept to be ended. shown claims processes a user is meant to see. log gets one
		// line for each process adopted and each window hidden, from any thread.
		explicit ConsoleGuard(
			void* job,
			void* desktop = nullptr,
			std::function<bool(unsigned long process)> shown = { },
			std::function<void(const std::string& line)> log = { },
			std::optional<Process::Marker> marker = std::nullopt);
		~ConsoleGuard();

		// Ends the contained processes of its launches that are not in the job or could not join it, and every
		// other contained process still running. Stops adopting. Safe to call again, and the destructor does.
		void End();

		ConsoleGuard(const ConsoleGuard&) = delete;
		ConsoleGuard& operator=(const ConsoleGuard&) = delete;

	private:
		struct Held
		{
			void* terminal;
			unsigned long long since;
			bool focused;
		};

		struct Concealed
		{
			void* window;
			bool terminal;
		};

		struct Standing
		{
			bool ours;
			bool claimed;
		};

		struct Escapee
		{
			unsigned long id;
			void* handle;
			int64_t start;
			bool adopted;
		};

		struct Marked
		{
			unsigned long id;
			int64_t created;
			Process::Marker marker;
		};

		using Seen = std::pair<unsigned long, int64_t>;

		struct Pseudos
		{
			int count = 0;
			int ours = 0;
			int claimed = 0;
		};

		struct Link
		{
			bool linked;
			bool claimed;
			bool foreign;
		};

		void Watch(void* desktop, std::promise<unsigned long> ready);
		void Hide(void* window);
		void Hold(void* window);
		void Conceal(void* window, bool terminal);
		bool ConcealEscaped(void* window);
		void Sweep();
		void Adopt();
		void Learn();
		void Refresh();
		std::vector<Marked> LearnedProcesses() const;
		std::optional<Process::Marker> Cached(void* process);
		bool Learned(const Process::Marker& marker) const;
		bool Member(void* process) const;
		bool MemberId(unsigned long id) const;
		bool Escaped(void* process, Process::Marker& marker);
		std::string Describe(unsigned long id) const;
		void Note(const std::string& line) const;
		void Settle();
		void Release(void* terminal, bool show);
		void Foreground(void* window);
		bool Holding(void* terminal) const;
		bool Owns(void* window) const;
		Standing Judge(
			void* window,
			const std::unordered_map<unsigned long, unsigned long>& parents) const;
		bool SpawnedRecently() const;
		bool Handoff(void* window) const;
		Pseudos Scan(void* terminal) const;
		std::vector<unsigned long> Clients(void* window) const;
		Link Inspect(void* terminal) const;
		bool Hidable(void* terminal) const;

		static void __stdcall OnEvent(
			void* hook,
			unsigned long event,
			void* window,
			long object,
			long child,
			unsigned long thread,
			unsigned long time);

		void* m_job;
		std::function<bool(unsigned long process)> m_shown;
		std::function<void(const std::string&)> m_log;
		mutable std::mutex m_logMutex;
		mutable std::mutex m_mutex;
		std::mutex m_adoptMutex;
		mutable std::mutex m_seenMutex;
		std::map<Seen, std::optional<Process::Marker>> m_seen;
		std::vector<Process::Marker> m_markers;
		std::vector<Escapee> m_escapees;
		bool m_ended = false;
		unsigned m_tick = 0;
		unsigned long m_thread = 0;
		void* m_foreground = nullptr;
		std::vector<Held> m_held;
		std::vector<Concealed> m_hidden;
		std::thread m_watcher;
	};
};
