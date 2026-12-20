#include "ClickTiming.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string_view>


namespace Loom
{
	namespace
	{
		constexpr double milliseconds_per_second = 1000.0;
		constexpr const char* hidden_mark = "##";
		constexpr const char* line_format = "%d\t%.3f%s\n";
		constexpr const char* press_mark = "\tpress";
		constexpr const char* release_mark = "\trelease";
		constexpr size_t line_capacity = 64;

		bool Same(
			const ImRect& first,
			const ImRect& second)
		{
			return first.Min.x == second.Min.x
				&& first.Min.y == second.Min.y
				&& first.Max.x == second.Max.x
				&& first.Max.y == second.Max.y;
		};
	};

	ClickTiming::ClickTiming(const Options& options)
		: m_options(options)
	{
	};

	void ClickTiming::Listen()
	{
		ImGuiContext& context = *ImGui::GetCurrentContext();
		context.TestEngine = this;
		context.TestEngineHookItems = true;
		context.IO.ConfigInputTrickleEventQueue = false;
	};

	void ClickTiming::Begin(const double now)
	{
		const int frame = (int)m_milliseconds.size();

		m_begun = now;
		m_found = false;

		if (m_pressFrame == no_frame)
		{
			if (!m_pointing
				|| m_still < m_options.settleFrames
				|| ImGui::GetCurrentContext()->HoveredId != m_targetId)
				return;

			m_pressFrame = frame;
			m_down = true;
			m_pending = true;
		}
		else if (m_releaseFrame == no_frame && frame - m_pressFrame >= m_options.holdFrames)
		{
			m_releaseFrame = frame;
			m_down = false;
			m_pending = true;
		};
	};

	void ClickTiming::Feed()
	{
		if (!m_pointing)
			return;

		ImGuiIO& io = ImGui::GetIO();
		const ImVec2 centre = m_target.GetCenter();

		io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
		io.AddMousePosEvent(centre.x, centre.y);

		if (!m_pending)
			return;

		io.AddMouseButtonEvent(ImGuiMouseButton_Left, m_down);
		m_pending = false;
	};

	void ClickTiming::End(const double now)
	{
		m_milliseconds.push_back((now - m_begun) * milliseconds_per_second);

		if (m_pressFrame != no_frame)
			return;

		if (!m_found)
		{
			m_pointing = false;
			m_still = 0;

			return;
		};

		m_still = m_pointing && m_seenId == m_targetId && Same(m_seen, m_target) ? m_still + 1 : 0;
		m_target = m_seen;
		m_targetId = m_seenId;
		m_pointing = true;
	};

	bool ClickTiming::Done() const
	{
		const int frames = (int)m_milliseconds.size();

		if (m_releaseFrame != no_frame)
			return frames - 1 - m_releaseFrame >= m_options.tailFrames;

		return m_pressFrame == no_frame && frames >= m_options.limitFrames;
	};

	bool ClickTiming::Clicked() const { return m_pressFrame != no_frame; };
	int ClickTiming::PressFrame() const { return m_pressFrame; };
	int ClickTiming::ReleaseFrame() const { return m_releaseFrame; };
	const std::vector<double>& ClickTiming::Milliseconds() const { return m_milliseconds; };

	bool ClickTiming::Write(const std::filesystem::path& file) const
	{
		std::ofstream out(file, std::ios::binary);

		for (int frame = 0; frame < (int)m_milliseconds.size(); ++frame)
		{
			char line[line_capacity];
			std::snprintf(
				line,
				sizeof(line),
				line_format,
				frame,
				m_milliseconds[frame],
				frame == m_pressFrame ? press_mark : frame == m_releaseFrame ? release_mark : "");
			out << line;
		};

		out.flush();

		return out.good();
	};

	void ClickTiming::ItemAdded(
		const ImGuiID id,
		const ImRect& rect)
	{
		m_addedId = id;
		m_added = rect;
	};

	void ClickTiming::ItemLabelled(
		const ImGuiID id,
		const char* const label)
	{
		if (m_found
			|| id != m_addedId
			|| !Matches(label)
			|| (ImGui::GetCurrentContext()->LastItemData.ItemFlags & ImGuiItemFlags_Disabled) != 0)
			return;

		m_found = true;
		m_seen = m_added;
		m_seenId = id;
	};

	bool ClickTiming::Matches(const char* const label) const
	{
		if (label == nullptr)
			return false;

		const std::string_view whole = label;

		if (m_options.label.find(hidden_mark) != std::string::npos)
			return whole == m_options.label;

		return whole.substr(0, whole.find(hidden_mark)) == m_options.label;
	};
};
