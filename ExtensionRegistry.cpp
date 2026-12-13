#include "ExtensionRegistry.h"

#include "imgui_internal.h"

#include <algorithm>
#include <cstring>
#include <utility>

#ifdef _WIN32
	#define WIN32_LEAN_AND_MEAN
	#define NOMINMAX
	#include <Windows.h>
	#include <intrin.h>
	#define LOOM_CALLER_ADDRESS() _ReturnAddress()
#elif defined(__linux__)
	#include <dlfcn.h>
	#define LOOM_CALLER_ADDRESS() __builtin_return_address(0)
#else
	#define LOOM_CALLER_ADDRESS() nullptr
#endif


namespace Loom
{
	namespace
	{
		constexpr const char* PANEL_ENTRY = "Panels";
		constexpr const char* TAB_FIELD = "|";
		constexpr const char* TAB_YES = "1";
		constexpr const char* TAB_NO = "0";

		ExtensionRegistry::Restore& RestoreFunction()
		{
			static ExtensionRegistry::Restore restore{ };

			return restore;
		};

		bool& LayoutJustLoaded()
		{
			static bool loaded = false;

			return loaded;
		};

		const void* ModuleOf(const void* address)
		{
#ifdef _WIN32
			HMODULE module = nullptr;

			if (!GetModuleHandleExW(
				GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				(LPCWSTR)address,
				&module))
				return nullptr;

			return module;
#elif defined(__linux__)
			Dl_info info{ };

			if (dladdr(address, &info) == 0 || info.dli_fname == nullptr)
				return nullptr;

			void* const module = dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD);

			if (module != nullptr)
				dlclose(module);

			return module;
#else
			return nullptr;
#endif
		};
	};

	void ExtensionRegistry::AddPanel(
		const std::string& icon,
		const std::string& name,
		std::function<void(const std::string& project)> draw,
		std::function<void(const std::string& project)> update,
		std::function<void(const std::vector<std::string>& files)> drop)
	{
		const void* const owner = ModuleOf(LOOM_CALLER_ADDRESS());

		Panels().push_back({ Title(icon, name, name), std::move(draw), std::move(update), std::move(drop), false, owner });
	};

	void ExtensionRegistry::AddMenuItem(
		const std::string& menu,
		const std::string& name,
		std::function<void(const std::string& project)> select,
		std::function<bool(const std::string& project)> enabled,
		std::function<std::string(const std::string& project)> tooltip)
	{
		const void* const owner = ModuleOf(LOOM_CALLER_ADDRESS());

		MenuItems().push_back({ menu, name, std::move(select), std::move(enabled), std::move(tooltip), owner });
	};

	std::list<ExtensionRegistry::MenuItem>& ExtensionRegistry::MenuItems()
	{
		static std::list<MenuItem> items{ };

		return items;
	};

	std::list<ExtensionRegistry::Panel>& ExtensionRegistry::Panels()
	{
		static std::list<Panel> panels{ };

		return panels;
	};

	std::string ExtensionRegistry::TabState()
	{
		std::string state;

		for (const Panel& panel : Panels())
		{
			if (!Listed(panel))
				continue;

			const std::string_view id = PanelId(panel.title);

			state += std::string(id) + TAB_FIELD + (panel.shown ? TAB_YES : TAB_NO);

			if (const ImGuiWindow* const window = ImGui::FindWindowByName(panel.title.c_str()))
			{
				const bool selected = window->DockNode != nullptr
					&& window->DockNode->TabBar != nullptr
					&& window->DockNode->TabBar->SelectedTabId == window->TabId;

				state += TAB_FIELD + std::to_string(window->DockId) + TAB_FIELD + std::to_string(window->DockOrder) + TAB_FIELD + (selected ? TAB_YES : TAB_NO);
			};

			state += "\n";
		};

		return state;
	};

	bool ExtensionRegistry::SaveIfTabsChanged(std::string& last)
	{
		if (ImGui::GetCurrentContext() == nullptr
			|| ImGui::GetIO().IniFilename == nullptr
			|| !GImGui->SettingsLoaded)
			return false;

		std::string state = TabState();

		if (state == last)
			return false;

		const bool first = last.empty();

		last = std::move(state);

		if (first)
			return false;

		ImGui::SaveIniSettingsToDisk(ImGui::GetIO().IniFilename);

		return true;
	};

	void ExtensionRegistry::AddPanelSettings(
		const char* const typeName,
		Restore restore)
	{
		RestoreFunction() = std::move(restore);

		ImGuiSettingsHandler handler;
		handler.TypeName = typeName;
		handler.TypeHash = ImHashStr(handler.TypeName);

		handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler*, const char* name) -> void*
		{
			return std::strcmp(name, PANEL_ENTRY) == 0 ? (void*)PANEL_ENTRY : nullptr;
		};

		handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void*, const char* line)
		{
			const char* const equals = std::strrchr(line, '=');

			if (equals == nullptr)
				return;

			const std::string_view name(line, equals);

			Panel* matched = nullptr;

			for (Panel& panel : Panels())
				if (Listed(panel)
					&& PanelId(panel.title) == name)
				{
					panel.shown = equals[1] == '1';
					matched = &panel;
				};

			const Restore& restore = RestoreFunction();

			if (matched != nullptr
				|| equals[1] != '1'
				|| !restore)
				return;

			if (!restore(name))
			{
				ImGui::MarkIniSettingsDirty();
				return;
			};

			for (Panel& panel : Panels())
				if (Listed(panel)
					&& PanelId(panel.title) == name)
					panel.shown = true;
		};

		handler.ApplyAllFn = [](ImGuiContext*, ImGuiSettingsHandler*)
		{
			LayoutJustLoaded() = true;
		};

		handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* buffer)
		{
			buffer->appendf("[%s][%s]\n", handler->TypeName, PANEL_ENTRY);

			for (const Panel& panel : Panels())
			{
				if (!Listed(panel))
					continue;

				const std::string_view id = PanelId(panel.title);

				buffer->appendf("%.*s=%d\n", (int)id.size(), id.data(), panel.shown ? 1 : 0);
			};

			buffer->append("\n");
		};

		ImGui::AddSettingsHandler(&handler);
	};

	void ExtensionRegistry::DrawAll(
		const std::string& project,
		std::vector<std::string>& dropped,
		const Pad& pad,
		const Begun& begun,
		const std::function<void()>& drawn)
	{
		for (Panel& panel : Panels())
			if (panel.update)
				panel.update(project);

		const bool focusPending = std::any_of(Panels().begin(), Panels().end(), [](const Panel& panel) { return panel.shown && panel.focusing; });
		const bool keepFocus = focusPending || LayoutJustLoaded();

		for (Panel& panel : Panels())
		{
			if (!panel.shown)
				continue;

			const bool open = [&panel, &pad, keepFocus]
			{
				const ImGuiWindow* const window = ImGui::FindWindowByName(panel.title.c_str());
				const ImGuiWindowFlags flags = (window == nullptr && keepFocus) || std::exchange(panel.quiet, false) ? ImGuiWindowFlags_NoFocusOnAppearing : ImGuiWindowFlags_None;
				const bool made = window != nullptr;

				const auto begin = [&panel, flags, made](bool* const result)
				{
					if (panel.focusing
						&& !made)
						ImGui::SetNextWindowFocus();

					panel.focusing = false;
					*result = ImGui::Begin(panel.title.c_str(), &panel.shown, flags);
				};

				bool began = false;

				if (!pad)
				{
					begin(&began);
					return began;
				};

				// A floating window keeps its title bar at the normal height; one not made yet may be docked by saved layout.
				pad(window == nullptr || window->DockId != 0, [&begin, &began] { begin(&began); });

				return began;
			}();

			if (begun)
				begun(panel.title);

			if (open)
			{
				panel.draw(project);

				if (panel.drop && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !dropped.empty())
				{
					std::vector<std::string> files;
					files.swap(dropped);
					panel.drop(files);
				};
			};

			ImGui::End();
		};

		if (drawn)
			drawn();

		dropped.clear();
		LayoutJustLoaded() = false;
	};
};
