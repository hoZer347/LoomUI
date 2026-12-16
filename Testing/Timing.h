#pragma once

#include <algorithm>
#include <chrono>
#include <functional>
#include <limits>
#include <vector>


namespace Loom::Testing
{
	/**
	* Loom::Testing timing
	* - CheapestMs runs each call once a round, in turn, and gives each one's
	*   cheapest time in milliseconds, so other work on the machine stalling a
	*   call never counts as its cost
	*/
	inline std::vector<double> CheapestMs(
		const std::vector<std::function<void()>>& calls,
		int rounds)
	{
		std::vector<double> cheapest(calls.size(), std::numeric_limits<double>::max());

		for (int round = 0; round < rounds; ++round)
			for (size_t index = 0; index < calls.size(); ++index)
			{
				const auto begin = std::chrono::steady_clock::now();
				calls[index]();
				cheapest[index] = std::min(cheapest[index], std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
			};

		return cheapest;
	};
};
