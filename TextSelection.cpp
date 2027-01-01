#include "TextSelection.h"

#include "Browser.h"
#include "LayoutPaint.h"

#include "imgui_internal.h"

#include <algorithm>
#include <cfloat>
#include <iterator>
#include <ranges>


namespace Loom
{
	namespace
	{
		constexpr std::string_view lead_gap = " ";
		constexpr std::string_view line_end = "\n";
		constexpr char carriage_return = '\r';

		TextLayout::Measure MeasureIn(
			ImFont* font,
			float size)
		{
			return [font, size](std::string_view text) { return font->CalcTextSizeA(size, FLT_MAX, 0, text.data(), text.data() + text.size()).x; };
		};
	};

	void TextSelection::Begin()
	{
		m_drawn.clear();
		m_placed.clear();
		m_pressed = false;
	};

	void TextSelection::Text(
		const char* id,
		std::string_view text,
		ImU32 colour,
		float width,
		std::string_view lead,
		ImU32 leadColour)
	{
		Place(id, text, lead, width, colour, leadColour, nullptr);
	};

	void TextSelection::Lines(
		const char* id,
		std::string_view text,
		const LineColour& lineColour)
	{
		Place(id, text, { }, FLT_MAX, 0, 0, &lineColour);
	};

	void TextSelection::Markdown(
		const char* id,
		std::string_view text,
		ImU32 colour,
		float width)
	{
		Place(id, text, { }, width, colour, 0, nullptr, true);
	};

	TextSelection::Cached& TextSelection::Prepare(
		ImGuiID id,
		std::string_view text,
		std::string_view lead,
		float width,
		bool markdown)
	{
		Cached& cached = m_cached[id];
		ImFont* const font = ImGui::GetFont();
		const float fontSize = ImGui::GetFontSize();

		const bool same = cached.source == text.data()
			&& cached.length == text.size()
			&& cached.width == width
			&& cached.font == font
			&& cached.fontSize == fontSize
			&& cached.lead == lead
			&& cached.markdown == markdown;

		if (same)
			return cached;

		const TextLayout::Measure measure = MeasureIn(font, fontSize);

		cached.source = text.data();
		cached.length = text.size();
		cached.width = width;
		cached.font = font;
		cached.fontSize = fontSize;
		cached.lead = lead;
		cached.markdown = markdown;
		cached.lineHeight = ImGui::GetTextLineHeight();
		cached.text = lead.empty() ? std::string(text) : std::string(lead) + std::string(lead_gap) + std::string(text);
		cached.document = markdown ? Loom::Markdown::Parse(cached.text) : Loom::Markdown::Lines(cached.text, false);
		cached.layout = TextLayout::LayOut(cached.text, cached.document, width, cached.lineHeight, markdown ? LayoutPaint::indent_width : 0, measure, { },
			MeasureIn(LayoutPaint::CodeFont(), fontSize));
		cached.frames.Fit(cached.layout);

		float extent = 0;

		if (width == FLT_MAX)
			for (const TextLayout::Piece& piece : cached.layout.pieces)
				extent = std::max(extent, piece.x + measure(std::string_view(cached.text).substr(piece.begin, piece.end - piece.begin)));

		cached.size = { width == FLT_MAX ? extent : width, cached.layout.height };

		return cached;
	};

	size_t TextSelection::OffsetIn(
		const Cached& cached,
		ImVec2 origin,
		ImVec2 point) const
	{
		return TextLayout::OffsetAt(cached.layout, cached.document, cached.text, point.x - origin.x, point.y - origin.y, cached.lineHeight, MeasureIn(cached.font, cached.fontSize),
			MeasureIn(LayoutPaint::CodeFont(), cached.fontSize), cached.frames.Scrolls());
	};

	std::pair<size_t, size_t> TextSelection::SelectedIn(
		ImGuiID id,
		size_t size) const
	{
		const auto rank = [this](ImGuiID piece) { return (size_t)(std::ranges::find(m_order, piece) - m_order.begin()); };

		const size_t own = rank(id);
		size_t low = rank(m_anchor.piece);
		size_t high = rank(m_focus.piece);

		if (own == m_order.size() || low == m_order.size() || high == m_order.size())
			return { 0, 0 };

		size_t lowOffset = m_anchor.offset;
		size_t highOffset = m_focus.offset;

		if (low > high || (low == high && lowOffset > highOffset))
		{
			std::swap(low, high);
			std::swap(lowOffset, highOffset);
		};

		if (own < low || own > high)
			return { 0, 0 };

		return { own == low ? lowOffset : 0, own == high ? highOffset : size };
	};

	void TextSelection::Paint(
		const Cached& cached,
		ImVec2 at,
		std::pair<size_t, size_t> selected,
		size_t leadLength,
		ImU32 colour,
		ImU32 leadColour,
		const LineColour* lineColour) const
	{
		ImDrawList* const draw = ImGui::GetWindowDrawList();
		const TextLayout::Measure measure = MeasureIn(cached.font, cached.fontSize);
		const std::string_view text = cached.text;
		const float line = cached.lineHeight;
		const ImU32 highlight = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
		const float clipTop = draw->GetClipRectMin().y - line;
		const float clipBottom = draw->GetClipRectMax().y;

		const auto visible = std::ranges::lower_bound(cached.layout.pieces, clipTop - at.y, { }, &TextLayout::Piece::y);

		float lastY = -1;
		ImU32 lastColour = colour;

		for (const TextLayout::Piece& piece : std::ranges::subrange(visible, cached.layout.pieces.end()))
		{
			const ImVec2 position = { at.x + piece.x, at.y + piece.y };

			if (position.y > clipBottom)
				break;

			const size_t from = std::clamp<size_t>(selected.first, piece.begin, piece.end);
			const size_t to = std::clamp<size_t>(selected.second, piece.begin, piece.end);

			if (from < to)
			{
				const float left = position.x + measure(text.substr(piece.begin, from - piece.begin));
				const float right = position.x + measure(text.substr(piece.begin, to - piece.begin));

				draw->AddRectFilled({ left, position.y }, { right, position.y + line }, highlight);
			};

			const auto paint = [&](size_t begin, size_t end, ImU32 shade)
			{
				if (begin >= end)
					return;

				const float x = begin == piece.begin ? position.x : position.x + measure(text.substr(piece.begin, begin - piece.begin));

				draw->AddText(cached.font, cached.fontSize, { x, position.y }, shade, text.data() + begin, text.data() + end);
			};

			if (lineColour != nullptr)
			{
				if (piece.y != lastY)
				{
					const size_t start = piece.begin == 0 ? 0 : text.rfind('\n', piece.begin - 1) + 1;
					const size_t stop = std::min(text.find('\n', piece.begin), text.size());
					std::string_view row = text.substr(start, stop - start);

					if (!row.empty() && row.back() == carriage_return)
						row.remove_suffix(1);

					lastColour = (*lineColour)(row);
					lastY = piece.y;
				};

				paint(piece.begin, piece.end, lastColour);
				continue;
			};

			const size_t split = std::clamp<size_t>(leadLength, piece.begin, piece.end);

			paint(piece.begin, split, leadColour);
			paint(split, piece.end, colour);
		};
	};

	void TextSelection::PaintMarkdown(
		const Cached& cached,
		ImVec2 at,
		std::pair<size_t, size_t> selected,
		ImU32 colour) const
	{
		const TextLayout::Measure measure = MeasureIn(cached.font, cached.fontSize);
		const TextLayout::Measure codeMeasure = MeasureIn(LayoutPaint::CodeFont(), cached.fontSize);
		const LayoutPaint::Look look{
			.draw = ImGui::GetWindowDrawList(),
			.font = cached.font,
			.fontSize = cached.fontSize,
			.line = cached.lineHeight,
			.plain = colour,
			.highlight = ImGui::GetColorU32(ImGuiCol_TextSelectedBg),
			.measure = &measure,
			.codeFont = LayoutPaint::CodeFont(),
			.codeMeasure = &codeMeasure,
			.scrolls = cached.frames.Scrolls(),
			.copied = cached.frames.Copied(),
			.hotCopy = cached.frames.HotCopy() };

		LayoutPaint::Frames(look, cached.layout, cached.document, at);
		LayoutPaint::Ornaments(look, cached.layout, at, { });
		LayoutPaint::Pieces(look, cached.layout, cached.document, cached.text, at, selected);
	};

	void TextSelection::Place(
		const char* id,
		std::string_view text,
		std::string_view lead,
		float width,
		ImU32 colour,
		ImU32 leadColour,
		const LineColour* lineColour,
		bool markdown)
	{
		ImGuiWindow* const window = ImGui::GetCurrentWindow();

		if (window->SkipItems)
			return;

		const ImGuiID piece = window->GetID(id);
		Cached& cached = Prepare(piece, text, lead, width, markdown);

		m_placed.push_back(piece);

		if (cached.size.y <= 0)
			return;

		const ImVec2 at = ImGui::GetCursorScreenPos();
		const ImRect bounds(at, { at.x + cached.size.x, at.y + cached.size.y });

		ImGui::ItemSize(bounds);

		if (!ImGui::ItemAdd(bounds, piece))
			return;

		const ImVec2 mouse = ImGui::GetMousePos();
		const ImVec2 point = { mouse.x - at.x, mouse.y - at.y };
		const ImGuiContext& context = *ImGui::GetCurrentContext();
		bool hovered = ImGui::IsItemHovered()
			&& (context.HoveredId == 0
				|| context.HoveredId == piece
				|| context.HoveredIdAllowOverlap);
		bool held = false;
		const bool onFrames = cached.frames.HandleMouse(cached.layout, cached.document, cached.text, point, hovered);

		if (onFrames && hovered)
			ImGui::SetHoveredID(piece);

		if (m_dragging)
			cached.frames.Follow(cached.layout, point);

		if (!onFrames && ImGui::ButtonBehavior(bounds, piece, &hovered, &held, ImGuiButtonFlags_PressedOnClick))
		{
			const size_t offset = OffsetIn(cached, at, mouse);

			m_anchor = m_focus = { piece, offset };
			m_selected.clear();
			m_dragging = true;
			m_pressed = true;
		};

		if (markdown && hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && m_anchor.piece == piece)
			OpenLinkAt(cached, at);

		if ((hovered || held)
			&& cached.frames.HotCopy() == 0)
			ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);

		ImRect visible = bounds;

		visible.ClipWith(window->ClipRect);
		m_drawn.push_back({ piece, &cached, at, visible.Min, visible.Max });

		const std::pair<size_t, size_t> selected = SelectedIn(piece, cached.text.size());

		if (markdown)
			PaintMarkdown(cached, at, selected, colour);
		else Paint(cached, at, selected, lead.size(), colour, leadColour, lineColour);
	};

	void TextSelection::OpenLinkAt(
		const Cached& cached,
		ImVec2 origin) const
	{
		const ImVec2 mouse = ImGui::GetMousePos();

		if (OffsetIn(cached, origin, mouse) != m_anchor.offset)
			return;

		const TextLayout::Piece* const link = TextLayout::LinkAt(cached.layout, cached.document, cached.text, mouse.x - origin.x, mouse.y - origin.y, cached.lineHeight, MeasureIn(cached.font, cached.fontSize),
			MeasureIn(LayoutPaint::CodeFont(), cached.fontSize), cached.frames.Scrolls());

		if (link != nullptr)
			Browser::Open(Loom::Markdown::StringOf(cached.document, link->link));
	};

	void TextSelection::Follow()
	{
		const ImVec2 mouse = ImGui::GetMousePos();
		const Drawn* last = nullptr;
		const Drawn* level = nullptr;

		for (const Drawn& drawn : m_drawn)
		{
			if (drawn.max.y <= drawn.min.y)
				continue;

			last = &drawn;

			if (mouse.y < drawn.min.y)
			{
				if (level != nullptr)
					break;

				m_focus = { drawn.id, 0 };
				return;
			};

			if (mouse.y < drawn.max.y
				&& (level == nullptr || mouse.x >= drawn.min.x))
				level = &drawn;
		};

		if (level != nullptr)
			m_focus = { level->id, OffsetIn(*level->cached, level->origin, mouse) };
		else if (last != nullptr)
			m_focus = { last->id, last->cached->text.size() };
	};

	void TextSelection::Gather()
	{
		const auto index = [this](ImGuiID piece)
		{
			return (size_t)(std::ranges::find(m_drawn, piece, &Drawn::id) - m_drawn.begin());
		};

		size_t low = index(m_anchor.piece);
		size_t high = index(m_focus.piece);

		if (low == m_drawn.size() || high == m_drawn.size())
			return;

		size_t lowOffset = m_anchor.offset;
		size_t highOffset = m_focus.offset;

		if (low > high || (low == high && lowOffset > highOffset))
		{
			std::swap(low, high);
			std::swap(lowOffset, highOffset);
		};

		std::string gathered;

		for (size_t at = low; at <= high; at++)
		{
			const std::string& text = m_drawn[at].cached->text;
			const size_t from = at == low ? lowOffset : 0;
			const size_t to = at == high ? highOffset : text.size();

			if (from >= to)
				continue;

			if (!gathered.empty())
				gathered += line_end;

			gathered.append(text, from, to - from);
		};

		m_selected = std::move(gathered);
	};

	void TextSelection::End()
	{
		const bool dragged = m_dragging;

		if (m_dragging)
		{
			Follow();

			if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
				m_dragging = false;
		}
		else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)
			&& !m_pressed
			&& !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
			Clear();

		if (dragged)
			Gather();

		m_order.clear();

		for (const Drawn& drawn : m_drawn)
			m_order.push_back(drawn.id);

		std::erase_if(m_cached, [this](const auto& entry)
		{
			return std::ranges::find(m_placed, entry.first) == m_placed.end();
		});
	};

	bool TextSelection::Copy() const
	{
		if (m_selected.empty())
			return false;

		ImGui::SetClipboardText(m_selected.c_str());

		return true;
	};

	void TextSelection::Clear()
	{
		m_anchor = m_focus = { };
		m_selected.clear();
		m_dragging = false;
	};
};
