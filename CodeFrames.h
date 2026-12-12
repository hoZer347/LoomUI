#pragma once

#include "Markdown.h"
#include "TextLayout.h"

#include "imgui.h"

#include <cstdint>
#include <string_view>
#include <vector>


namespace Loom
{
	/**
	* Loom::CodeFrames
	* - The mouse on the code frames of one layout: how far each scrolls, its bar's thumb dragged, its copy button pressed
	* - Points are relative to the layout's top left
	*/
	class CodeFrames final
	{
	public:
		// Keeps one scroll for each of layout's frames, within how far it reaches.
		void Fit(const TextLayout::Layout& layout);

		// Handles the mouse at a point: a sideways wheel, or shift and the wheel, scrolls the body under it, the bar's thumb drags and the copy button copies its block's code. True when it took a press, which then starts no selection.
		bool HandleMouse(
			const TextLayout::Layout& layout,
			const Markdown::Document& document,
			std::string_view text,
			ImVec2 point,
			bool hovered);

		// While a drag selects, scrolls the frame whose lines the point is level with toward it when it is past the body's left or right edge.
		void Follow(
			const TextLayout::Layout& layout,
			ImVec2 point);

		TextLayout::Scrolls Scrolls() const { return m_scrolls; };

		// One past the index of the frame whose copy button shows it copied, zero for none.
		uint32_t Copied() const;

		// One past the index of the frame whose copy button is under the mouse, zero for none.
		uint32_t HotCopy() const { return m_hotCopy; };

		// Whether a bar's thumb is being dragged.
		bool Dragging() const { return m_dragging != 0; };

	private:
		void ScrollTo(
			const TextLayout::Layout& layout,
			uint32_t frame,
			float scroll);

		std::vector<float> m_scrolls{ };
		uint32_t m_copied = 0;
		double m_copiedUntil = 0;
		uint32_t m_hotCopy = 0;
		uint32_t m_dragging = 0;
		float m_grab = 0;
	};
};
