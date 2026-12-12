#pragma once

#include "CodeFrames.h"
#include "TextLayout.h"

#include "imgui.h"

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>


namespace Loom
{
	/**
	* Loom::TextSelection
	* - Text drawn as pieces between other ImGui items, that the mouse selects as one by dragging across pieces, and that copies as plain text
	* - Each piece is an item: a press on it starts the selection and holds the mouse, so items a drag passes over are not pressed
	* - Pieces are drawn every frame in reading order between Begin and End; a click anywhere else clears the selection
	*/
	class TextSelection final
	{
	public:
		using LineColour = std::function<ImU32(std::string_view line)>;

		void Begin();

		// Draws text at the cursor as one item, wrapped to width. A lead, in its own colour, starts the text and a space follows it.
		void Text(
			const char* id,
			std::string_view text,
			ImU32 colour,
			float width,
			std::string_view lead = { },
			ImU32 leadColour = 0);

		// Draws text one line a row, unwrapped, each in the colour lineColour gives it; only rows in the clip rect are drawn.
		void Lines(
			const char* id,
			std::string_view text,
			const LineColour& lineColour);

		// Draws Markdown at the cursor as one item, wrapped to width, in the transcript's styles. A click on a web link opens it. A figure is a blank line.
		void Markdown(
			const char* id,
			std::string_view text,
			ImU32 colour,
			float width);

		void End();

		// Copies the selection to the clipboard; false when nothing is selected.
		bool Copy() const;

		void Clear();

		const std::string& Selected() const { return m_selected; };

		// Whether a piece was pressed this frame.
		bool Pressed() const { return m_pressed; };

	private:
		struct Caret
		{
			ImGuiID piece = 0;
			size_t offset = 0;
		};

		struct Cached
		{
			const char* source = nullptr;
			size_t length = 0;
			float width = -1;
			ImFont* font = nullptr;
			float fontSize = 0;
			std::string lead;
			bool markdown = false;

			std::string text;
			Loom::Markdown::Document document;
			TextLayout::Layout layout;
			float lineHeight = 0;
			ImVec2 size{ };
			CodeFrames frames;
		};

		struct Drawn
		{
			ImGuiID id = 0;
			const Cached* cached = nullptr;
			ImVec2 origin{ };
			ImVec2 min{ };
			ImVec2 max{ };
		};

		void Place(
			const char* id,
			std::string_view text,
			std::string_view lead,
			float width,
			ImU32 colour,
			ImU32 leadColour,
			const LineColour* lineColour,
			bool markdown = false);

		Cached& Prepare(
			ImGuiID id,
			std::string_view text,
			std::string_view lead,
			float width,
			bool markdown);

		void Paint(
			const Cached& cached,
			ImVec2 at,
			std::pair<size_t, size_t> selected,
			size_t leadLength,
			ImU32 colour,
			ImU32 leadColour,
			const LineColour* lineColour) const;

		void PaintMarkdown(
			const Cached& cached,
			ImVec2 at,
			std::pair<size_t, size_t> selected,
			ImU32 colour) const;

		std::pair<size_t, size_t> SelectedIn(
			ImGuiID id,
			size_t size) const;

		size_t OffsetIn(
			const Cached& cached,
			ImVec2 origin,
			ImVec2 point) const;

		void OpenLinkAt(
			const Cached& cached,
			ImVec2 origin) const;

		void Follow();
		void Gather();

		std::map<ImGuiID, Cached> m_cached{ };
		std::vector<Drawn> m_drawn{ };
		std::vector<ImGuiID> m_order{ };
		std::vector<ImGuiID> m_placed{ };

		Caret m_anchor{ };
		Caret m_focus{ };
		std::string m_selected{ };
		bool m_dragging = false;
		bool m_pressed = false;
	};
};
