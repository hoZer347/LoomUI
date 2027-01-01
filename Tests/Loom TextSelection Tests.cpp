#include "doctest.h"

#include "TextSelection.h"
#include "TranscriptView.h"

#include "ImageCache.h"

#include "Testing/Headless.h"
#include "Testing/Timing.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace Loom;

#pragma region Harness

namespace
{
	constexpr const char* window_name = "Selection";
	constexpr const char* transcript_window = "Transcript";
	constexpr const char* first_id = "first";
	constexpr const char* second_id = "second";
	constexpr const char* lead_id = "lead";
	constexpr const char* beside_id = "beside";
	constexpr const char* lines_id = "lines";
	constexpr const char* document_id = "##Document";
	constexpr const char* out_of_view_id = "outOfView";
	constexpr const char* button_label = "Approve";
	constexpr const char* first_text = "Sharper sheets for every unit";
	constexpr const char* second_text = "Sheets drawn at twice the size";
	constexpr const char* lead_text = "Review";
	constexpr const char* lead_body = "Selectable prompts";
	constexpr const char* beside_text = "Drawn in the next column";
	constexpr const char* lines_text = "+added line\n-removed line\n context line";
	constexpr const char* untouched = "untouched";
	constexpr ImVec2 display = { 800, 600 };
	constexpr ImVec2 away = { 790, 590 };
	constexpr ImVec2 document_size = { 300, 120 };
	constexpr float piece_width = 400;
	constexpr float beside_width = 300;
	constexpr float inset = 1;
	constexpr float larger_font = 2;
	constexpr int settle_frames = 3;
	constexpr int out_of_view_lines = 100000;
	constexpr int timed_frames = 5;
	constexpr double layout_to_frame_ratio = 4;
	constexpr ImU32 plain = IM_COL32(230, 230, 230, 255);
	constexpr ImU32 lead_colour = IM_COL32(120, 170, 240, 255);
	constexpr ImU32 added_colour = IM_COL32(120, 200, 120, 255);
	constexpr ImU32 removed_colour = IM_COL32(235, 110, 100, 255);

	ImU32 LineColour(std::string_view line)
	{
		if (line.starts_with('+'))
			return added_colour;

		return line.starts_with('-') ? removed_colour : plain;
	};

	// Two text pieces with a button between them, a lead piece and a document of lines in a child, in one window.
	struct Screen final
	{
		Screen()
		{
			m_screen.Clipboard() = untouched;
			Frames(settle_frames);
		};

		Screen(const Screen&) = delete;
		Screen& operator=(const Screen&) = delete;

		void Frames(int count)
		{
			for (int frame = 0; frame < count; ++frame)
				Frame();
		};

		void Move(ImVec2 point)
		{
			m_screen.Context()->IO.AddMousePosEvent(point.x, point.y);
			Frame();
		};

		void Press(ImVec2 point)
		{
			Move(point);
			m_screen.Context()->IO.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			Frame();
		};

		void Release()
		{
			m_screen.Context()->IO.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			Frame();
		};

		void ClickAt(ImVec2 point)
		{
			Press(point);
			Release();
		};

		void DragFrom(
			ImVec2 from,
			ImVec2 to)
		{
			Press(from);
			Move(to);
			Release();
		};

		ImRect Rect(const char* id) const { return rects.at(id); };

		static ImVec2 Start(const ImRect& rect) { return { rect.Min.x + inset, rect.Min.y + inset }; };
		static ImVec2 End(const ImRect& rect) { return { rect.Max.x - inset, rect.Max.y - inset }; };
		static ImVec2 Middle(const ImRect& rect) { return rect.GetCenter(); };

		// Whether the last frame drew anything in the selection highlight colour.
		bool Highlighted() const
		{
			const ImU32 highlight = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);

			for (ImGuiWindow* const window : m_screen.Context()->Windows)
				for (const ImDrawVert& vertex : window->DrawList->VtxBuffer)
					if (vertex.col == highlight)
						return true;

			return false;
		};

		ImGuiMouseCursor Cursor() const { return m_screen.Context()->MouseCursor; };
		std::string& Clipboard() const { return m_screen.Clipboard(); };
		void HoverEach() { m_screen.HoverEach([this]() { Frame(); }); };
		std::vector<std::string> TakeConflicts() const { return m_screen.TakeConflicts(); };

		TextSelection selection;
		std::map<std::string, ImRect> rects;
		int pressed = 0;
		bool drawSecond = true;
		bool drawBeside = false;
		bool pressedPiece = false;
		float firstScale = 1;
		float firstFontSize = 0;
		std::string outOfView;

	private:
		void Record(const char* id)
		{
			rects[id] = { ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
		};

		void Frame()
		{
			m_screen.Window(window_name, [this]()
			{
				selection.Begin();

				firstFontSize = ImGui::GetFontSize() * firstScale;
				ImGui::PushFont(nullptr, firstFontSize);
				selection.Text(first_id, first_text, plain, piece_width);
				ImGui::PopFont();
				Record(first_id);

				if (ImGui::Button(button_label))
					pressed++;

				Record(button_label);

				if (drawSecond)
				{
					selection.Text(second_id, second_text, plain, piece_width);
					Record(second_id);
				};

				selection.Text(lead_id, lead_body, plain, piece_width, lead_text, lead_colour);
				Record(lead_id);

				if (drawBeside)
				{
					ImGui::SameLine();
					selection.Text(beside_id, beside_text, plain, beside_width);
					Record(beside_id);
				};

				if (ImGui::BeginChild(document_id, document_size, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
				{
					selection.Lines(lines_id, lines_text, LineColour);
					Record(lines_id);
				};

				ImGui::EndChild();

				if (!outOfView.empty())
				{
					ImGui::SetCursorScreenPos({ 0, display.y * 2 });
					selection.Lines(out_of_view_id, outOfView, LineColour);
				};

				selection.End();
				pressedPiece = selection.Pressed();
			});
		};

		const Testing::Headless m_screen{ Testing::Headless::Options{ .display = display } };
	};

	// A transcript of one plain row and one widget row whose text goes through the view's selection.
	struct Rows final : TranscriptView::Source
	{
		size_t Count() const override { return 2; };

		TranscriptView::Row At(size_t index) const override
		{
			TranscriptView::Row row;
			row.kind = index == 0 ? TranscriptView::Row::Kind::Plain : TranscriptView::Row::Kind::Widget;
			row.text = index == 0 ? std::string_view(first_text) : std::string_view();
			row.colour = plain;

			return row;
		};

		std::string Header(size_t) const override { return { }; };
		void SetOpen(size_t, bool) override { };
		void Activate(size_t) override { };

		float DrawWidget(
			size_t,
			ImVec2 at,
			float width,
			TextSelection& text) override
		{
			ImGui::SetCursorScreenPos(at);
			ImGui::BeginGroup();
			text.Text(second_id, second_text, plain, width);
			widgetText = { ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
			ImGui::EndGroup();

			return ImGui::GetItemRectSize().y;
		};

		ImRect widgetText{ };
	};

	struct Transcript final
	{
		Transcript()
		{
			m_screen.Clipboard() = untouched;
			Frames(settle_frames);
		};

		Transcript(const Transcript&) = delete;
		Transcript& operator=(const Transcript&) = delete;

		void Frames(int count)
		{
			for (int frame = 0; frame < count; ++frame)
				Frame();
		};

		void Move(ImVec2 point)
		{
			m_screen.Context()->IO.AddMousePosEvent(point.x, point.y);
			Frame();
		};

		void DragFrom(
			ImVec2 from,
			ImVec2 to)
		{
			Move(from);
			m_screen.Context()->IO.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			Frame();
			Move(to);
			m_screen.Context()->IO.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			Frame();
		};

		void Copy()
		{
			ImGuiIO& io = m_screen.Context()->IO;
			io.AddKeyEvent(ImGuiMod_Ctrl, true);
			io.AddKeyEvent(ImGuiKey_C, true);
			Frame();
			io.AddKeyEvent(ImGuiKey_C, false);
			io.AddKeyEvent(ImGuiMod_Ctrl, false);
			Frame();
		};

		// The top left of the transcript's content, where its first row starts.
		ImVec2 Origin() const
		{
			for (ImGuiWindow* const window : m_screen.Context()->Windows)
				if (std::string_view(window->Name).find(transcript_window) != std::string_view::npos)
					return window->DC.CursorStartPos;

			return { };
		};

		std::string& Clipboard() const { return m_screen.Clipboard(); };

		Rows rows;
		TranscriptView view;

	private:
		void Frame()
		{
			m_screen.Window(window_name, [this]()
			{
				view.Draw(rows, m_images, 0, false);
			});
		};

		const Testing::Headless m_screen{ Testing::Headless::Options{ .display = display } };
		ImageCache m_images;
	};

	constexpr const char* markdown_window = "Markdown";
	constexpr const char* markdown_id = "markdown";
	constexpr const char* code_markdown = "run `build.ps1` first";
	constexpr const char* strong_markdown = "**bold** words";
	constexpr ImU32 code_back = IM_COL32(255, 255, 255, 14);
	constexpr ImU32 strong_text = IM_COL32(255, 255, 255, 255);
	constexpr const char* fenced_markdown = "```py\nx = 1\n\ty = 2\n```";
	constexpr const char* fenced_code = "x = 1\n\ty = 2";
	constexpr float past_edge = 60;
	constexpr float half = 0.5f;
	constexpr float first_code_line = 1.5f;
	constexpr float second_code_line = 2.5f;
	constexpr float wheel_right = -3;
	constexpr size_t long_line_length = 400;

	// One piece of text drawn as Markdown, or as plain text to compare against.
	struct MarkdownScreen final
	{
		MarkdownScreen(
			std::string text,
			bool markdown)
			: m_text(std::move(text)),
			m_markdown(markdown)
		{
			m_screen.Clipboard() = untouched;

			for (int frame = 0; frame < settle_frames; ++frame)
				Frame();
		};

		MarkdownScreen(const MarkdownScreen&) = delete;
		MarkdownScreen& operator=(const MarkdownScreen&) = delete;

		// Whether the last frame drew anything in colour.
		bool Drew(ImU32 colour) const
		{
			const ImGuiWindow* const window = ImGui::FindWindowByName(markdown_window);

			for (const ImDrawVert& vertex : window->DrawList->VtxBuffer)
				if (vertex.col == colour)
					return true;

			return false;
		};

		void DragAcross()
		{
			Drag({ inset, inset }, { m_rect.GetWidth() - inset, m_rect.GetHeight() - inset });
		};

		// Drags between points from the text's top left.
		void Drag(
			ImVec2 from,
			ImVec2 to)
		{
			ImGuiIO& io = m_screen.Context()->IO;

			io.AddMousePosEvent(m_rect.Min.x + from.x, m_rect.Min.y + from.y);
			Frame();
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			Frame();
			io.AddMousePosEvent(m_rect.Min.x + to.x, m_rect.Min.y + to.y);
			Frame();
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			Frame();
		};

		void Click(ImVec2 at) { Drag(at, at); };

		void Hover(ImVec2 at)
		{
			m_screen.Context()->IO.AddMousePosEvent(m_rect.Min.x + at.x, m_rect.Min.y + at.y);
			Frame();
			Frame();
		};

		// Turns the wheel with shift held over a point from the text's top left.
		void ShiftWheel(
			ImVec2 at,
			float notches)
		{
			ImGuiIO& io = m_screen.Context()->IO;

			io.AddMousePosEvent(m_rect.Min.x + at.x, m_rect.Min.y + at.y);
			Frame();
			io.AddKeyEvent(ImGuiMod_Shift, true);
			io.AddMouseWheelEvent(0, notches);
			Frame();
			io.AddKeyEvent(ImGuiMod_Shift, false);
			Frame();
		};

		void Copy() { m_selection.Copy(); };
		void HoverEach() { m_screen.HoverEach([this]() { Frame(); }); };

		std::string& Clipboard() const { return m_screen.Clipboard(); };
		std::vector<std::string> TakeConflicts() const { return m_screen.TakeConflicts(); };
		const std::string& Selected() const { return m_selection.Selected(); };
		float Line() const { return m_line; };
		ImGuiMouseCursor Cursor() const { return m_cursor; };

	private:
		void Frame()
		{
			m_screen.Window(markdown_window, [this]()
			{
				m_line = ImGui::GetTextLineHeight();
				m_selection.Begin();

				if (m_markdown)
					m_selection.Markdown(markdown_id, m_text, plain, piece_width);
				else m_selection.Text(markdown_id, m_text, plain, piece_width);

				m_rect = { ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
				m_selection.End();
				m_cursor = ImGui::GetMouseCursor();
			});
		};

		const Testing::Headless m_screen{ Testing::Headless::Options{ .display = display } };
		const std::string m_text;
		const bool m_markdown;
		TextSelection m_selection;
		ImRect m_rect{ };
		float m_line = 0;
		ImGuiMouseCursor m_cursor = ImGuiMouseCursor_Arrow;
	};
};

#pragma endregion

TEST_SUITE("TextSelection")
{
	TEST_CASE("dragging across two pieces selects both, joined by a line break, and Copy puts it on the clipboard")
	{
		Screen screen;

		screen.DragFrom(Screen::Start(screen.Rect(first_id)), Screen::End(screen.Rect(second_id)));

		CHECK(screen.selection.Selected() == std::string(first_text) + "\n" + second_text);
		CHECK(screen.selection.Copy());
		CHECK(screen.Clipboard() == std::string(first_text) + "\n" + second_text);
	};

	TEST_CASE("dragging backwards selects the same text")
	{
		Screen screen;

		screen.DragFrom(Screen::End(screen.Rect(second_id)), Screen::Start(screen.Rect(first_id)));

		CHECK(screen.selection.Selected() == std::string(first_text) + "\n" + second_text);
	};

	TEST_CASE("a drag inside one piece selects the text from where it was pressed")
	{
		Screen screen;
		const ImRect first = screen.Rect(first_id);

		const float halfText = ImGui::CalcTextSize(first_text).x / 2;

		screen.DragFrom(Screen::Start(first), { first.Min.x + halfText, Screen::Middle(first).y });

		const std::string& selected = screen.selection.Selected();

		CHECK_FALSE(selected.empty());
		CHECK(selected.size() < std::string_view(first_text).size());
		CHECK(std::string_view(first_text).starts_with(selected));
	};

	TEST_CASE("a drag inside a piece beside another selects only its own text")
	{
		Screen screen;

		screen.drawBeside = true;
		screen.Frames(settle_frames);

		const ImRect beside = screen.Rect(beside_id);

		screen.DragFrom(Screen::Start(beside), Screen::End(beside));
		CHECK(screen.selection.Selected() == beside_text);

		screen.DragFrom(Screen::Start(screen.Rect(lead_id)), Screen::End(beside));
		CHECK(screen.selection.Selected() == std::string(lead_text) + " " + lead_body + "\n" + beside_text);

		screen.DragFrom(Screen::End(beside), Screen::Start(screen.Rect(lead_id)));
		CHECK(screen.selection.Selected() == std::string(lead_text) + " " + lead_body + "\n" + beside_text);
	};

	TEST_CASE("a piece drawn in a pushed font is hit tested in that font, not the one current at End")
	{
		Screen screen;
		screen.firstScale = larger_font;
		screen.Frames(settle_frames);

		const ImRect first = screen.Rect(first_id);
		const std::string_view word = std::string_view(first_text).substr(0, std::string_view(first_text).find(' '));
		const float wordWidth = ImGui::GetFont()->CalcTextSizeA(screen.firstFontSize, FLT_MAX, 0, word.data(), word.data() + word.size()).x;

		screen.DragFrom(Screen::Start(first), { first.Min.x + wordWidth, Screen::Start(first).y });

		CHECK(screen.selection.Selected() == word);
	};

	TEST_CASE("the selection is highlighted")
	{
		Screen screen;

		CHECK_FALSE(screen.Highlighted());
		screen.DragFrom(Screen::Start(screen.Rect(first_id)), Screen::End(screen.Rect(second_id)));
		screen.Frames(settle_frames);

		CHECK(screen.Highlighted());
	};

	TEST_CASE("a drag over a button does not press it")
	{
		Screen screen;

		screen.DragFrom(Screen::Start(screen.Rect(first_id)), Screen::Middle(screen.Rect(button_label)));

		CHECK(screen.pressed == 0);
		CHECK_FALSE(screen.selection.Selected().empty());
	};

	TEST_CASE("a click on a button still presses it, and clears the selection")
	{
		Screen screen;

		screen.DragFrom(Screen::Start(screen.Rect(first_id)), Screen::End(screen.Rect(second_id)));
		screen.ClickAt(Screen::Middle(screen.Rect(button_label)));

		CHECK(screen.pressed == 1);
		CHECK(screen.selection.Selected().empty());
	};

	TEST_CASE("a click with no drag selects nothing, and Copy leaves the clipboard alone")
	{
		Screen screen;

		screen.ClickAt(Screen::Middle(screen.Rect(first_id)));

		CHECK(screen.selection.Selected().empty());
		CHECK_FALSE(screen.selection.Copy());
		CHECK(screen.Clipboard() == untouched);
	};

	TEST_CASE("a click elsewhere clears the selection")
	{
		Screen screen;

		screen.DragFrom(Screen::Start(screen.Rect(first_id)), Screen::End(screen.Rect(second_id)));
		screen.ClickAt(away);

		CHECK(screen.selection.Selected().empty());
	};

	TEST_CASE("Clear forgets the selection")
	{
		Screen screen;

		screen.DragFrom(Screen::Start(screen.Rect(first_id)), Screen::End(screen.Rect(second_id)));
		screen.selection.Clear();

		CHECK(screen.selection.Selected().empty());
		CHECK_FALSE(screen.selection.Copy());
	};

	TEST_CASE("a lead starts its piece's text, a space after it")
	{
		Screen screen;
		const ImRect lead = screen.Rect(lead_id);

		screen.DragFrom(Screen::Start(lead), Screen::End(lead));

		CHECK(screen.selection.Selected() == std::string(lead_text) + " " + lead_body);
	};

	TEST_CASE("lines in a child window are selected and copied as they are")
	{
		Screen screen;
		const ImRect lines = screen.Rect(lines_id);

		screen.DragFrom(Screen::Start(lines), Screen::End(lines));

		CHECK(screen.selection.Selected() == lines_text);
	};

	TEST_CASE("a drag from text into the document carries on into its lines")
	{
		Screen screen;

		screen.DragFrom(Screen::Start(screen.Rect(lead_id)), Screen::End(screen.Rect(lines_id)));

		CHECK(screen.selection.Selected() == std::string(lead_text) + " " + lead_body + "\n" + lines_text);
	};

	TEST_CASE("a press on a piece is reported for the frame it happens in")
	{
		Screen screen;

		screen.Press(Screen::Start(screen.Rect(first_id)));
		CHECK(screen.pressedPiece);

		screen.Release();
		CHECK_FALSE(screen.pressedPiece);
	};

	TEST_CASE("the text cursor shows over a piece")
	{
		Screen screen;

		screen.Move(Screen::Middle(screen.Rect(first_id)));
		screen.Move(Screen::Middle(screen.Rect(first_id)));

		CHECK(screen.Cursor() == ImGuiMouseCursor_TextInput);
	};

	TEST_CASE("a piece placed out of view is laid out once, not every frame")
	{
		Screen screen;

		for (int line = 0; line < out_of_view_lines; ++line)
			screen.outOfView += "line " + std::to_string(line) + "\n";

		const std::function<void()> frame = [&screen]() { screen.Frames(1); };
		const double layout = Loom::Testing::CheapestMs({ frame }, 1)[0];
		const double drawn = Loom::Testing::CheapestMs({ frame }, timed_frames)[0];

		CHECK(drawn * layout_to_frame_ratio < layout);
	};

	TEST_CASE("the selection is kept while one of its pieces is not drawn")
	{
		Screen screen;

		screen.DragFrom(Screen::Start(screen.Rect(first_id)), Screen::End(screen.Rect(second_id)));
		screen.drawSecond = false;
		screen.Frames(settle_frames);

		CHECK(screen.selection.Selected() == std::string(first_text) + "\n" + second_text);
	};

	TEST_CASE("Markdown draws a code span on its background, where Text draws the backticks as they are")
	{
		CHECK(MarkdownScreen(code_markdown, true).Drew(code_back));
		CHECK_FALSE(MarkdownScreen(code_markdown, false).Drew(code_back));
	};

	TEST_CASE("Markdown draws bold words in the strong colour, where Text draws them plain")
	{
		CHECK(MarkdownScreen(strong_markdown, true).Drew(strong_text));
		CHECK_FALSE(MarkdownScreen(strong_markdown, false).Drew(strong_text));
	};

	TEST_CASE("Markdown text is selected by a drag and copied")
	{
		MarkdownScreen screen(strong_markdown, true);

		screen.DragAcross();
		screen.Copy();

		CHECK(screen.Clipboard().find("bold") != std::string::npos);
		CHECK(screen.Clipboard().find("words") != std::string::npos);
	};

	TEST_CASE("a code block's copy button copies its code as written and starts no selection")
	{
		MarkdownScreen screen(fenced_markdown, true);
		const float line = screen.Line();

		screen.Click({ piece_width - line * half, line * half });

		CHECK(screen.Clipboard() == fenced_code);
		CHECK(screen.Selected().empty());
	};

	TEST_CASE("a code block's copy button shows a hand, and its lines a text cursor")
	{
		MarkdownScreen screen(fenced_markdown, true);
		const float line = screen.Line();

		screen.Hover({ piece_width - line * half, line * half });

		CHECK(screen.Cursor() == ImGuiMouseCursor_Hand);

		screen.Hover({ inset, line * first_code_line });

		CHECK(screen.Cursor() == ImGuiMouseCursor_TextInput);
	};

	TEST_CASE("a drag in a code block from left of its lines to past their right copies them exactly")
	{
		MarkdownScreen screen(fenced_markdown, true);
		const float line = screen.Line();

		screen.Drag({ inset, line * first_code_line }, { piece_width + past_edge, line * second_code_line });
		screen.Copy();

		CHECK(screen.Clipboard() == fenced_code);
	};

	TEST_CASE("shift and the wheel over a long code line scroll it, and a drag then starts where it shows")
	{
		std::string words;

		for (size_t word = 0; words.size() < long_line_length; word++)
			words += "w" + std::to_string(word) + " ";

		MarkdownScreen screen("```\n" + words + "\n```", true);
		const float line = screen.Line();
		const ImVec2 left = { inset, line * first_code_line };
		const ImVec2 right = { piece_width - inset, line * first_code_line };

		screen.Drag(left, right);

		CHECK(words.find(screen.Selected()) == 0);

		screen.ShiftWheel(right, wheel_right);
		screen.Drag(left, right);

		CHECK(screen.Selected().size() > 1);
		CHECK(words.find(screen.Selected()) > 0);
		CHECK(words.find(screen.Selected()) != std::string::npos);
	};
};

TEST_SUITE("TranscriptView")
{
	TEST_CASE("hovering each piece, button and child of a selection counts each item under its ID once")
	{
		Screen screen;

		screen.HoverEach();

		CHECK(screen.TakeConflicts().empty());
	};

	TEST_CASE("hovering a Markdown piece, its code block's lines and copy button included, counts it under its ID once")
	{
		MarkdownScreen screen(fenced_markdown, true);
		const float line = screen.Line();

		screen.HoverEach();
		screen.Hover({ inset, line * first_code_line });
		screen.Hover({ piece_width - line * half, line * half });

		CHECK(screen.TakeConflicts().empty());
	};

	TEST_CASE("Ctrl+C copies text selected in a widget row")
	{
		Transcript transcript;
		const ImRect text = transcript.rows.widgetText;

		transcript.DragFrom(Screen::Start(text), Screen::End(text));
		transcript.Copy();

		CHECK(transcript.Clipboard() == second_text);
	};

	TEST_CASE("selecting in a widget row clears the transcript's own selection")
	{
		Transcript transcript;
		const ImVec2 origin = transcript.Origin();
		const ImRect text = transcript.rows.widgetText;

		transcript.DragFrom({ origin.x + inset, origin.y + inset }, { text.Min.x - inset, text.Min.y - inset });
		transcript.DragFrom(Screen::Start(text), Screen::End(text));
		transcript.Copy();

		CHECK(transcript.Clipboard() == second_text);
	};

	TEST_CASE("selecting transcript text clears a widget row's selection")
	{
		Transcript transcript;
		const ImVec2 origin = transcript.Origin();
		const ImRect text = transcript.rows.widgetText;

		transcript.DragFrom(Screen::Start(text), Screen::End(text));
		transcript.DragFrom({ origin.x + inset, origin.y + inset }, { origin.x + piece_width, origin.y + inset });
		transcript.Copy();

		CHECK(transcript.Clipboard() != second_text);
		CHECK(std::string_view(first_text).starts_with(transcript.Clipboard()));
	};
};
