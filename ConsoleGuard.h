#pragma once

#include "LoomProcess.h"

#include <functional>
#include <future>
#include <thread>
#include <unordered_map>
#include <vector>


namespace Loom
{
	class Process::ConsoleGuard final
	{
	public:
		explicit ConsoleGuard(void* job, void* desktop = nullptr, std::function<bool(unsigned long process)> shown = { });
		~ConsoleGuard();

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
		unsigned long m_thread = 0;
		void* m_foreground = nullptr;
		std::vector<Held> m_held;
		std::vector<Concealed> m_hidden;
		std::thread m_watcher;
	};
};
