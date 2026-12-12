#pragma once

#include "imgui.h"
#include "imgui_internal.h"

#include <functional>
#include <string>
#include <vector>


namespace Loom::Testing
{
	/**
	* Loom::Testing::Headless
	* - A Dear ImGui context with no window behind it, for tests: a display of
	*   a fixed size, no ini file and a built font atlas
	* - Owns the context and makes it current, and keeps its clipboard in a string
	* - Frame runs one frame around a draw callback, Window runs one inside a
	*   full-display window with no title bar
	* - Find, Click, Type, Enter and Leave drive the mouse and keyboard
	*   through that callback, one frame per event, the way a user would
	* - Hears every ID conflict ImGui counts on a hovered item, the one its
	*   ConfigDebugHighlightIdConflicts warning shows, and fails the test that
	*   owns it when it ends with any; HoverEach hovers every item in turn so
	*   a view's conflicts all come out
	*/
	struct Headless final
	{
		using Draw = std::function<void()>;

		struct Options final
		{
			ImVec2 display = { 800, 600 };
			float frameSeconds = 1.0f / 60;
			ImGuiBackendFlags backend = 0;
			bool buildFonts = true;
			ImGuiConfigFlags config = 0;
		};

		Headless();
		explicit Headless(const Options& options);
		~Headless();

		Headless(const Headless&) = delete;
		Headless& operator=(const Headless&) = delete;

		ImGuiContext* Context() const;

		// What the context copies to and pastes from, in place of the system clipboard.
		std::string& Clipboard() const;
		ImVec2 Display() const;

		void Frame(const Draw& draw) const;
		void Window(
			const char* name,
			const Draw& draw) const;

		ImGuiID Id(
			const char* window,
			const char* label) const;

		bool Hover(
			const ImRect& area,
			ImGuiID id,
			float step,
			const Draw& frame) const;

		ImVec2 Find(
			const ImRect& area,
			ImGuiID id,
			float step,
			const Draw& frame) const;

		bool Click(
			const ImRect& area,
			ImGuiID id,
			float step,
			const Draw& frame) const;

		void Press(
			int button,
			const Draw& frame) const;

		void Type(
			const std::string& letters,
			const Draw& frame) const;

		void Enter(const Draw& frame) const;
		void Leave(
			float step,
			const Draw& frame) const;
		void HoverEach(const Draw& frame) const;

		// One line per frame in which ImGui counted several items under the hovered ID, handed over so the end of the test does not fail on them.
		std::vector<std::string> TakeConflicts() const;

	private:
		static void HearConflicts(
			ImGuiContext* context,
			ImGuiContextHook* hook);

		ImGuiContext* const m_context;
		const ImVec2 m_display;
		mutable std::string m_clipboard;
		mutable std::vector<std::string> m_conflicts;
	};
};
