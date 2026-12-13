#pragma once

#include "imgui.h"

#include <functional>
#include <list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>


// The registry is exported from the editor executable, so an extension built
// with LOOM_SCRIPT_MODULE imports it rather than carrying a second one. A
// static consumer of Loom UI defines LOOM_UI_STATIC and has neither.
#if defined(_WIN32) && !defined(__EMSCRIPTEN__) && !defined(LOOM_UI_STATIC)
	#ifdef LOOM_SCRIPT_MODULE
		#define LOOM_UI_API __declspec(dllimport)
	#else
		#define LOOM_UI_API __declspec(dllexport)
	#endif
#else
	#define LOOM_UI_API
#endif

// What the editor looks up in an extension's library. Stop runs before the
// library unloads, so its threads and child processes end there rather than
// under the loader's lock.
#ifdef _WIN32
	#define LOOM_EXTENSION_EXPORT extern "C" __declspec(dllexport)
#else
	#define LOOM_EXTENSION_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace Loom
{
	// Raised by hand with any change to what an extension calls here or in
	// EditorGui.h. Nothing checks that it was.
	inline constexpr int ExtensionApiRevision = 5;

	// An extension calls straight into ImGui and these, and shares the editor's
	// standard library types. One built against another ImGui, API revision or
	// configuration is refused.
#ifdef _DEBUG
	inline constexpr int ExtensionAbi = (IMGUI_VERSION_NUM * 100 + ExtensionApiRevision) * 10 + 2;
#else
	inline constexpr int ExtensionAbi = (IMGUI_VERSION_NUM * 100 + ExtensionApiRevision) * 10 + 1;
#endif

	/**
	* Loom::ExtensionRegistry
	* - What an extension adds to the editor. A panel docks, tears off and
	*   shows in the Window menu as the editor's own do, and stays closed
	*   until the user opens it there. A menu item joins the main menu bar
	* - Whatever an extension adds, while it starts or later, is its own, and
	*   leaves with it when it unloads; other extensions' and the editor's stay.
	*   The owner is the module the call to AddPanel or AddMenuItem came from
	* - An extension is a shared library in the extensions folder, built with
	*   LOOM_SCRIPT_MODULE against the editor's import library as scripts are.
	*   It exports LoomExtensionAbi, LoomExtensionStart and LoomExtensionStop
	* - An install leaves <name>.extension.json beside it, holding Source and
	*   LoomRoot. update-editor.ps1 then runs Source's update-extension.ps1
	*   -LoomRoot <that Loom> whenever the editor is newer than the library. A
	*   manifest may also carry Library, the file that script builds, to judge
	*   that rather than a copy in the extensions folder
	* - A .loomproject may hold extension=<path> lines, each a library built the
	*   same way, relative to the project's folder. They load with the project
	*   and unload when another opens
	*/
	struct ExtensionRegistry final
	{
		struct Panel
		{
			std::string title;
			std::function<void(const std::string& project)> draw;
			std::function<void(const std::string& project)> update;
			std::function<void(const std::vector<std::string>& files)> drop;
			bool shown = false;
			const void* owner = nullptr;
			bool listed = true;
			bool focusing = false;
			// Its window takes no focus the next time it appears.
			bool quiet = false;
		};

		struct MenuItem
		{
			std::string menu;
			std::string name;
			std::function<void(const std::string& project)> select;
			std::function<bool(const std::string& project)> enabled;
			std::function<std::string(const std::string& project)> tooltip;
			const void* owner = nullptr;
		};

		// draw runs between ImGui::Begin and End while the panel shows. update
		// runs every frame whether it shows or not, and draws nothing. Both are
		// given the open project's folder. drop takes files dropped on the
		// panel from outside the editor, which then stay out of the project.
		LOOM_UI_API static void AddPanel(
			const std::string& icon,
			const std::string& name,
			std::function<void(const std::string& project)> draw,
			std::function<void(const std::string& project)> update = { },
			std::function<void(const std::vector<std::string>& files)> drop = { });

		// A list, so what one library takes out on unloading moves no other
		// entry. A pointer to a panel holds until that panel is removed.
		LOOM_UI_API static std::list<Panel>& Panels();

		// Puts an item in the editor's main menu bar under the top-level menu
		// named menu, such as "File". select runs when it is clicked. enabled,
		// if given, decides whether it can be; tooltip, if given, shows on hover
		// when it gives text. Each is given the open project's folder. A menu
		// the editor lacks gets its own, after the editor's.
		LOOM_UI_API static void AddMenuItem(
			const std::string& menu,
			const std::string& name,
			std::function<void(const std::string& project)> select,
			std::function<bool(const std::string& project)> enabled = { },
			std::function<std::string(const std::string& project)> tooltip = { });

		LOOM_UI_API static std::list<MenuItem>& MenuItems();

		// A panel's title is its shown text, then ### and its id. ImGui keeps the
		// window's place and size under the id, so the text can change at will.
		static constexpr const char* TitleMarker = "###";

		static std::string Title(
			const std::string& icon,
			const std::string& label,
			const std::string& id)
		{
			return icon + " " + label + TitleMarker + id;
		};

		// What follows the last ### of a title, or the whole title when it has none.
		static std::string_view PanelId(const std::string& title)
		{
			const size_t marker = title.rfind(TitleMarker);

			return marker == std::string::npos ? std::string_view(title) : std::string_view(title).substr(marker + std::char_traits<char>::length(TitleMarker));
		};

		// Whether the panel's id is id.
		static bool Named(
			const Panel& panel,
			const std::string& id)
		{
			return panel.title.ends_with(TitleMarker + id);
		};

		// Gives the panel a new shown text under its id; nothing when it is the same.
		static void Retitle(
			Panel& panel,
			std::string title)
		{
			if (panel.title != title)
				panel.title = std::move(title);
		};

		// Shows the panel and focuses its window, or the window once it is made. The last panel focused before its window is made wins.
		static void Focus(Panel& panel)
		{
			for (Panel& other : Panels())
				other.focusing = false;

			panel.shown = true;
			panel.focusing = true;
			ImGui::SetWindowFocus(panel.title.c_str());
		};

		// Whether a panel is a Window menu item and keeps its shown state in the layout file. Set listed to false on one that opens and closes by itself.
		static bool Listed(const Panel& panel) { return panel.listed; };

		using Restore = std::function<bool(std::string_view id)>;

		// Keeps each listed panel's shown state in the layout file as [typeName][Panels], one id=0 or 1 a line.
		// typeName must outlive the ImGui context.
		// A shown id no panel has is given to restore, which may add that panel and returns whether it did; one it refuses leaves the file at the next save.
		LOOM_UI_API static void AddPanelSettings(
			const char* typeName,
			Restore restore = { });

		// One line per listed panel: its id, whether it shows and, once its window exists, its dock node, its order there and whether it is that node's selected tab.
		LOOM_UI_API static std::string TabState();

		// Writes the layout file at once when TabState differs from last, which then holds it. An empty last only takes the state. False, and nothing done, while there is no layout file or it is not loaded yet.
		LOOM_UI_API static bool SaveIfTabsChanged(std::string& last);

		// One Window menu item per listed panel. A positive itemSpacingY is the row spacing the items take, which a title starting with an icon may need.
		static void DrawWindowItems(float itemSpacingY = 0.0f)
		{
			const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;

			if (itemSpacingY > 0.0f)
				ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(spacing.x, itemSpacingY));

			for (Panel& panel : Panels())
				if (Listed(panel))
					ImGui::MenuItem(panel.title.c_str(), nullptr, &panel.shown);

			if (itemSpacingY > 0.0f)
				ImGui::PopStyleVar();
		};

		// Shows how a panel's window opens. tall is whether the window is docked, or not made yet, and so takes a tall tab bar.
		using Pad = std::function<void(bool tall, const std::function<void()>& submit)>;

		// Called with a panel's title right after its window Begins, whether or not it is open.
		using Begun = std::function<void(const std::string& title)>;

		// Each frame: every panel's update, then the shown panels between Begin and End, each given the project,
		// and files dropped from outside handed to the panel they were dropped on. dropped is empty after.
		// begun is called after each Begin, and drawn once after the last End.
		// Windows first made in the first call after the layout file loads, or while a panel waits to be focused, take no focus, so the layout's selected tab or the focused panel stays selected.
		LOOM_UI_API static void DrawAll(
			const std::string& project,
			std::vector<std::string>& dropped,
			const Pad& pad = { },
			const Begun& begun = { },
			const std::function<void()>& drawn = { });
	};
};
