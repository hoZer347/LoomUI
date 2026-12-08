#include "LayoutPaint.h"

#include <algorithm>
#include <array>
#include <ranges>
#include <string>


namespace Loom::LayoutPaint
{
	namespace
	{
		constexpr float bullet_radius = 2;
		constexpr ImU32 code_back = IM_COL32(255, 255, 255, 14);
		constexpr ImU32 strong_text = IM_COL32(255, 255, 255, 255);
		constexpr ImU32 code_text = IM_COL32(190, 215, 240, 255);
		constexpr ImU32 added_text = IM_COL32(125, 205, 135, 255);
		constexpr ImU32 removed_text = IM_COL32(235, 125, 125, 255);
		constexpr ImU32 link_text = IM_COL32(120, 170, 240, 255);
		constexpr float link_line_drop = 1;
		constexpr float italic_slant = 0.2f;
		constexpr float strike_height = 0.55f;
		constexpr float line_thickness = 1;
		constexpr float box_side = 0.8f;
		constexpr float box_rounding = 2;
		constexpr float tick_thickness = 1.5f;
		constexpr float number_gap = 4;
		constexpr std::string_view number_suffix = ".";
		constexpr ImVec2 tick_start = { 0.2f, 0.55f };
		constexpr ImVec2 tick_turn = { 0.42f, 0.75f };
		constexpr ImVec2 tick_end = { 0.8f, 0.28f };
		constexpr ImU32 tick_colour = IM_COL32(30, 30, 34, 255);
		constexpr ImU32 quote_bar_colour = IM_COL32(150, 150, 160, 160);
		constexpr ImU32 rule_colour = IM_COL32(150, 150, 160, 130);
		constexpr ImU32 table_head_back = IM_COL32(255, 255, 255, 22);
		constexpr ImU32 table_line_colour = IM_COL32(150, 150, 160, 130);

		using TextLayout::Ornament;
		using TextLayout::OrnamentKind;
		using TextLayout::Piece;

		bool Has(
			Markdown::Marks marks,
			Markdown::Marks mark)
		{
			return (marks & mark) != 0;
		};

		ImU32 ColourOf(
			Markdown::Marks marks,
			ImU32 plain)
		{
			if (Has(marks, Markdown::Mark::added))
				return added_text;

			if (Has(marks, Markdown::Mark::removed))
				return removed_text;

			if (Has(marks, Markdown::Mark::code | Markdown::Mark::fence))
				return code_text;

			if (Has(marks, Markdown::Mark::strong | Markdown::Mark::heading))
				return strong_text;

			return plain;
		};

		void Box(
			const Look& look,
			const Ornament& ornament,
			ImVec2 at)
		{
			const float side = look.fontSize * box_side;
			const ImVec2 min = { at.x, at.y + (look.fontSize - side) / 2 };
			const ImVec2 max = { min.x + side, min.y + side };

			if (ornament.kind == OrnamentKind::Box)
			{
				look.draw->AddRect(min, max, look.plain, box_rounding);
				return;
			};

			const std::array<ImVec2, 3> tick = {
				ImVec2(min.x + side * tick_start.x, min.y + side * tick_start.y),
				ImVec2(min.x + side * tick_turn.x, min.y + side * tick_turn.y),
				ImVec2(min.x + side * tick_end.x, min.y + side * tick_end.y) };

			look.draw->AddRectFilled(min, max, look.plain, box_rounding);
			look.draw->AddPolyline(tick.data(), (int)tick.size(), tick_colour, ImDrawFlags_None, tick_thickness);
		};

		void Highlight(
			const Look& look,
			const Piece& piece,
			std::string_view text,
			std::string_view words,
			ImVec2 at,
			std::pair<size_t, size_t> selected)
		{
			if (selected.first >= selected.second)
				return;

			const TextLayout::Measure& measure = *look.measure;

			if (piece.shown != 0)
			{
				if (selected.first <= piece.begin && piece.end <= selected.second)
					look.draw->AddRectFilled(at, { at.x + measure(words), at.y + look.line }, look.highlight);

				return;
			};

			const size_t from = std::clamp<size_t>(selected.first, piece.begin, piece.end);
			const size_t to = std::clamp<size_t>(selected.second, piece.begin, piece.end);

			if (from >= to)
				return;

			const float left = at.x + measure(text.substr(piece.begin, from - piece.begin));
			const float right = at.x + measure(text.substr(piece.begin, to - piece.begin));

			look.draw->AddRectFilled({ left, at.y }, { right, at.y + look.line }, look.highlight);
		};
	};

	void Ornaments(
		const Look& look,
		const TextLayout::Layout& layout,
		ImVec2 origin,
		const Figure& figure)
	{
		ImDrawList* const draw = look.draw;
		const float clipTop = draw->GetClipRectMin().y - look.line;
		const float clipBottom = draw->GetClipRectMax().y;

		for (const Ornament& ornament : layout.ornaments)
		{
			const ImVec2 at = { origin.x + ornament.x, origin.y + ornament.y };
			const ImVec2 end = { at.x + ornament.width, at.y + ornament.height };

			if (at.y > clipBottom)
				break;

			if (end.y < clipTop)
				continue;

			switch (ornament.kind)
			{
			case OrnamentKind::Bullet:
			{
				const ImVec2 centre = { at.x + bullet_radius, at.y + look.fontSize / 2 };

				if (ornament.depth == 0)
					draw->AddCircleFilled(centre, bullet_radius, look.plain);
				else draw->AddCircle(centre, bullet_radius, look.plain);

				break;
			};
			case OrnamentKind::Number:
			{
				const std::string label = std::to_string(ornament.text) + std::string(number_suffix);

				draw->AddText(look.font, look.fontSize, { end.x - (*look.measure)(label) - number_gap, at.y }, look.plain, label.c_str());
				break;
			};
			case OrnamentKind::Box:
			case OrnamentKind::TickedBox:
				Box(look, ornament, at);
				break;
			case OrnamentKind::QuoteBar:
				draw->AddRectFilled(at, end, quote_bar_colour);
				break;
			case OrnamentKind::CodeBack:
				draw->AddRectFilled(at, end, code_back);
				break;
			case OrnamentKind::Rule:
			{
				const float middle = at.y + ornament.height / 2;

				draw->AddRectFilled({ at.x, middle }, { end.x, middle + line_thickness }, rule_colour);
				break;
			};
			case OrnamentKind::TableHead:
				draw->AddRectFilled(at, end, table_head_back);
				break;
			case OrnamentKind::TableLine:
				draw->AddRectFilled(at, end, table_line_colour);
				break;
			case OrnamentKind::Figure:
				if (figure)
					figure(ornament, at);

				break;
			};
		};
	};

	void Pieces(
		const Look& look,
		const TextLayout::Layout& layout,
		const Markdown::Document& document,
		std::string_view text,
		ImVec2 origin,
		std::pair<size_t, size_t> selected)
	{
		ImDrawList* const draw = look.draw;
		const TextLayout::Measure& measure = *look.measure;
		const float clipTop = draw->GetClipRectMin().y - look.line;
		const float clipBottom = draw->GetClipRectMax().y;
		const auto visible = std::ranges::lower_bound(layout.pieces, clipTop - origin.y, { }, &Piece::y);

		for (const Piece& piece : std::ranges::subrange(visible, layout.pieces.end()))
		{
			const ImVec2 at = { origin.x + piece.x, origin.y + piece.y };

			if (at.y > clipBottom)
				break;

			const Markdown::Run run{ piece.begin, piece.end, piece.marks, piece.link, piece.shown };
			const std::string_view words = Markdown::Shown(document, text, run);

			if (Has(piece.marks, Markdown::Mark::code) && !Has(piece.marks, Markdown::Mark::fence))
				draw->AddRectFilled(at, { at.x + measure(words), at.y + look.line }, code_back);

			Highlight(look, piece, text, words, at, selected);

			const bool textLink = piece.link != 0;
			const ImU32 colour = textLink ? link_text : ColourOf(piece.marks, look.plain);
			const int firstVertex = draw->VtxBuffer.Size;

			draw->AddText(look.font, look.fontSize, at, colour, words.data(), words.data() + words.size());

			if (Has(piece.marks, Markdown::Mark::emphasis))
			{
				const float baseline = at.y + look.fontSize;

				for (int vertex = firstVertex; vertex < draw->VtxBuffer.Size; vertex++)
					draw->VtxBuffer[vertex].pos.x += (baseline - draw->VtxBuffer[vertex].pos.y) * italic_slant;
			};

			const std::string_view trimmed = words.substr(0, words.find_last_not_of(' ') + 1);

			if (Has(piece.marks, Markdown::Mark::strike))
			{
				const float middle = at.y + look.fontSize * strike_height;

				draw->AddLine({ at.x, middle }, { at.x + measure(trimmed), middle }, colour, line_thickness);
			};

			if (look.underline || textLink)
			{
				const float under = at.y + look.fontSize + link_line_drop;

				draw->AddLine({ at.x, under }, { at.x + measure(trimmed), under }, textLink ? link_text : look.plain);
			};
		};
	};
};
