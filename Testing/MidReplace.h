#pragma once

#include "Files.h"

#include <chrono>
#include <filesystem>
#include <latch>
#include <thread>


namespace Loom::Testing
{
	/**
	* Loom::Testing::MidReplace
	* - Puts the file in the state a writer leaves it in for a moment while it replaces it: gone from the folder, the
	*   folder's ReplaceHold held on another thread, and back a little later
	*/
	struct MidReplace final
	{
		explicit MidReplace(const std::filesystem::path& file) :
			m_writer([this, file]()
				{
					const Files::ReplaceHold hold(file.parent_path());
					std::filesystem::path aside = file;
					aside += ".aside";

					std::filesystem::rename(file, aside);
					m_gone.count_down();
					std::this_thread::sleep_for(gone_for);
					std::filesystem::rename(aside, file);
				})
		{
			m_gone.wait();
		};

		~MidReplace()
		{
			m_writer.join();
		};

		MidReplace(const MidReplace&) = delete;
		MidReplace& operator=(const MidReplace&) = delete;

	private:
		static constexpr std::chrono::milliseconds gone_for{ 60 };

		std::latch m_gone{ 1 };
		std::thread m_writer;
	};
};
