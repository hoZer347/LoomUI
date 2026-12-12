#include "doctest.h"

#include "ImageCache.h"
#include "TranscriptView.h"

#include "Testing/Headless.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace Loom;
using Kind = TranscriptView::Row::Kind;

#pragma region Harness

namespace
{
	constexpr const char* window_name = "View";
	constexpr const char* transcript_name = "Transcript";
	constexpr const char* untouched = "untouched";
	constexpr ImVec2 display = { 800, 600 };
	constexpr float footer_height = 120;
	constexpr int settle_frames = 3;
	constexpr int edge_frames = 10;
	constexpr float edge = 2;
	constexpr int long_rows = 200;
	constexpr float wheel_up = 3;
	constexpr float wheel_to_bottom = -100000;
	constexpr float stick_slack = 4;
	constexpr float lead_width = 40;
	constexpr float pad_height = 10;
	constexpr float widget_height = 90;
	constexpr float grown_height = 300;
	constexpr float row_gap = 10;
	constexpr float narrow_width = 160;
	constexpr float inside_bullet = 30;
	constexpr float inside_code = 40;
	constexpr float second_line = 2;
	constexpr float third_line = 3.5f;
	constexpr std::string_view tooltip_prefix = "##Tooltip";
	constexpr std::string_view fenced_row = "```cpp\nint a = 1;\n\n\tif (a) a++;\n```";
	constexpr std::string_view intro = "Intro words";
	constexpr std::string_view fenced_code = "int a = 1;\n\n\tif (a) a++;";
	constexpr float half = 0.5f;
	constexpr float past_edge = 60;
	constexpr float first_code_line = 1.5f;
	constexpr float last_code_line = 3.5f;
	constexpr float bar_top = 2;
	constexpr float bar_inset = 3;
	constexpr float frame_inset = 12;
	constexpr float wheel_right = -3;
	constexpr size_t long_line_length = 600;

	struct Item final
	{
		Kind kind = Kind::Plain;
		std::string text;
		std::string detail;
		std::string header;
		bool open = false;
		bool boxed = false;
		bool link = false;
		bool hidden = false;
		float lead = 0;
		float pad = 0;
		float tall = 0;
		uint32_t revision = 0;
	};

	struct Lead final
	{
		size_t index = 0;
		ImVec2 at{ };
	};

	// A test adapter: rows held as strings, recording what the view asks of them.
	struct Rows final : TranscriptView::Source
	{
		size_t Count() const override { return lines.size(); };

		TranscriptView::Row At(size_t index) const override
		{
			const Item& line = lines[index];
			TranscriptView::Row row;
			row.kind = line.kind;
			row.revision = line.revision;
			row.open = line.open;
			row.boxed = line.boxed;
			row.link = line.link;
			row.hidden = line.hidden;
			row.lead = line.lead;
			row.pad = line.pad;
			row.text = line.text;
			row.detail = line.detail;
			row.colour = IM_COL32_WHITE;
			row.headerColour = IM_COL32_WHITE;

			return row;
		};

		std::string Header(size_t index) const override { return lines[index].header; };

		void SetOpen(
			size_t index,
			bool open) override
		{
			toggled.push_back(index);
			lines[index].open = open;
			lines[index].revision++;
		};

		void Activate(size_t index) override { activated.push_back(index); };

		void OpenLink(std::string_view url) override { opened.emplace_back(url); };

		float DrawWidget(
			size_t index,
			ImVec2 at,
			float width,
			TextSelection& text) override
		{
			const Item& line = lines[index];

			widgets.push_back({ index, at });
			widgetWidth = width;

			if (ImGui::Button(line.text.c_str(), { width, line.tall }))
				pressed.push_back(index);

			return line.tall;
		};

		void DrawLead(
			size_t index,
			ImVec2 at) const override
		{
			leads.push_back({ index, at });
		};

		Item& Add(
			Kind kind,
			std::string text,
			std::string detail = { },
			bool open = false)
		{
			Item line;
			line.kind = kind;
			line.text = std::move(text);
			line.detail = std::move(detail);
			line.header = "Read";
			line.open = open;
			lines.push_back(std::move(line));

			return lines.back();
		};

		std::vector<Item> lines;
		std::vector<size_t> toggled;
		std::vector<size_t> activated;
		std::vector<std::string> opened;
		std::vector<size_t> pressed;
		std::vector<Lead> widgets;
		float widgetWidth = 0;
		mutable std::vector<Lead> leads;
	};

	struct View final
	{
		View()
		{
			m_screen.Clipboard() = untouched;
			Frames(settle_frames);
		};

		View(const View&) = delete;
		View& operator=(const View&) = delete;

		void Frames(int count)
		{
			for (int frame = 0; frame < count; ++frame)
				Frame();
		};

		ImGuiWindow* Transcript() const
		{
			for (ImGuiWindow* const window : m_screen.Context()->Windows)
				if (std::string_view(window->Name).find(transcript_name) != std::string_view::npos)
					return window;

			return nullptr;
		};

		// A point in the transcript, from the top left of its content.
		ImVec2 At(ImVec2 offset) const
		{
			const ImVec2 origin = Transcript()->DC.CursorStartPos;

			return { origin.x + offset.x, origin.y + offset.y };
		};

		// The bottom right corner of the transcript, past every short row.
		ImVec2 Corner() const
		{
			const ImRect inner = Transcript()->InnerRect;

			return { inner.Max.x - edge, inner.Max.y - edge };
		};

		ImVec2 Middle() const
		{
			const ImRect inner = Transcript()->InnerRect;

			return { (inner.Min.x + inner.Max.x) / 2, (inner.Min.y + inner.Max.y) / 2 };
		};

		// A point in the footer, below the transcript.
		ImVec2 Footer() const
		{
			const ImRect inner = Transcript()->InnerRect;

			return { inner.Min.x + edge, inner.Max.y + footer_height / 2 };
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

		void Wheel(float rows)
		{
			m_screen.Context()->IO.AddMouseWheelEvent(0, rows);
			Frames(settle_frames);
		};

		void ShiftWheel(
			ImVec2 point,
			float notches)
		{
			ImGuiIO& io = m_screen.Context()->IO;

			Move(point);
			io.AddKeyEvent(ImGuiMod_Shift, true);
			io.AddMouseWheelEvent(0, notches);
			Frame();
			io.AddKeyEvent(ImGuiMod_Shift, false);
			Frames(settle_frames);
		};

		// The width rows are laid out in.
		float Width() const { return Transcript()->WorkRect.Max.x - Transcript()->DC.CursorStartPos.x; };

		void AddRows(int count)
		{
			for (int row = 0; row < count; ++row)
				rows.Add(Kind::Plain, "row " + std::to_string(row));

			Frames(settle_frames);
		};

		// What the source was asked to draw in front of rows in one frame.
		std::vector<Lead> Leads()
		{
			rows.leads.clear();
			Frame();

			return rows.leads;
		};

		bool Following() const { return Scroll() >= ScrollMax() - stick_slack; };
		float Height() const { return Transcript()->ContentSize.y; };
		float Scroll() const { return Transcript()->Scroll.y; };
		float ScrollMax() const { return Transcript()->ScrollMax.y; };
		std::string& Clipboard() const { return m_screen.Clipboard(); };
		float Line() const { return m_line; };
		ImGuiMouseCursor Cursor() const { return m_screen.Context()->MouseCursor; };

		// The tooltip shown this frame, else null.
		ImGuiWindow* Tooltip() const
		{
			for (ImGuiWindow* const window : m_screen.Context()->Windows)
				if (std::string_view(window->Name).starts_with(tooltip_prefix) && window->Active)
					return window;

			return nullptr;
		};

		// A point on the first line, just inside the text after lead.
		ImVec2 After(std::string_view lead) const
		{
			return At({ ImGui::CalcTextSize(lead.data(), lead.data() + lead.size()).x + edge, m_line / 2 });
		};

		Rows rows;
		TranscriptView view;
		bool working = false;

	private:
		void Frame()
		{
			m_screen.Window(window_name, [this]()
			{
				m_line = ImGui::GetTextLineHeightWithSpacing();
				view.Draw(rows, m_images, footer_height, working);
			});
		};

		const Loom::Testing::Headless m_screen{ Loom::Testing::Headless::Options{ display } };
		ImageCache m_images{ };
		float m_line = 0;
	};
};

#pragma endregion

TEST_SUITE("Loom TranscriptView")
{
	#pragma region Empty

	TEST_CASE("an empty view leaves the footer below it and copies nothing")
	{
		View view;

		REQUIRE(view.Transcript() != nullptr);
		CHECK(view.Transcript()->Size.y == doctest::Approx(display.y - ImGui::GetStyle().WindowPadding.y * 2 - footer_height));

		view.ClickAt(view.At({ 1, 1 }));
		view.Copy();
		view.DragFrom(view.At({ 1, 1 }), view.Corner());
		view.Copy();

		CHECK(view.Clipboard() == untouched);
		CHECK(view.rows.toggled.empty());
		CHECK(view.rows.activated.empty());
	};

	TEST_CASE("working draws a label after the last row, even with none")
	{
		View view;
		const int idle = view.Transcript()->DrawList->VtxBuffer.Size;

		view.working = true;
		view.Frames(settle_frames);

		CHECK(view.Transcript()->DrawList->VtxBuffer.Size > idle);
	};

	#pragma endregion

	#pragma region Selection

	TEST_CASE("a drag across rows copies each row's text with a blank line between, skipping a closed folding row")
	{
		View view;
		view.rows.Add(Kind::Plain, "hello").boxed = true;
		view.rows.Add(Kind::Markdown, "alpha");
		view.rows.Add(Kind::Folding, "file.txt", "secret");
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);

		view.DragFrom(view.At({ 1, 1 }), view.Corner());
		view.Copy();

		CHECK(view.Clipboard() == "hello\n\nalpha\n\nbeta");
	};

	TEST_CASE("a drag across an open folding row copies its detail, not its header or text")
	{
		View view;
		view.rows.Add(Kind::Markdown, "alpha");
		view.rows.Add(Kind::Folding, "file.txt", "secret", true);
		view.rows.Add(Kind::Markdown, "beta");
		view.Frames(settle_frames);

		view.DragFrom(view.At({ 1, 1 }), view.Corner());
		view.Copy();

		CHECK(view.Clipboard() == "alpha\n\nsecret\n\nbeta");
	};

	TEST_CASE("a drag upwards copies the same as one downwards")
	{
		View view;
		view.rows.Add(Kind::Markdown, "alpha");
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);

		view.DragFrom(view.Corner(), view.At({ 1, 1 }));
		view.Copy();

		CHECK(view.Clipboard() == "alpha\n\nbeta");
	};

	TEST_CASE("a click without a drag copies the whole row under the mouse")
	{
		View view;
		view.rows.Add(Kind::Markdown, "alpha");
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);

		view.ClickAt(view.At({ 1, 1 }));
		view.Copy();

		CHECK(view.Clipboard() == "alpha");

		view.ClickAt(view.Corner());
		view.Copy();

		CHECK(view.Clipboard() == "beta");
	};

	TEST_CASE("a click copies a closed folding row's text and an open one's detail")
	{
		View view;
		view.rows.Add(Kind::Folding, "file.txt", "secret");
		view.Frames(settle_frames);

		view.ClickAt(view.Corner());
		view.Copy();

		CHECK(view.Clipboard() == "file.txt");

		view.rows.lines[0].open = true;
		view.rows.lines[0].revision++;
		view.Frames(settle_frames);
		view.ClickAt(view.Corner());
		view.Copy();

		CHECK(view.Clipboard() == "secret");
	};

	TEST_CASE("a row's new text is laid out again when its revision moves on")
	{
		View view;
		view.rows.Add(Kind::Markdown, "alpha");
		view.Frames(settle_frames);

		view.rows.lines[0].text = "alpha and more";
		view.rows.lines[0].revision++;
		view.Frames(settle_frames);
		view.DragFrom(view.At({ 1, 1 }), view.Corner());
		view.Copy();

		CHECK(view.Clipboard() == "alpha and more");
	};

	TEST_CASE("rows removed under a selection copy what is left")
	{
		View view;
		view.rows.Add(Kind::Markdown, "alpha");
		view.rows.Add(Kind::Plain, "beta");
		view.rows.Add(Kind::Plain, "gamma");
		view.Frames(settle_frames);

		view.DragFrom(view.At({ 1, 1 }), view.Corner());
		view.Move(view.Footer());
		view.rows.lines.resize(1);
		view.Frames(settle_frames);
		view.Copy();

		CHECK(view.Clipboard() == "alpha");
	};

	TEST_CASE("a hovered row that was removed copies nothing")
	{
		View view;
		view.rows.Add(Kind::Markdown, "alpha");
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);

		view.ClickAt(view.Corner());
		view.Move(view.Footer());
		view.rows.lines.clear();
		view.Frames(settle_frames);
		view.Copy();

		CHECK(view.Clipboard() == untouched);
	};

	TEST_CASE("reset forgets the selection")
	{
		View view;
		view.rows.Add(Kind::Markdown, "alpha");
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);

		view.DragFrom(view.At({ 1, 1 }), view.Corner());
		view.view.Reset();
		view.Frames(settle_frames);
		view.Copy();

		CHECK(view.Clipboard() == "beta");
	};

	#pragma endregion

	#pragma region Folding and links

	TEST_CASE("clicking a folding row's header asks to open it and clicking again to close it")
	{
		View view;
		view.rows.Add(Kind::Folding, "file.txt", "secret");
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);

		view.ClickAt(view.At({ 1, view.Line() / 2 }));

		REQUIRE(view.rows.toggled == std::vector<size_t>{ 0 });
		CHECK(view.rows.lines[0].open);

		view.ClickAt(view.At({ 1, view.Line() / 2 }));

		CHECK(view.rows.toggled == std::vector<size_t>{ 0, 0 });
		CHECK_FALSE(view.rows.lines[0].open);
	};

	TEST_CASE("a click below a folding row's header, or on a row that does not fold, opens nothing")
	{
		View view;
		view.rows.Add(Kind::Folding, "file.txt", "secret", true);
		view.Frames(settle_frames);

		view.ClickAt(view.At({ 1, view.Line() * 1.5f }));

		CHECK(view.rows.toggled.empty());

		view.rows.lines[0].kind = Kind::Plain;
		view.rows.lines[0].revision++;
		view.Frames(settle_frames);
		view.ClickAt(view.At({ 1, view.Line() / 2 }));

		CHECK(view.rows.toggled.empty());
	};

	TEST_CASE("a drag starting on a folding row's header does not open it")
	{
		View view;
		view.rows.Add(Kind::Folding, "file.txt", "secret");
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);

		view.DragFrom(view.At({ 1, view.Line() / 2 }), view.Corner());

		CHECK(view.rows.toggled.empty());
	};

	TEST_CASE("opening a folding row pushes the rows after it down")
	{
		View view;
		view.rows.Add(Kind::Folding, "file.txt", "one\ntwo\nthree\nfour");
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);

		const ImVec2 below = view.At({ 1, view.Line() * 3 });
		view.ClickAt(below);
		view.Copy();

		CHECK(view.Clipboard() == "beta");

		view.rows.lines[0].open = true;
		view.rows.lines[0].revision++;
		view.Frames(settle_frames);
		view.ClickAt(below);
		view.Copy();

		CHECK(view.Clipboard() == "one\ntwo\nthree\nfour");
	};

	TEST_CASE("a click on a link row's text activates it, and a click off the text does not")
	{
		View view;
		view.rows.Add(Kind::Plain, "Task finished").link = true;
		view.Frames(settle_frames);

		view.ClickAt(view.Corner());

		CHECK(view.rows.activated.empty());

		view.ClickAt(view.At({ 1, view.Line() / 2 }));

		CHECK(view.rows.activated == std::vector<size_t>{ 0 });
	};

	TEST_CASE("hovering a link row's text shows the hand")
	{
		View view;
		view.rows.Add(Kind::Plain, "Task finished").link = true;
		view.Frames(settle_frames);

		view.Move(view.At({ 1, view.Line() / 2 }));

		CHECK(view.Cursor() == ImGuiMouseCursor_Hand);

		view.Move(view.Corner());

		CHECK(view.Cursor() != ImGuiMouseCursor_Hand);
	};

	TEST_CASE("a row that is not a link never activates")
	{
		View view;
		view.rows.Add(Kind::Plain, "Plain note");
		view.Frames(settle_frames);

		view.ClickAt(view.At({ 1, view.Line() / 2 }));

		CHECK(view.rows.activated.empty());
	};

	#pragma endregion

	#pragma region Text links

	TEST_CASE("a click on a markdown link opens its URL, and a click on the words around it does not")
	{
		View view;
		view.rows.Add(Kind::Markdown, "see [docs](https://a.com/x?id=1) now");
		view.Frames(settle_frames);

		view.ClickAt(view.After(""));

		CHECK(view.rows.opened.empty());

		view.ClickAt(view.After("see "));

		CHECK(view.rows.opened == std::vector<std::string>{ "https://a.com/x?id=1" });
		CHECK(view.rows.activated.empty());
	};

	TEST_CASE("a click on a bare URL in a bullet opens it")
	{
		View view;
		view.rows.Add(Kind::Markdown, "- https://b.com");
		view.Frames(settle_frames);

		view.ClickAt(view.At({ inside_bullet, view.Line() / 2 }));

		CHECK(view.rows.opened == std::vector<std::string>{ "https://b.com" });
	};

	TEST_CASE("a link wrapped onto later lines opens from each of them")
	{
		const std::string url = "https://example.com/a/long/path/that/wraps/over/several/lines/of/text";

		View view;
		view.rows.Add(Kind::Markdown, url).lead = view.Transcript()->InnerRect.GetWidth() - narrow_width;
		view.Frames(settle_frames);

		const float left = view.Transcript()->InnerRect.GetWidth() - narrow_width + edge;

		REQUIRE(view.Height() > view.Line() * 3);

		for (int row = 0; row < 3; ++row)
			view.ClickAt(view.At({ left, view.Line() * (row + 0.5f) }));

		CHECK(view.rows.opened == std::vector<std::string>(3, url));
	};

	TEST_CASE("a link that is not http or https never opens")
	{
		View view;
		view.rows.Add(Kind::Markdown, "<javascript:alert(1)>");
		view.rows.Add(Kind::Markdown, "[a](file:///C:/Windows/notepad.exe)");
		view.rows.Add(Kind::Markdown, "[b](ms-settings:display)");
		view.Frames(settle_frames);

		const ImVec2 first = view.After("");

		for (int row = 0; row < 3; ++row)
			view.ClickAt({ first.x, first.y + (view.Line() + row_gap) * row });

		CHECK(view.rows.opened.empty());
	};

	TEST_CASE("hovering a link shows the hand and its URL, and plain words show neither")
	{
		const std::string url = "https://www.smogon.com/forums/goto/post?id=9728723";

		View view;
		view.rows.Add(Kind::Markdown, "see [Smogon](" + url + ")");
		view.Frames(settle_frames);

		view.Move(view.After("see "));
		view.Frames(1);

		CHECK(view.Cursor() == ImGuiMouseCursor_Hand);
		REQUIRE(view.Tooltip() != nullptr);
		CHECK(view.Tooltip()->ContentSize.x == doctest::Approx(ImGui::CalcTextSize(url.c_str()).x));

		view.Move(view.After(""));

		CHECK(view.Cursor() != ImGuiMouseCursor_Hand);
		CHECK(view.Tooltip() == nullptr);
	};

	TEST_CASE("a drag that starts on a link selects instead of opening it")
	{
		View view;
		view.rows.Add(Kind::Markdown, "see [docs](https://a.com) now");
		view.Frames(settle_frames);

		view.DragFrom(view.After("see "), view.Corner());
		view.Copy();

		CHECK(view.rows.opened.empty());
		CHECK(view.Clipboard() != untouched);
	};

	TEST_CASE("a link in a code span is plain text that does not open")
	{
		View view;
		view.rows.Add(Kind::Markdown, "`https://a.com`");
		view.Frames(settle_frames);

		view.ClickAt(view.After("h"));
		view.Move(view.After("h"));

		CHECK(view.rows.opened.empty());
		CHECK(view.Cursor() != ImGuiMouseCursor_Hand);
	};

	#pragma endregion

	#pragma region Hidden rows and leads

	TEST_CASE("a hidden row takes no room, draws nothing in front and is left out of what is copied")
	{
		View view;
		view.rows.Add(Kind::Markdown, "alpha");
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);
		const float shown = view.Height();

		Item& ghost = view.rows.Add(Kind::Plain, "ghost");
		view.Frames(settle_frames);

		CHECK(view.Height() > shown);

		ghost.hidden = true;
		view.Frames(settle_frames);

		CHECK(view.Height() == doctest::Approx(shown));

		for (const Lead& lead : view.Leads())
			CHECK(lead.index != 2);

		view.DragFrom(view.At({ 1, 1 }), view.Corner());
		view.Copy();

		CHECK(view.Clipboard() == "alpha\n\nbeta");
	};

	TEST_CASE("a hidden folding row takes no room")
	{
		View view;
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);
		const float shown = view.Height();

		view.rows.Add(Kind::Folding, "file.txt", "secret", true).hidden = true;
		view.Frames(settle_frames);

		CHECK(view.Height() == doctest::Approx(shown));
	};

	TEST_CASE("a row's lead moves its text right and its pad sets it down")
	{
		View view;
		Item& note = view.rows.Add(Kind::Plain, "Task finished");
		note.link = true;
		view.Frames(settle_frames);
		const float flat = view.Height();

		note.lead = lead_width;
		note.pad = pad_height;
		view.Frames(settle_frames);

		CHECK(view.Height() == doctest::Approx(flat + pad_height * 2));

		view.ClickAt(view.At({ 1, pad_height + view.Line() / 2 }));

		CHECK(view.rows.activated.empty());

		view.ClickAt(view.At({ lead_width + 1, pad_height + view.Line() / 2 }));

		CHECK(view.rows.activated == std::vector<size_t>{ 0 });
	};

	TEST_CASE("a boxed row ignores its lead and pad")
	{
		View view;
		Item& said = view.rows.Add(Kind::Plain, "hello");
		said.boxed = true;
		view.Frames(settle_frames);
		const float boxed = view.Height();

		said.lead = lead_width;
		said.pad = pad_height;
		view.Frames(settle_frames);

		CHECK(view.Height() == doctest::Approx(boxed));
	};

	TEST_CASE("the source draws in front of each shown row that does not fold, at its top left")
	{
		View view;
		view.rows.Add(Kind::Plain, "alpha");
		view.rows.Add(Kind::Folding, "file.txt", "secret");
		view.rows.Add(Kind::Plain, "ghost").hidden = true;
		view.rows.Add(Kind::Markdown, "beta");
		view.Frames(settle_frames);

		const std::vector<Lead> leads = view.Leads();
		const ImVec2 origin = view.At({ 0, 0 });

		REQUIRE(leads.size() == 2);
		CHECK(leads[0].index == 0);
		CHECK(leads[0].at.x == doctest::Approx(origin.x));
		CHECK(leads[0].at.y == doctest::Approx(origin.y));
		CHECK(leads[1].index == 3);
		CHECK(leads[1].at.x == doctest::Approx(origin.x));
		CHECK(leads[1].at.y > origin.y + view.Line());
	};

	#pragma endregion

	#pragma region Widget rows

	TEST_CASE("the source draws a widget row whole, at its top left and the full width")
	{
		View view;
		view.rows.Add(Kind::Plain, "alpha");
		view.rows.Add(Kind::Widget, "Card").tall = widget_height;
		view.Frames(settle_frames);

		view.rows.widgets.clear();
		view.Frames(1);

		REQUIRE(view.rows.widgets.size() == 1);
		CHECK(view.rows.widgets[0].index == 1);
		CHECK(view.rows.widgets[0].at.x == doctest::Approx(view.At({ 0, 0 }).x));
		CHECK(view.rows.widgets[0].at.y > view.At({ 0, 0 }).y);
		CHECK(view.rows.widgetWidth > 0);
		CHECK(view.Leads().size() == 1);
	};

	TEST_CASE("the height a widget row used pushes the rows after it down, and follows it when it changes")
	{
		View view;
		Item& card = view.rows.Add(Kind::Widget, "Card");
		card.tall = widget_height;
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);

		const ImVec2 below = view.At({ 1, widget_height + row_gap + view.Line() / 2 });
		view.ClickAt(below);
		view.Copy();
		CHECK(view.Clipboard() == "beta");

		view.rows.lines[0].tall = grown_height;
		view.Frames(settle_frames);
		view.Clipboard() = untouched;
		view.ClickAt(below);
		view.Copy();
		CHECK(view.Clipboard() == untouched);

		view.ClickAt(view.At({ 1, grown_height + row_gap + view.Line() / 2 }));
		view.Copy();
		CHECK(view.Clipboard() == "beta");
	};

	TEST_CASE("a click on a widget row reaches its items and starts no selection or copy")
	{
		View view;
		view.rows.Add(Kind::Widget, "Card").tall = widget_height;
		view.Frames(settle_frames);

		view.ClickAt(view.At({ widget_height / 2, widget_height / 2 }));
		view.Copy();

		CHECK(view.rows.pressed == std::vector<size_t>{ 0 });
		CHECK(view.Clipboard() == untouched);
		CHECK(view.rows.activated.empty());
		CHECK(view.rows.toggled.empty());
	};

	TEST_CASE("a drag across a widget row copies the rows around it and leaves it out")
	{
		View view;
		view.rows.Add(Kind::Plain, "alpha");
		view.rows.Add(Kind::Widget, "Card").tall = widget_height;
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);

		view.DragFrom(view.At({ 1, 1 }), view.Corner());
		view.Copy();

		CHECK(view.Clipboard() == "alpha\n\nbeta");
	};

	TEST_CASE("a hidden widget row is not drawn and takes no room")
	{
		View view;
		Item& card = view.rows.Add(Kind::Widget, "Card");
		card.tall = widget_height;
		card.hidden = true;
		view.rows.Add(Kind::Plain, "beta");
		view.Frames(settle_frames);

		view.rows.widgets.clear();
		view.ClickAt(view.At({ 1, 1 }));
		view.Copy();

		CHECK(view.rows.widgets.empty());
		CHECK(view.Clipboard() == "beta");
	};

	TEST_CASE("a widget row growing at the bottom keeps the view following")
	{
		View view;
		view.AddRows(long_rows);
		view.rows.Add(Kind::Widget, "Card").tall = widget_height;
		view.Frames(settle_frames);
		REQUIRE(view.Following());

		view.rows.lines.back().tall = grown_height;
		view.Frames(settle_frames);

		CHECK(view.Following());
	};

	#pragma endregion

	#pragma region Scrolling

	TEST_CASE("the view follows the bottom as rows arrive")
	{
		View view;
		view.AddRows(long_rows);

		REQUIRE(view.ScrollMax() > 0);
		CHECK(view.Following());

		const float before = view.ScrollMax();
		view.AddRows(long_rows);

		CHECK(view.ScrollMax() > before);
		CHECK(view.Following());
	};

	TEST_CASE("scrolling up stops following, and scrolling back to the bottom follows again")
	{
		View view;
		view.AddRows(long_rows);
		view.Move(view.Middle());
		view.Wheel(wheel_up);

		const float held = view.Scroll();
		REQUIRE_FALSE(view.Following());

		view.AddRows(long_rows);

		CHECK(view.Scroll() == held);

		view.Wheel(wheel_to_bottom);
		view.AddRows(long_rows);

		CHECK(view.Following());
	};

	TEST_CASE("dragging above a scrolled-up view scrolls it further up, and the drag ends with the button")
	{
		View view;
		view.AddRows(long_rows);
		view.Move(view.Middle());
		view.Wheel(wheel_up);

		const float before = view.Scroll();
		const ImRect inner = view.Transcript()->InnerRect;

		view.Press(view.Middle());
		view.Move({ inner.Min.x + edge, inner.Min.y - edge });
		view.Frames(edge_frames);

		CHECK(view.Scroll() < before);

		view.Release();
		view.Frames(settle_frames);

		const float released = view.Scroll();
		view.Frames(edge_frames);

		CHECK(view.Scroll() == released);
	};

	TEST_CASE("dragging below a scrolled-up view scrolls it down")
	{
		View view;
		view.AddRows(long_rows);
		view.Move(view.Middle());
		view.Wheel(wheel_up);
		view.Wheel(wheel_up);

		const float before = view.Scroll();
		const ImRect inner = view.Transcript()->InnerRect;

		view.Press(view.Middle());
		view.Move({ inner.Min.x + edge, inner.Max.y + edge });
		view.Frames(edge_frames);

		CHECK(view.Scroll() > before);

		view.Release();
	};

	TEST_CASE("a drag scrolled out of view still copies every row it crossed")
	{
		View view;
		view.AddRows(long_rows);
		view.Move(view.Middle());
		view.Wheel(wheel_up);

		const ImRect inner = view.Transcript()->InnerRect;

		view.Press(view.Middle());
		view.Move({ inner.Min.x + edge, inner.Min.y - edge });
		view.Frames(edge_frames);
		view.Release();
		view.Copy();

		CHECK(view.Clipboard().find("\n\n") != std::string::npos);
		CHECK(view.Clipboard().find("row " + std::to_string(long_rows - 1)) == std::string::npos);
	};

	#pragma endregion

	#pragma region Figures

	TEST_CASE("a figure shows at its own size, shrunk only to fit the width and height")
	{
		constexpr int small_width = 100;
		constexpr int small_height = 50;
		constexpr int tall_height = 4000;
		constexpr float roomy = 1000;
		constexpr float narrow = 50;

		ImageCache::Entry entry;
		entry.width = small_width;
		entry.height = small_height;

		CHECK(TranscriptView::FigureSize(entry, roomy).x == small_width);
		CHECK(TranscriptView::FigureSize(entry, roomy).y == small_height);
		CHECK(TranscriptView::FigureSize(entry, narrow).x == narrow);
		CHECK(TranscriptView::FigureSize(entry, narrow).y == narrow * small_height / small_width);

		entry.height = tall_height;

		CHECK(TranscriptView::FigureSize(entry, roomy).y < tall_height);
		CHECK(TranscriptView::FigureSize(entry, roomy).x < small_width);
	};

	#pragma endregion

	#pragma region Code

	TEST_CASE("a drag across a tab-indented code line copies it with its tab, and part of it copies just that part")
	{
		View view;
		view.rows.Add(Kind::Markdown, "```\n\tint b = 2;\n```");
		view.Frames(settle_frames);
		const float middle = view.Line() * first_code_line;

		view.DragFrom(view.At({ 1, middle }), view.At({ display.x, middle }));
		view.Copy();

		CHECK(view.Clipboard() == "\tint b = 2;");

		view.DragFrom(view.At({ inside_code, middle }), view.At({ display.x, middle }));
		view.Copy();

		CHECK(view.Clipboard().ends_with("= 2;"));
		CHECK(view.Clipboard().size() < std::string_view("int b = 2;").size());
	};

	TEST_CASE("a drag that leaves the text on the left ends on the line it reached, not the start of the row")
	{
		View view;
		view.rows.Add(Kind::Markdown, "first line\n\nsecond line\n\nthird line");
		view.Frames(settle_frames);
		const float line = view.Line();

		view.DragFrom(view.At({ inside_code, line * third_line }), view.At({ -inside_code, line * second_line }));
		view.Copy();

		CHECK(view.Clipboard().starts_with("second line\n\nth"));
	};

	TEST_CASE("a code block's copy button copies its code as written and leaves the selection as it was")
	{
		View view;
		view.rows.Add(Kind::Plain, "kept");
		view.rows.Add(Kind::Markdown, std::string(fenced_row));
		view.Frames(settle_frames);
		const float line = view.Line();
		const float top = line + row_gap;

		view.DragFrom(view.At({ 0, line * half }), view.At({ display.x, line * half }));
		view.ClickAt(view.At({ view.Width() - line * half, top + line * half }));

		CHECK(view.Clipboard() == fenced_code);

		view.Copy();

		CHECK(view.Clipboard() == "kept");
	};

	TEST_CASE("a drag in a code block from left of its lines to past their right copies them exactly")
	{
		View view;
		view.rows.Add(Kind::Markdown, std::string(fenced_row));
		view.Frames(settle_frames);
		const float line = view.Line();

		view.DragFrom(view.At({ 0, line * first_code_line }), view.At({ view.Width() + past_edge, line * last_code_line }));
		view.Copy();

		CHECK(view.Clipboard() == fenced_code);
	};

	TEST_CASE("a drag from a code block's header starts at its first line, not the start of the row")
	{
		View view;
		view.rows.Add(Kind::Markdown, std::string(fenced_row));
		view.Frames(settle_frames);
		const float line = view.Line();

		view.DragFrom(view.At({ line, line * half }), view.At({ view.Width() + past_edge, line * last_code_line }));
		view.Copy();

		CHECK(view.Clipboard() == fenced_code);
	};

	TEST_CASE("a drag from prose into a code block copies both")
	{
		View view;
		view.rows.Add(Kind::Markdown, std::string(intro) + "\n\n" + std::string(fenced_row));
		view.Frames(settle_frames);
		const float line = view.Line();

		view.DragFrom(view.At({ 0, line * half }), view.Corner());
		view.Copy();

		CHECK(view.Clipboard().starts_with(intro));
		CHECK(view.Clipboard().find(fenced_code) != std::string::npos);
	};

	TEST_CASE("shift and the wheel over a long code line scroll it, and its bar drags it to the end")
	{
		std::string words = "w0";

		for (size_t word = 1; words.size() < long_line_length; word++)
			words += " w" + std::to_string(word);

		View view;
		view.rows.Add(Kind::Markdown, "```\n" + words + "\n```");
		view.Frames(settle_frames);
		const float line = view.Line();
		const ImVec2 left = view.At({ 0, line * first_code_line });
		const ImVec2 right = view.At({ view.Width() - frame_inset, line * first_code_line });

		view.DragFrom(left, right);
		view.Copy();

		CHECK(words.find(view.Clipboard()) == 0);

		view.ShiftWheel(right, wheel_right);
		view.DragFrom(left, right);
		view.Copy();

		const size_t scrolled = words.find(view.Clipboard());

		CHECK(view.Clipboard().size() > 1);
		CHECK(scrolled > 0);
		CHECK(scrolled != std::string::npos);

		view.ClickAt(view.At({ view.Width() - frame_inset, line * bar_top + bar_inset }));
		view.DragFrom(left, view.At({ view.Width() + past_edge, line * first_code_line }));
		view.Copy();

		const size_t end = words.find(view.Clipboard());

		CHECK(end > scrolled);
		CHECK(end != std::string::npos);
		CHECK(end + view.Clipboard().size() == words.size());
	};

	#pragma endregion
};
