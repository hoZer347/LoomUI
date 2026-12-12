#include "CodeFrames.h"

#include <algorithm>
#include <string>


namespace Loom
{
	using namespace TextLayout;

	namespace
	{
		constexpr double copied_seconds = 1.2;
		constexpr float wheel_columns = 4;
		constexpr float follow_speed = 600;

		// The frame a test picks, by number, one past its index; zero for none.
		template<typename Test>
		uint32_t FrameWhere(
			const Layout& layout,
			Test test)
		{
			const auto found = std::ranges::find_if(layout.frames, test);

			return found == layout.frames.end() ? 0 : (uint32_t)(found - layout.frames.begin()) + 1;
		};
	};

	void CodeFrames::Fit(const Layout& layout)
	{
		m_scrolls.resize(layout.frames.size(), 0);

		for (size_t index = 0; index < layout.frames.size(); index++)
			m_scrolls[index] = std::clamp(m_scrolls[index], 0.0f, layout.frames[index].MaxScroll());

		if (m_dragging > layout.frames.size())
			m_dragging = 0;

		if (m_hotCopy > layout.frames.size())
			m_hotCopy = 0;
	};

	void CodeFrames::ScrollTo(
		const Layout& layout,
		uint32_t frame,
		float scroll)
	{
		if (frame == 0 || frame > layout.frames.size())
			return;

		Fit(layout);
		m_scrolls[frame - 1] = std::clamp(scroll, 0.0f, layout.frames[frame - 1].MaxScroll());
	};

	uint32_t CodeFrames::Copied() const
	{
		return ImGui::GetTime() < m_copiedUntil ? m_copied : 0;
	};

	bool CodeFrames::HandleMouse(
		const Layout& layout,
		const Markdown::Document& document,
		std::string_view text,
		ImVec2 point,
		bool hovered)
	{
		Fit(layout);

		const ImGuiIO& io = ImGui::GetIO();

		if (m_dragging != 0)
		{
			if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
				ScrollTo(layout, m_dragging, layout.frames[m_dragging - 1].ScrollAt(point.x - m_grab));
			else
				m_dragging = 0;
		};

		m_hotCopy = hovered
			? FrameWhere(layout, [point](const CodeFrame& frame) { return frame.copy.Contains(point.x, point.y); })
			: 0;

		if (!hovered)
			return false;

		if (m_hotCopy != 0)
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

		const uint32_t onBody = FrameWhere(layout, [point](const CodeFrame& frame)
		{
			return frame.body.Contains(point.x, point.y) || frame.bar.Contains(point.x, point.y);
		});
		const float wheel = io.MouseWheelH + (io.KeyShift ? io.MouseWheel : 0);

		if (onBody != 0 && wheel != 0)
			ScrollTo(layout, onBody, m_scrolls[onBody - 1] - wheel * wheel_columns * ImGui::GetFontSize());

		if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
			return false;

		if (m_hotCopy != 0)
		{
			const CodeFrame& frame = layout.frames[m_hotCopy - 1];

			if (frame.block < document.blocks.size())
				ImGui::SetClipboardText(Markdown::CodeOf(document, text, document.blocks[frame.block]).c_str());

			m_copied = m_hotCopy;
			m_copiedUntil = ImGui::GetTime() + copied_seconds;

			return true;
		};

		const uint32_t onBar = FrameWhere(layout, [point](const CodeFrame& frame) { return frame.bar.Contains(point.x, point.y); });

		if (onBar == 0)
			return false;

		const CodeFrame& frame = layout.frames[onBar - 1];
		const Box thumb = frame.Thumb(m_scrolls[onBar - 1]);

		m_grab = thumb.Contains(point.x, thumb.y) ? point.x - thumb.x : thumb.width / 2;
		m_dragging = onBar;
		ScrollTo(layout, onBar, frame.ScrollAt(point.x - m_grab));

		return true;
	};

	void CodeFrames::Follow(
		const Layout& layout,
		ImVec2 point)
	{
		const uint32_t level = FrameWhere(layout, [point](const CodeFrame& frame)
		{
			return point.y >= frame.body.y && point.y < frame.body.y + frame.body.height;
		});

		if (level == 0)
			return;

		const Box& body = layout.frames[level - 1].body;
		const float step = follow_speed * ImGui::GetIO().DeltaTime;

		if (point.x < body.x)
			ScrollTo(layout, level, m_scrolls[level - 1] - step);
		else if (point.x >= body.x + body.width)
			ScrollTo(layout, level, m_scrolls[level - 1] + step);
	};
};
