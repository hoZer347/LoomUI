#include "doctest.h"

#include "ClickTiming.h"
#include "Headless.h"
#include "TempFolder.h"

#include "imgui.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

using namespace Loom::Testing;

#pragma region Helpers

namespace
{
	constexpr const char* window_name = "ClickTiming";
	constexpr const char* cover_name = "Cover";
	constexpr const char* wanted_label = "Approve";
	constexpr const char* other_label = "Deny";
	constexpr const char* suffixed_label = "Approve##card";
	constexpr const char* twin_label = "Approve##other";
	constexpr const char* missing_label = "Missing";
	constexpr const char* timings_file = "timings.txt";
	constexpr int settle_frames = 5;
	constexpr int hold_frames = 2;
	constexpr int tail_frames = 6;
	constexpr int limit_frames = 40;
	constexpr int late_frame = 12;
	constexpr int run_limit = 200;
	constexpr double frame_seconds = 0.004;
	constexpr double frame_milliseconds = 4.0;
	constexpr double slow_seconds = 0.25;
	constexpr double slow_milliseconds = 250.0;
	constexpr double idle_seconds = 1.0;
	constexpr float moved_by = 40;

	Loom::ClickTiming::Options Quick(const char* const label)
	{
		return { .label = label, .settleFrames = settle_frames, .holdFrames = hold_frames, .tailFrames = tail_frames, .limitFrames = limit_frames };
	};

	// Runs frames the way App does, the clock standing still between them, until the timing is done.
	struct Run final
	{
		Run(
			const char* const label,
			const std::function<void(int)>& draw,
			const int slowFrame = Loom::ClickTiming::no_frame) :
			timing(Quick(label))
		{
			double now = 0.0;

			timing.Listen();

			while (!timing.Done() && frames < run_limit)
			{
				now += idle_seconds;
				timing.Begin(now);
				timing.Feed();
				m_headless.Window(window_name, [this, &draw]() { draw(frames); });
				now += frames == slowFrame ? slow_seconds : frame_seconds;
				timing.End(now);
				++frames;
			};
		};

		Loom::ClickTiming timing;
		int frames = 0;

	private:
		const Headless m_headless;
	};
};

#pragma endregion

TEST_SUITE("ClickTiming")
{
	TEST_CASE("clicks the labelled button once, after it has held still")
	{
		int wanted = 0;
		int other = 0;

		const Run run(wanted_label, [&wanted, &other](int)
		{
			if (ImGui::Button(other_label))
				++other;

			if (ImGui::Button(wanted_label))
				++wanted;
		});

		CHECK(wanted == 1);
		CHECK(other == 0);
		CHECK(run.timing.Clicked());
		CHECK(run.timing.PressFrame() == settle_frames + 1);
		CHECK(run.timing.ReleaseFrame() == run.timing.PressFrame() + hold_frames);
		CHECK(run.frames == run.timing.ReleaseFrame() + tail_frames + 1);
	};

	TEST_CASE("times each frame from Begin to End and leaves out the wait between frames")
	{
		const Run run(wanted_label, [](int) { ImGui::Button(wanted_label); }, settle_frames);

		const std::vector<double>& milliseconds = run.timing.Milliseconds();

		REQUIRE(milliseconds.size() == (size_t)run.frames);

		for (int frame = 0; frame < run.frames; ++frame)
			CHECK(milliseconds[frame] == doctest::Approx(frame == settle_frames ? slow_milliseconds : frame_milliseconds));
	};

	TEST_CASE("matches the visible text of a label with a hidden part, and the first of two")
	{
		int first = 0;
		int second = 0;

		const Run run(wanted_label, [&first, &second](int)
		{
			if (ImGui::Button(suffixed_label))
				++first;

			if (ImGui::Button(twin_label))
				++second;
		});

		CHECK(first == 1);
		CHECK(second == 0);
	};

	TEST_CASE("a label with a hidden part matches only that whole label")
	{
		int first = 0;
		int second = 0;

		const Run run(twin_label, [&first, &second](int)
		{
			if (ImGui::Button(suffixed_label))
				++first;

			if (ImGui::Button(twin_label))
				++second;
		});

		CHECK(first == 0);
		CHECK(second == 1);
	};

	TEST_CASE("gives up at the frame limit when the label never shows")
	{
		int other = 0;

		const Run run(missing_label, [&other](int)
		{
			if (ImGui::Button(other_label))
				++other;
		});

		CHECK(other == 0);
		CHECK_FALSE(run.timing.Clicked());
		CHECK(run.timing.PressFrame() == Loom::ClickTiming::no_frame);
		CHECK(run.frames == limit_frames);
	};

	TEST_CASE("waits for a button that shows late")
	{
		int wanted = 0;

		const Run run(wanted_label, [&wanted](const int frame)
		{
			if (frame >= late_frame && ImGui::Button(wanted_label))
				++wanted;
		});

		CHECK(wanted == 1);
		CHECK(run.timing.PressFrame() == late_frame + settle_frames + 1);
	};

	TEST_CASE("waits for a disabled button to be enabled")
	{
		int wanted = 0;

		const Run run(wanted_label, [&wanted](const int frame)
		{
			ImGui::BeginDisabled(frame < late_frame);

			if (ImGui::Button(wanted_label))
				++wanted;

			ImGui::EndDisabled();
		});

		CHECK(wanted == 1);
		CHECK(run.timing.PressFrame() == late_frame + settle_frames + 1);
	};

	TEST_CASE("waits for a moving button to stop")
	{
		int wanted = 0;

		const Run run(wanted_label, [&wanted](const int frame)
		{
			if (frame < late_frame)
				ImGui::SetCursorPosY(ImGui::GetCursorPosY() + moved_by * (float)(frame % 2));

			if (ImGui::Button(wanted_label))
				++wanted;
		});

		CHECK(wanted == 1);
		CHECK(run.timing.PressFrame() == late_frame + settle_frames + 1);
	};

	TEST_CASE("never presses a button another window covers")
	{
		int wanted = 0;

		const Run run(wanted_label, [&wanted](int)
		{
			if (ImGui::Button(wanted_label))
				++wanted;

			ImGui::SetNextWindowPos({ 0, 0 });
			ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
			ImGui::Begin(cover_name, nullptr, ImGuiWindowFlags_NoTitleBar);
			ImGui::End();
			ImGui::SetWindowFocus(cover_name);
		});

		CHECK(wanted == 0);
		CHECK_FALSE(run.timing.Clicked());
		CHECK(run.frames == limit_frames);
	};

	TEST_CASE("writes a line per frame with the press and release marked")
	{
		const TempFolder temp;
		const std::filesystem::path file = temp.folder / timings_file;
		const Run run(wanted_label, [](int) { ImGui::Button(wanted_label); });

		REQUIRE(run.timing.Write(file));

		const std::string text = ReadBytes(file);
		const std::string press = std::to_string(run.timing.PressFrame()) + "\t4.000\tpress\n";
		const std::string release = std::to_string(run.timing.ReleaseFrame()) + "\t4.000\trelease\n";

		CHECK(text.starts_with("0\t4.000\n1\t4.000\n"));
		CHECK(text.find(press) != std::string::npos);
		CHECK(text.find(release) != std::string::npos);
		CHECK(std::ranges::count(text, '\n') == run.frames);
	};

	TEST_CASE("Write fails when the file cannot be made")
	{
		const TempFolder temp;
		const Run run(wanted_label, [](int) { ImGui::Button(wanted_label); });

		CHECK_FALSE(run.timing.Write(temp.folder / missing_label / timings_file));
	};
};
