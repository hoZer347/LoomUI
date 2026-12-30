#pragma once

#include "Testing/Load.h"

#include <chrono>
#include <cstdlib>
#include <functional>
#include <thread>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

namespace Loom::Testing
{
	namespace TaskJobDetail
	{
		constexpr auto job_limit = std::chrono::seconds(2) * load_slack;
		constexpr auto job_step = std::chrono::milliseconds(20);
		constexpr const char* task_variable = "CORRIN_DEMO_FOLDER";
	};

	inline bool InAnyJob()
	{
		BOOL inJob = FALSE;

		return IsProcessInJob(GetCurrentProcess(), nullptr, &inJob) && inJob;
	};

	inline bool InTask()
	{
		const char* const folder = std::getenv(TaskJobDetail::task_variable);

		return folder != nullptr && *folder != 0;
	};

	// The task's host moves a run into the task's job a moment after it starts, and a job the run made before that refuses its later children with Access is denied.
	inline bool AwaitTaskJob(
		bool inTask,
		const std::function<bool()>& inJob = InAnyJob,
		std::chrono::milliseconds limit = std::chrono::duration_cast<std::chrono::milliseconds>(TaskJobDetail::job_limit))
	{
		if (!inTask)
			return true;

		const auto end = std::chrono::steady_clock::now() + limit;

		while (!inJob())
		{
			if (std::chrono::steady_clock::now() >= end)
				return false;

			std::this_thread::sleep_for(TaskJobDetail::job_step);
		};

		return true;
	};
};
