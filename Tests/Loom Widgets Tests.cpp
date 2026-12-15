#include "doctest.h"

#include "Widgets.h"

#include "Testing/Headless.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <chrono>
#include <functional>
#include <set>
#include <string>
#include <vector>

using namespace Loom;

#pragma region Harness

namespace
{
	constexpr const char* window_name = "Widgets";
	constexpr const char* table_name = "Table";
	constexpr const char* popup_id = "##Confirm";
	constexpr const char* question = "Stop this task?";
	constexpr const char* confirm_label = "Stop";
	constexpr const char* cancel_label = "Cancel";
	constexpr const char* cross_id = "##Cross";
	constexpr ImVec2 display = { 800, 600 };
	constexpr ImVec2 parked = { 100, 100 };
	constexpr ImVec2 away = { 790, 590 };
	constexpr int settle_frames = 4;
	constexpr float sweep_step = 2;
	constexpr int vertices_per_line = 4;
	constexpr int vertices_per_rect = 4;
	constexpr float line_offset = 0.5f;
	constexpr float half = 0.5f;
	constexpr float tolerance = 0.0001f;
	constexpr float cross_inset = 0.3f;
	constexpr float cross_thickness = 1.5f;
	constexpr ImVec4 hover_tone = { 0.92f, 0.43f, 0.39f, 1 };
	constexpr ImVec4 ok_tone = { 0.49f, 0.8f, 0.53f, 1 };
	constexpr ImVec4 warn_tone = { 0.9f, 0.8f, 0.4f, 1 };
	constexpr ImVec4 bad_tone = { 0.92f, 0.43f, 0.39f, 1 };

	bool Near(
		const ImVec4& left,
		const ImVec4& right)
	{
		return left.x == doctest::Approx(right.x).epsilon(tolerance)
			&& left.y == doctest::Approx(right.y).epsilon(tolerance)
			&& left.z == doctest::Approx(right.z).epsilon(tolerance)
			&& left.w == doctest::Approx(right.w).epsilon(tolerance);
	};

	ImVec2 Centre(
		const ImDrawVert* const vertices,
		const int count)
	{
		ImVec2 sum{ };

		for (int index = 0; index < count; ++index)
		{
			sum.x += vertices[index].pos.x;
			sum.y += vertices[index].pos.y;
		};

		return { sum.x / (float)count, sum.y / (float)count };
	};

	struct Spill final
	{
		int drawn = 0;
		bool clipped = false;
	};

	Spill SpillPast(
		const ImDrawList& list,
		const float edge,
		const ImRect& area)
	{
		const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
		Spill spill;

		for (const ImDrawCmd& command : list.CmdBuffer)
			for (unsigned int index = command.IdxOffset; index < command.IdxOffset + command.ElemCount; ++index)
			{
				const ImDrawVert& vertex = list.VtxBuffer[(int)(list.IdxBuffer[(int)index] + command.VtxOffset)];

				if (vertex.uv.x == white.x
					&& vertex.uv.y == white.y)
					continue;

				if (vertex.pos.x <= edge
					|| vertex.pos.y < area.Min.y
					|| vertex.pos.y > area.Max.y)
					continue;

				++spill.drawn;
				spill.clipped = spill.clipped || vertex.pos.x > command.ClipRect.z;
			};

		return spill;
	};

	struct Harness final
	{
		Harness()
		{
			ImGui::GetIO().AddMousePosEvent(parked.x, parked.y);
		};

		void Frame(const std::function<void()>& draw)
		{
			m_screen.Window(window_name, draw);
		};

		void Settle(const std::function<void()>& draw)
		{
			for (int frame = 0; frame < settle_frames; ++frame)
				Frame(draw);
		};

		ImGuiWindow* Popup() const
		{
			ImGuiContext* const context = m_screen.Context();

			return context->OpenPopupStack.empty() ? nullptr : context->OpenPopupStack.back().Window;
		};

		bool Hover(
			const ImRect& area,
			const ImGuiID id,
			const std::function<void()>& draw)
		{
			return m_screen.Hover(area, id, sweep_step, Framed(draw));
		};

		void Click(const std::function<void()>& draw)
		{
			m_screen.Press(ImGuiMouseButton_Left, Framed(draw));
		};

		bool ClickInPopup(
			const char* label,
			const std::function<void()>& draw)
		{
			ImGuiWindow* const popup = Popup();

			if (popup == nullptr || !Hover(popup->Rect(), popup->GetID(label), draw))
				return false;

			Click(draw);
			return true;
		};

	private:
		Loom::Testing::Headless::Draw Framed(const std::function<void()>& draw)
		{
			return [this, &draw]() { Frame(draw); };
		};

		const Loom::Testing::Headless m_screen{ Loom::Testing::Headless::Options{ display } };
	};
};

#pragma endregion

#pragma region Text

TEST_SUITE("Loom Widgets")
{
	TEST_CASE("WholePercent rounds a share to a whole percentage")
	{
		CHECK(Widgets::WholePercent(0) == "0%");
		CHECK(Widgets::WholePercent(0.456) == "46%");
		CHECK(Widgets::WholePercent(0.454) == "45%");
		CHECK(Widgets::WholePercent(1) == "100%");
		CHECK(Widgets::WholePercent(1.25) == "125%");
	};

	TEST_CASE("Age is how long before now a time was, and empty for no time")
	{
		using namespace std::chrono_literals;

		const std::chrono::system_clock::time_point now = std::chrono::system_clock::now();

		CHECK(Widgets::Age(now, { }).empty());
		CHECK(Widgets::Age(now, now) == "0s");
		CHECK(Widgets::Age(now, now - 45s) == "45s");
		CHECK(Widgets::Age(now, now - 90min) == "2h");
		CHECK(Widgets::Age(now, now + 10s) == "0s");
	};

	TEST_CASE("Flip puts an id in a set when absent and takes it out when present")
	{
		std::set<std::string> ids = { "a" };

		Widgets::Flip(ids, "b");
		CHECK(ids == std::set<std::string>{ "a", "b" });

		Widgets::Flip(ids, "a");
		CHECK(ids == std::set<std::string>{ "b" });
	};

	TEST_CASE("FirstLine stops at the first line break of either kind")
	{
		CHECK(Widgets::FirstLine("one") == "one");
		CHECK(Widgets::FirstLine("one\ntwo") == "one");
		CHECK(Widgets::FirstLine("one\r\ntwo") == "one");
		CHECK(Widgets::FirstLine("\nafter").empty());
		CHECK(Widgets::FirstLine("").empty());
	};
}

#pragma endregion

#pragma region Tones

TEST_SUITE("Loom Widgets")
{
	TEST_CASE("ThresholdTone is ok below low, warn from low and bad from critical")
	{
		constexpr double low = 0.7;
		constexpr double critical = 0.9;

		CHECK(Near(Widgets::ThresholdTone(0, low, critical, ok_tone, warn_tone, bad_tone), ok_tone));
		CHECK(Near(Widgets::ThresholdTone(0.69, low, critical, ok_tone, warn_tone, bad_tone), ok_tone));
		CHECK(Near(Widgets::ThresholdTone(low, low, critical, ok_tone, warn_tone, bad_tone), warn_tone));
		CHECK(Near(Widgets::ThresholdTone(critical, low, critical, ok_tone, warn_tone, bad_tone), bad_tone));
		CHECK(Near(Widgets::ThresholdTone(1.5, low, critical, ok_tone, warn_tone, bad_tone), bad_tone));
	};
}

#pragma endregion

#pragma region Drawing

namespace
{
	constexpr float label_width = 80;

	struct DrawnBar final
	{
		ImRect item;
		ImRect bar;
		ImU32 left = 0;
		ImU32 right = 0;
		ImU32 from = 0;
		ImU32 to = 0;
		float start = 0;
		float frame = 0;
		float spacing = 0;
	};

	DrawnBar DrawBar(
		const char* label,
		const double share)
	{
		Harness harness;
		DrawnBar drawn;

		harness.Frame([&]
		{
			drawn.start = ImGui::GetCursorScreenPos().x;
			drawn.frame = ImGui::GetFrameHeight();
			drawn.spacing = ImGui::GetStyle().ItemSpacing.x;
			drawn.from = ImGui::GetColorU32(ok_tone);
			drawn.to = ImGui::GetColorU32(bad_tone);

			Widgets::SlimBar(label, label_width, share, ok_tone, bad_tone);

			const ImDrawList* const draw = ImGui::GetWindowDrawList();
			const ImDrawVert* const fill = draw->VtxBuffer.Data + draw->VtxBuffer.Size - vertices_per_rect;

			drawn.item = { ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
			drawn.bar = { fill[0].pos, fill[2].pos };
			drawn.left = fill[0].col;
			drawn.right = fill[1].col;
		});

		return drawn;
	};
};

TEST_SUITE("Loom Widgets")
{
	TEST_CASE("a slim bar fills its share of the width from one colour to the other")
	{
		constexpr double share = 0.25;

		const DrawnBar drawn = DrawBar("Week", share);

		CHECK(drawn.item.GetHeight() == doctest::Approx(drawn.frame));
		CHECK(drawn.bar.Min.x == doctest::Approx(drawn.item.Min.x));
		CHECK(drawn.bar.Max.x == doctest::Approx(drawn.item.Min.x + drawn.item.GetWidth() * (float)share));
		CHECK(drawn.left == drawn.from);
		CHECK(drawn.right == drawn.to);
	};

	TEST_CASE("a slim bar sits in the middle of its row and is thinner than it")
	{
		const DrawnBar drawn = DrawBar("Week", half);

		CHECK(drawn.bar.GetHeight() > 0);
		CHECK(drawn.bar.GetHeight() < drawn.item.GetHeight());
		CHECK(drawn.bar.Min.y - drawn.item.Min.y == doctest::Approx(drawn.item.Max.y - drawn.bar.Max.y).epsilon(0.01));
	};

	TEST_CASE("a slim bar's share is clamped to its width")
	{
		const DrawnBar over = DrawBar("Week", 1.5);
		const DrawnBar under = DrawBar("Week", -0.5);

		CHECK(over.bar.Max.x == doctest::Approx(over.item.Max.x));
		CHECK(under.bar.Max.x == doctest::Approx(under.item.Min.x));
	};

	TEST_CASE("slim bars with labels of different lengths start at the same place")
	{
		const DrawnBar shortLabel = DrawBar("5h", half);
		const DrawnBar longLabel = DrawBar("Seven days", half);

		CHECK(shortLabel.item.Min.x == doctest::Approx(longLabel.item.Min.x));
		CHECK(shortLabel.item.Min.x == doctest::Approx(shortLabel.start + label_width + shortLabel.spacing));
	};

	TEST_CASE("a slim bar is the last item, so a tooltip can follow it")
	{
		Harness harness;
		ImGuiID last = 0;

		harness.Frame([&]
		{
			Widgets::SlimBar("Week", label_width, half, ok_tone, bad_tone);
			last = ImGui::GetItemID();
		});

		CHECK(last == ImGui::FindWindowByName(window_name)->GetID("Week"));
	};

	TEST_CASE("a dashed line runs its dashes on across a corner")
	{
		constexpr float length = 4;
		constexpr float gap = 3;
		const std::vector<ImVec2> points = { { 0, 0 }, { 10, 0 }, { 10, 10 } };
		const std::vector<ImVec2> centres = { { 2, 0 }, { 8.5f, 0 }, { 10, 0.5f }, { 10, 6 } };

		Harness harness;
		std::vector<ImVec2> drawn;
		ImU32 colour = 0;

		harness.Frame([&]
		{
			ImDrawList* const draw = ImGui::GetWindowDrawList();
			draw->Flags &= ~(ImDrawListFlags_AntiAliasedLines | ImDrawListFlags_AntiAliasedLinesUseTex);

			const int before = draw->VtxBuffer.Size;

			Widgets::DashedLine(draw, points, IM_COL32_WHITE, length, gap, cross_thickness);

			for (int index = before; index + vertices_per_line <= draw->VtxBuffer.Size; index += vertices_per_line)
				drawn.push_back(Centre(draw->VtxBuffer.Data + index, vertices_per_line));

			colour = draw->VtxBuffer.back().col;
		});

		REQUIRE(drawn.size() == centres.size());

		for (size_t index = 0; index < centres.size(); ++index)
		{
			CHECK(drawn[index].x == doctest::Approx(centres[index].x + line_offset));
			CHECK(drawn[index].y == doctest::Approx(centres[index].y + line_offset));
		};

		CHECK(colour == IM_COL32_WHITE);
	};

	TEST_CASE("a dashed line of fewer than two points draws nothing")
	{
		Harness harness;
		int added = -1;

		harness.Frame([&]
		{
			ImDrawList* const draw = ImGui::GetWindowDrawList();
			const int before = draw->VtxBuffer.Size;

			Widgets::DashedLine(draw, { }, IM_COL32_WHITE, 4, 3, cross_thickness);
			Widgets::DashedLine(draw, { { 5, 5 } }, IM_COL32_WHITE, 4, 3, cross_thickness);
			added = draw->VtxBuffer.Size - before;
		});

		CHECK(added == 0);
	};

	TEST_CASE("a section row is solid behind, tinted across, and sets its name in")
	{
		constexpr float inset = 0.3f;
		constexpr float tint = 0.35f;
		constexpr int columns = 2;

		Harness harness;
		float cellStart = 0;
		float nameStart = 0;
		float line = 0;
		ImU32 behind = 0;
		ImU32 across = 0;
		ImU32 solid = 0;
		ImU32 tinted = 0;

		harness.Frame([&]
		{
			if (!ImGui::BeginTable(table_name, columns))
				return;

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			cellStart = ImGui::GetCursorScreenPos().x;

			Widgets::SectionRow("Active", inset, tint);
			nameStart = ImGui::GetItemRectMin().x;
			line = ImGui::GetTextLineHeight();

			const ImGuiTable* const table = ImGui::GetCurrentTable();
			behind = table->RowBgColor[0];
			across = table->RowBgColor[1];

			ImVec4 window = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
			window.w = 1;
			solid = ImGui::GetColorU32(window);
			tinted = ImGui::GetColorU32(ImGuiCol_Header, tint);

			ImGui::EndTable();
		});

		CHECK(nameStart == doctest::Approx(cellStart + line * inset));
		CHECK(behind == solid);
		CHECK(across == tinted);
	};

	TEST_CASE("a section row's name runs on past a cell too narrow for it")
	{
		constexpr float inset = 0.3f;
		constexpr float tint = 0.35f;
		constexpr int columns = 2;
		constexpr float narrow = 4;

		Harness harness;
		Spill spill;

		harness.Settle([&]
		{
			if (!ImGui::BeginTable(table_name, columns))
				return;

			ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, narrow);
			ImGui::TableSetupColumn("Rest", ImGuiTableColumnFlags_WidthStretch);
			Widgets::SectionRow("Active", inset, tint);

			const ImRect name(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
			const float edge = ImGui::GetCurrentTable()->Columns[0].MaxX;

			ImGui::EndTable();
			spill = SpillPast(*ImGui::GetWindowDrawList(), edge, name);
		});

		CHECK(spill.drawn > 0);
		CHECK_FALSE(spill.clipped);
	};
}

#pragma endregion

#pragma region Buttons

namespace
{
	struct Stop final
	{
		void Draw()
		{
			if (open)
			{
				ImGui::OpenPopup(popup_id);
				open = false;
			};

			if (Widgets::ConfirmPopup(popup_id, question, confirm_label, cancel_label))
				++confirmed;

			shown = ImGui::IsPopupOpen(popup_id);
		};

		bool open = false;
		bool shown = false;
		int confirmed = 0;
	};
};

TEST_SUITE("Loom Widgets")
{
	TEST_CASE("a cross button is a line-high square drawn in two strokes")
	{
		Harness harness;
		ImVec2 size{ };
		float line = 0;
		int added = 0;

		harness.Frame([&]
		{
			ImDrawList* const draw = ImGui::GetWindowDrawList();
			draw->Flags &= ~(ImDrawListFlags_AntiAliasedLines | ImDrawListFlags_AntiAliasedLinesUseTex);

			const int before = draw->VtxBuffer.Size;

			Widgets::CrossButton(cross_id, hover_tone, cross_inset, cross_thickness);
			size = ImGui::GetItemRectSize();
			line = ImGui::GetTextLineHeight();
			added = draw->VtxBuffer.Size - before;
		});

		CHECK(size.x == doctest::Approx(line));
		CHECK(size.y == doctest::Approx(line));
		CHECK(added == 2 * vertices_per_line);
	};

	TEST_CASE("a cross button is disabled text until hovered, then the hover colour, and true when clicked")
	{
		Harness harness;
		ImU32 colour = 0;
		ImU32 disabled = 0;
		ImU32 hovered = 0;
		ImRect rect;
		int presses = 0;

		const std::function<void()> draw = [&]
		{
			ImDrawList* const list = ImGui::GetWindowDrawList();
			list->Flags &= ~(ImDrawListFlags_AntiAliasedLines | ImDrawListFlags_AntiAliasedLinesUseTex);

			if (Widgets::CrossButton(cross_id, hover_tone, cross_inset, cross_thickness))
				++presses;

			rect = { ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
			colour = list->VtxBuffer.back().col;
			disabled = ImGui::GetColorU32(ImGuiCol_TextDisabled);
			hovered = ImGui::GetColorU32(hover_tone);
		};

		ImGui::GetIO().AddMousePosEvent(away.x, away.y);
		harness.Settle(draw);
		CHECK(colour == disabled);
		CHECK(presses == 0);

		REQUIRE(harness.Hover(rect, ImGui::FindWindowByName(window_name)->GetID(cross_id), draw));
		harness.Frame(draw);
		CHECK(colour == hovered);

		harness.Click(draw);
		CHECK(presses == 1);
	};

	TEST_CASE("a confirm popup draws nothing and confirms nothing until opened")
	{
		Harness harness;
		Stop stop;

		harness.Settle([&] { stop.Draw(); });

		CHECK_FALSE(stop.shown);
		CHECK(harness.Popup() == nullptr);
		CHECK(stop.confirmed == 0);
	};

	TEST_CASE("a confirm popup confirms once when its confirm button is pressed, then closes")
	{
		Harness harness;
		Stop stop;
		const std::function<void()> draw = [&] { stop.Draw(); };

		stop.open = true;
		harness.Settle(draw);
		REQUIRE(stop.shown);
		CHECK(stop.confirmed == 0);

		REQUIRE(harness.ClickInPopup(confirm_label, draw));
		CHECK(stop.confirmed == 1);
		CHECK_FALSE(stop.shown);

		harness.Settle(draw);
		CHECK(stop.confirmed == 1);
	};

	TEST_CASE("a confirm popup closes without confirming when cancelled")
	{
		Harness harness;
		Stop stop;
		const std::function<void()> draw = [&] { stop.Draw(); };

		stop.open = true;
		harness.Settle(draw);
		REQUIRE(stop.shown);

		REQUIRE(harness.ClickInPopup(cancel_label, draw));
		CHECK_FALSE(stop.shown);
		CHECK(stop.confirmed == 0);
	};

	TEST_CASE("a confirm popup asks its question above its buttons")
	{
		Harness harness;
		Stop stop;
		float width = 0;
		float needed = 0;

		stop.open = true;
		harness.Settle([&]
		{
			stop.Draw();
			needed = ImGui::CalcTextSize(question).x;

			if (const ImGuiWindow* const popup = harness.Popup())
				width = popup->ContentSize.x;
		});

		REQUIRE(stop.shown);
		CHECK(width >= needed);
	};
}

#pragma endregion

#pragma region Choices

namespace
{
	constexpr const char* choices_id = "Pick";
	constexpr const char* text_id = "##text";
	constexpr const char* tone_label = "Approve";
	constexpr const char* hint = "Anything else";
	constexpr float choices_width = 300;
	constexpr int choices_max_lines = 8;
	constexpr int overflow_lines = 12;

	const std::vector<std::string> options = { "Red", "Green", "Blue" };

	struct Picker final
	{
		explicit Picker(const bool multiple) :
			multiple(multiple)
		{
		};

		void Draw()
		{
			ImGuiWindow* const window = ImGui::GetCurrentWindow();

			area = window->Rect();
			ImGui::PushID(choices_id);

			for (size_t index = 0; index < options.size(); ++index)
			{
				ImGui::PushID((int)index);
				ids[index] = ImGui::GetID(options[index].c_str());
				ImGui::PopID();
			};

			text = ImGui::GetID(text_id);
			ImGui::PopID();

			if (Widgets::Choices(choices_id, options, multiple, choice, choices_width, hint))
				++changes;

			box = ImGui::GetItemRectSize();
		};

		const bool multiple;
		Widgets::Choice choice;
		ImRect area;
		std::vector<ImGuiID> ids = std::vector<ImGuiID>(options.size());
		ImGuiID text = 0;
		ImVec2 box;
		int changes = 0;
	};

	struct Toned final
	{
		void Draw()
		{
			area = ImGui::GetCurrentWindow()->Rect();
			id = ImGui::GetID(tone_label);

			if (Widgets::ToneButton(tone_label, ok_tone, enabled))
				++pressed;
		};

		bool enabled = true;
		ImRect area;
		ImGuiID id = 0;
		int pressed = 0;
	};

	bool ClickOn(
		Harness& harness,
		const ImRect& area,
		const ImGuiID id,
		const std::function<void()>& draw)
	{
		if (!harness.Hover(area, id, draw))
			return false;

		harness.Click(draw);
		return true;
	};
};

TEST_SUITE("Loom Widgets")
{
	TEST_CASE("Choices sizes the ticks to the options and reports that as a change")
	{
		Harness harness;
		Picker picker(false);

		harness.Frame([&] { picker.Draw(); });

		CHECK(picker.choice.ticked.size() == options.size());
		CHECK(picker.changes == 1);

		harness.Frame([&] { picker.Draw(); });
		CHECK(picker.changes == 1);
	};

	TEST_CASE("a single choice keeps one tick, moves it on a click elsewhere and drops it on a second click")
	{
		Harness harness;
		Picker picker(false);
		const std::function<void()> draw = [&] { picker.Draw(); };

		harness.Settle(draw);

		REQUIRE(ClickOn(harness, picker.area, picker.ids[0], draw));
		CHECK(picker.choice.ticked == std::vector<bool>{ true, false, false });

		REQUIRE(ClickOn(harness, picker.area, picker.ids[2], draw));
		CHECK(picker.choice.ticked == std::vector<bool>{ false, false, true });

		REQUIRE(ClickOn(harness, picker.area, picker.ids[2], draw));
		CHECK(picker.choice.ticked == std::vector<bool>{ false, false, false });
	};

	TEST_CASE("a multiple choice ticks each option on its own")
	{
		Harness harness;
		Picker picker(true);
		const std::function<void()> draw = [&] { picker.Draw(); };

		harness.Settle(draw);

		REQUIRE(ClickOn(harness, picker.area, picker.ids[0], draw));
		REQUIRE(ClickOn(harness, picker.area, picker.ids[2], draw));
		CHECK(picker.choice.ticked == std::vector<bool>{ true, false, true });
		CHECK(Widgets::Chosen(options, picker.choice) == std::vector<std::string>{ "Red", "Blue" });

		REQUIRE(ClickOn(harness, picker.area, picker.ids[0], draw));
		CHECK(picker.choice.ticked == std::vector<bool>{ false, false, true });
	};

	TEST_CASE("Choices draws below each option in turn, under that option and before the next")
	{
		Harness harness;
		Widgets::Choice choice;
		std::vector<size_t> drawn;
		std::vector<float> belowTops;
		std::vector<float> optionTops;

		harness.Frame([&]
		{
			Widgets::Choices(choices_id, options, true, choice, choices_width, hint, [&drawn, &belowTops, &optionTops](const size_t index)
			{
				optionTops.push_back(ImGui::GetItemRectMin().y);
				drawn.push_back(index);
				belowTops.push_back(ImGui::GetCursorScreenPos().y);
				ImGui::Dummy({ choices_width, choices_width });
			});
		});

		CHECK(drawn == std::vector<size_t>{ 0, 1, 2 });
		REQUIRE(optionTops.size() == options.size());

		for (size_t index = 0; index < options.size(); ++index)
		{
			CHECK(belowTops[index] > optionTops[index]);

			if (index + 1 < options.size())
				CHECK(optionTops[index + 1] >= belowTops[index] + choices_width);
		};
	};

	TEST_CASE("the text box under the choices takes typing beside the ticks")
	{
		Harness harness;
		Picker picker(false);
		const std::function<void()> draw = [&] { picker.Draw(); };

		harness.Settle(draw);
		REQUIRE(ClickOn(harness, picker.area, picker.ids[1], draw));
		REQUIRE(ClickOn(harness, picker.area, picker.text, draw));

		const int before = picker.changes;

		for (const char letter : std::string("teal"))
		{
			ImGui::GetIO().AddInputCharacter((unsigned int)letter);
			harness.Frame(draw);
		};

		CHECK(picker.choice.text == "teal");
		CHECK(picker.changes > before);
		CHECK(picker.choice.ticked == std::vector<bool>{ false, true, false });
		CHECK(picker.box.x == doctest::Approx(choices_width));
	};

	TEST_CASE("the text box grows a line at a time up to its cap")
	{
		Harness harness;
		Picker picker(true);
		const std::function<void()> draw = [&] { picker.Draw(); };

		harness.Settle(draw);
		const float one = picker.box.y;
		const float line = ImGui::GetTextLineHeight();

		picker.choice.text = "a\nb\nc";
		harness.Frame(draw);
		CHECK(picker.box.y == doctest::Approx(one + 2 * line));

		picker.choice.text.clear();
		for (int index = 0; index < overflow_lines; ++index)
			picker.choice.text += "line\n";

		harness.Frame(draw);
		CHECK(picker.box.y == doctest::Approx(one + (choices_max_lines - 1) * line));
	};

	TEST_CASE("Answered needs a tick or text that is not blank")
	{
		Widgets::Choice choice;

		CHECK_FALSE(Widgets::Answered(choice));

		choice.ticked = { false, false };
		choice.text = " \t\r\n";
		CHECK_FALSE(Widgets::Answered(choice));

		choice.text = "why not both";
		CHECK(Widgets::Answered(choice));

		choice.text.clear();
		choice.ticked[1] = true;
		CHECK(Widgets::Answered(choice));
	};

	TEST_CASE("Chosen lists the ticked options in order and ignores ticks past them")
	{
		Widgets::Choice choice;

		CHECK(Widgets::Chosen(options, choice).empty());

		choice.ticked = { false, true, true, true };
		CHECK(Widgets::Chosen(options, choice) == std::vector<std::string>{ "Green", "Blue" });
	};

	TEST_CASE("a tone button presses when enabled and never when disabled")
	{
		Harness harness;
		Toned button;
		const std::function<void()> draw = [&] { button.Draw(); };

		harness.Settle(draw);
		REQUIRE(ClickOn(harness, button.area, button.id, draw));
		CHECK(button.pressed == 1);

		button.enabled = false;
		harness.Settle(draw);
		harness.Click(draw);
		CHECK(button.pressed == 1);
	};
}

#pragma endregion
