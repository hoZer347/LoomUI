#include "LayoutPaint.h"

#include "CodeSyntax.h"
#include "EditorTheme.h"

#include <algorithm>
#include <array>
#include <cfloat>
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
		constexpr ImU32 frame_back = IM_COL32(0, 0, 0, 70);
		constexpr ImU32 frame_border = IM_COL32(255, 255, 255, 24);
		constexpr ImU32 frame_header_back = IM_COL32(255, 255, 255, 12);
		constexpr ImU32 frame_label = IM_COL32(165, 165, 175, 255);
		constexpr ImU32 copy_icon = IM_COL32(165, 165, 175, 255);
		constexpr ImU32 copy_hot_back = IM_COL32(255, 255, 255, 28);
		constexpr ImU32 copied_tick = IM_COL32(125, 205, 135, 255);
		constexpr ImU32 bar_thumb = IM_COL32(255, 255, 255, 60);
		constexpr float frame_rounding = 6;
		constexpr float label_inset = 8;
		constexpr float label_scale = 0.85f;
		constexpr float copy_icon_side = 0.36f;
		constexpr float copy_icon_offset = 0.1f;
		constexpr float copy_icon_rounding = 1.5f;
		constexpr float copy_hot_inset = 0.12f;
		constexpr ImU32 keyword_text = IM_COL32(197, 134, 192, 255);
		constexpr ImU32 type_text = IM_COL32(78, 201, 176, 255);
		constexpr ImU32 string_text = IM_COL32(206, 145, 120, 255);
		constexpr ImU32 number_text = IM_COL32(181, 206, 168, 255);
		constexpr ImU32 comment_text = IM_COL32(106, 153, 85, 255);
		constexpr ImU32 preprocessor_text = IM_COL32(155, 155, 205, 255);
		constexpr ImU32 function_text = IM_COL32(220, 220, 170, 255);
		constexpr ImU32 variable_text = IM_COL32(156, 220, 254, 255);
		constexpr ImU32 tag_text = IM_COL32(86, 156, 214, 255);

		using TextLayout::CodeFrame;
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

		ImU32 ColourOf(CodeSyntax::Token token)
		{
			using CodeSyntax::Token;

			switch (token)
			{
			case Token::Keyword: return keyword_text;
			case Token::Type: return type_text;
			case Token::String: return string_text;
			case Token::Number: return number_text;
			case Token::Comment: return comment_text;
			case Token::Preprocessor: return preprocessor_text;
			case Token::Function: return function_text;
			case Token::Variable:
			case Token::Attribute: return variable_text;
			case Token::Tag:
			case Token::Heading: return tag_text;
			case Token::Added: return added_text;
			case Token::Removed: return removed_text;
			case Token::Plain: break;
			};

			return code_text;
		};

		ImVec2 MinOf(
			const TextLayout::Box& box,
			ImVec2 origin)
		{
			return { origin.x + box.x, origin.y + box.y };
		};

		ImVec2 MaxOf(
			const TextLayout::Box& box,
			ImVec2 origin)
		{
			return { origin.x + box.x + box.width, origin.y + box.y + box.height };
		};

		void Tick(
			ImDrawList* draw,
			ImVec2 min,
			float side,
			ImU32 colour)
		{
			const std::array<ImVec2, 3> tick = {
				ImVec2(min.x + side * tick_start.x, min.y + side * tick_start.y),
				ImVec2(min.x + side * tick_turn.x, min.y + side * tick_turn.y),
				ImVec2(min.x + side * tick_end.x, min.y + side * tick_end.y) };

			draw->AddPolyline(tick.data(), (int)tick.size(), colour, ImDrawFlags_None, tick_thickness);
		};

		// Two overlapping pages, or a tick for a while after a copy.
		void CopyButton(
			const Look& look,
			const CodeFrame& frame,
			ImVec2 origin,
			uint32_t number)
		{
			ImDrawList* const draw = look.draw;
			const ImVec2 min = MinOf(frame.copy, origin);
			const float side = frame.copy.height;
			const ImVec2 centre = { min.x + side / 2, min.y + side / 2 };

			if (look.hotCopy == number)
			{
				const float inset = side * copy_hot_inset;

				draw->AddRectFilled({ min.x + inset, min.y + inset }, { min.x + side - inset, min.y + side - inset }, copy_hot_back, box_rounding);
			};

			const float page = side * copy_icon_side;

			if (look.copied == number)
			{
				Tick(draw, { centre.x - page, centre.y - page }, page * 2, copied_tick);
				return;
			};

			const float offset = side * copy_icon_offset;
			const ImVec2 back = { centre.x - page / 2 - offset, centre.y - page / 2 - offset };
			const ImVec2 front = { back.x + offset * 2, back.y + offset * 2 };
			const std::array<ImVec2, 5> hidden = {
				ImVec2(front.x, back.y + page),
				ImVec2(back.x, back.y + page),
				back,
				ImVec2(back.x + page, back.y),
				ImVec2(back.x + page, front.y) };

			draw->AddPolyline(hidden.data(), (int)hidden.size(), copy_icon, ImDrawFlags_None, line_thickness);
			draw->AddRect(front, { front.x + page, front.y + page }, copy_icon, copy_icon_rounding);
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

			look.draw->AddRectFilled(min, max, look.plain, box_rounding);
			Tick(look.draw, min, side, tick_colour);
		};

		void Highlight(
			const Look& look,
			const Piece& piece,
			const TextLayout::Measure& measure,
			std::string_view text,
			std::string_view words,
			ImVec2 at,
			std::pair<size_t, size_t> selected)
		{
			if (selected.first >= selected.second)
				return;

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

	void Frames(
		const Look& look,
		const TextLayout::Layout& layout,
		const Markdown::Document& document,
		ImVec2 origin)
	{
		ImDrawList* const draw = look.draw;
		const float clipTop = draw->GetClipRectMin().y;
		const float clipBottom = draw->GetClipRectMax().y;

		for (size_t index = 0; index < layout.frames.size(); index++)
		{
			const CodeFrame& frame = layout.frames[index];
			const uint32_t number = (uint32_t)index + 1;
			const ImVec2 min = MinOf(frame.outer, origin);
			const ImVec2 max = MaxOf(frame.outer, origin);

			if (min.y > clipBottom)
				break;

			if (max.y < clipTop)
				continue;

			draw->AddRectFilled(min, max, frame_back, frame_rounding);
			draw->AddRectFilled(MinOf(frame.header, origin), MaxOf(frame.header, origin), frame_header_back, frame_rounding, ImDrawFlags_RoundCornersTop);
			draw->AddRect(min, max, frame_border, frame_rounding);

			const std::string_view label = CodeSyntax::LabelOf(Markdown::StringOf(document, frame.language));

			if (!label.empty())
			{
				const float size = look.fontSize * label_scale;
				const ImVec2 header = MinOf(frame.header, origin);
				const ImVec2 at = { header.x + label_inset, header.y + (frame.header.height - size) / 2 };

				draw->PushClipRect(header, { origin.x + frame.copy.x, header.y + frame.header.height }, true);
				draw->AddText(look.font, size, at, frame_label, label.data(), label.data() + label.size());
				draw->PopClipRect();
			};

			CopyButton(look, frame, origin, number);

			if (frame.bar.height > 0)
			{
				const TextLayout::Box thumb = frame.Thumb(TextLayout::ScrollOf(look.scrolls, number));

				draw->AddRectFilled(MinOf(thumb, origin), MaxOf(thumb, origin), bar_thumb, thumb.height / 2);
			};
		};
	};

	ImFont* CodeFont()
	{
		ImFont* const code = EditorTheme::CodeFont();

		return code != nullptr ? code : ImGui::GetFont();
	};

	TextLayout::Measure CodeMeasure()
	{
		return [font = CodeFont(), size = ImGui::GetFontSize()](std::string_view text)
		{
			return font->CalcTextSizeA(size, FLT_MAX, 0, text.data(), text.data() + text.size()).x;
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
		const float clipTop = draw->GetClipRectMin().y - look.line;
		const float clipBottom = draw->GetClipRectMax().y;
		const auto visible = std::ranges::lower_bound(layout.pieces, clipTop - origin.y, { }, &Piece::y);

		for (const Piece& piece : std::ranges::subrange(visible, layout.pieces.end()))
		{
			const bool framed = piece.frame != 0;
			const ImVec2 at = { origin.x + piece.x - TextLayout::ScrollOf(look.scrolls, piece.frame), origin.y + piece.y };

			if (at.y > clipBottom)
				break;

			const Markdown::Run run{ piece.begin, piece.end, piece.marks, piece.link, piece.shown };
			const std::string_view words = Markdown::Shown(document, text, run);
			const TextLayout::Measure& measure = framed && look.codeMeasure != nullptr ? *look.codeMeasure : *look.measure;
			ImFont* const font = framed && look.codeFont != nullptr ? look.codeFont : look.font;

			if (framed)
			{
				const TextLayout::Box& body = layout.frames[piece.frame - 1].body;
				const ImVec2 bodyMin = MinOf(body, origin);
				const ImVec2 bodyMax = MaxOf(body, origin);

				if (at.x > bodyMax.x || at.x + measure(words) < bodyMin.x)
					continue;

				draw->PushClipRect(bodyMin, bodyMax, true);
			};

			if (Has(piece.marks, Markdown::Mark::code) && !Has(piece.marks, Markdown::Mark::fence))
				draw->AddRectFilled(at, { at.x + measure(words), at.y + look.line }, code_back);

			Highlight(look, piece, measure, text, words, at, selected);

			const bool textLink = piece.link != 0;
			const ImU32 colour = textLink ? link_text : framed ? ColourOf(piece.token) : ColourOf(piece.marks, look.plain);
			const int firstVertex = draw->VtxBuffer.Size;

			draw->AddText(font, look.fontSize, at, colour, words.data(), words.data() + words.size());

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

			if (framed)
				draw->PopClipRect();
		};
	};
};
