#pragma once

#include "Markdown.h"
#include "TextLayout.h"

#include "imgui.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <utility>


/**
* Loom::LayoutPaint
* - Draws a laid-out Markdown document: its ornaments, then its pieces in their marks' styles
* - Shared by the transcript and by text drawn through a TextSelection, so both read alike
*/
namespace Loom::LayoutPaint
{
	// The indent of a list item or quote, for laying out what is painted here.
	inline constexpr float indent_width = 14;

	struct Look final
	{
		ImDrawList* draw = nullptr;
		ImFont* font = nullptr;
		float fontSize = 0;
		float line = 0;
		ImU32 plain = 0;
		ImU32 highlight = 0;
		// Every piece is underlined, as for text that is one link as a whole.
		bool underline = false;
		const TextLayout::Measure* measure = nullptr;
		// Code in frames, the text font and measure when null.
		ImFont* codeFont = nullptr;
		const TextLayout::Measure* codeMeasure = nullptr;
		TextLayout::Scrolls scrolls;
		// One past the index of the frame whose copy button shows a tick, zero for none.
		uint32_t copied = 0;
		// One past the index of the frame whose copy button is under the mouse, zero for none.
		uint32_t hotCopy = 0;
	};

	// The font code in frames is drawn in: the editor's code font, or the current one when there is none.
	ImFont* CodeFont();

	// Measures text in CodeFont at the current font size.
	TextLayout::Measure CodeMeasure();

	using Figure = std::function<void(const TextLayout::Ornament& ornament, ImVec2 at)>;

	// Draws every ornament in the clip rect but figures, which go to figure.
	void Ornaments(
		const Look& look,
		const TextLayout::Layout& layout,
		ImVec2 origin,
		const Figure& figure);

	// Draws every code frame in the clip rect: its back, header label, copy button and scroll bar.
	void Frames(
		const Look& look,
		const TextLayout::Layout& layout,
		const Markdown::Document& document,
		ImVec2 origin);

	// Draws every piece in the clip rect, with the bytes of text from selected.first to selected.second highlighted.
	void Pieces(
		const Look& look,
		const TextLayout::Layout& layout,
		const Markdown::Document& document,
		std::string_view text,
		ImVec2 origin,
		std::pair<size_t, size_t> selected);
};
