#pragma once

#include "ConsoleProcesses.h"
#include "LoomProcess.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <map>
#include <string>
#include <thread>
#include <vector>


namespace Loom
{
	// Writes one line to a file for each console window (ConsoleWindowClass) and Windows Terminal window
	// (CASCADIA_HOSTING_WINDOW_CLASS) that appears on the desktop, and another each time a hidden one is shown again.
	// It names the process that owns the window and every console client, so a window that flashed can be traced to
	// what opened it. It only reads: it never hides, moves, closes, focuses or otherwise touches a window or a
	// process. It has one thread, asleep in its message loop until a window event arrives, with a timer only while
	// a window is being resolved or waits to be written.
	class Process::ConsoleRecord final
	{
	public:
		struct Limits
		{
			// At this size the file becomes the same name plus ".old", replacing the last one.
			uintmax_t cap = 1024 * 1024;

			// A window that stays open is written after this long, so a crash loses little.
			std::chrono::milliseconds open{ 30000 };

			// Clients are looked for on each retry until found or this long after the window appeared.
			std::chrono::milliseconds resolve{ 3000 };
			std::chrono::milliseconds retry{ 50 };
		};

		// Records the windows of the desktop (the calling thread's when null) to the file.
		explicit ConsoleRecord(
			std::filesystem::path file,
			void* desktop = nullptr);
		ConsoleRecord(
			std::filesystem::path file,
			void* desktop,
			Limits limits);
		~ConsoleRecord();

		ConsoleRecord(const ConsoleRecord&) = delete;
		ConsoleRecord& operator=(const ConsoleRecord&) = delete;

	private:
		struct Tracked
		{
			std::string stamp;
			std::string windowClass;
			std::string title;
			uint64_t seen = 0;
			uint64_t visibleSince = 0;
			int64_t visibleMs = 0;
			bool everVisible = false;
			bool ownerRead = false;
			bool resolved = false;
			bool written = false;
			Console::Facts owner;
			std::vector<Console::Facts> clients;
		};

		void Watch(
			void* desktop,
			std::promise<unsigned long> ready);
		void Begin(void* window);
		void Shown(void* window);
		void Hidden(void* window);
		void Destroyed(void* window);
		void Resolve(
			void* window,
			Tracked& tracked);
		void Write(
			Tracked& tracked,
			const std::string& state);
		void Tick();
		void Arm();

		static void __stdcall OnEvent(
			void* hook,
			unsigned long event,
			void* window,
			long object,
			long child,
			unsigned long thread,
			unsigned long time);

		std::filesystem::path m_file;
		Limits m_limits;
		unsigned long m_thread = 0;
		uintptr_t m_timer = 0;
		std::map<void*, Tracked> m_windows;
		std::thread m_watcher;
	};
};
