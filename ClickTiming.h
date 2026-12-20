#pragma once

#include "ImGuiItemHooks.h"
#include "imgui.h"
#include "imgui_internal.h"

#include <filesystem>
#include <string>
#include <vector>


namespace Loom
{
	/**
	* Loom::ClickTiming
	* - Clicks the item with a given label once, the way a user would, and times every frame around the click,
	*   for a hidden run that measures what a click costs
	* - The label is the item's visible text, or its whole ImGui label when it holds ##; the first enabled match
	*   in a frame is the one clicked
	* - Listen makes it the current context's item listener. Each frame then runs Begin, Feed before every
	*   NewFrame and End, with the time in seconds handed in
	* - The pointer sits on the item while it is seen. Once the item has kept its place for settleFrames the
	*   button goes down, holdFrames later it comes up, and tailFrames after that the run is Done. A run that
	*   has not pressed within limitFrames is Done too, with Clicked false
	* - Write saves one line per frame: its number, its milliseconds and press or release on those two frames
	*/
	struct ClickTiming final : ImGuiItemListener
	{
		struct Options final
		{
			std::string label;
			int settleFrames = 30;
			int holdFrames = 4;
			int tailFrames = 120;
			int limitFrames = 3600;
		};

		static constexpr int no_frame = -1;

		explicit ClickTiming(const Options& options);

		void Listen();

		void Begin(double now);
		void Feed();
		void End(double now);

		bool Done() const;

		// Whether the button went down, which it only does over an item the pointer hovers: never a covered one.
		bool Clicked() const;
		int PressFrame() const;
		int ReleaseFrame() const;
		const std::vector<double>& Milliseconds() const;

		bool Write(const std::filesystem::path& file) const;

		void ItemAdded(
			ImGuiID id,
			const ImRect& rect) override;
		void ItemLabelled(
			ImGuiID id,
			const char* label) override;

	private:
		bool Matches(const char* label) const;

		const Options m_options;
		std::vector<double> m_milliseconds;
		ImRect m_added{ };
		ImRect m_seen{ };
		ImRect m_target{ };
		ImGuiID m_addedId = 0;
		ImGuiID m_seenId = 0;
		ImGuiID m_targetId = 0;
		double m_begun = 0.0;
		int m_still = 0;
		int m_pressFrame = no_frame;
		int m_releaseFrame = no_frame;
		bool m_found = false;
		bool m_pointing = false;
		bool m_down = false;
		bool m_pending = false;
	};
};
