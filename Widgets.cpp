#include "Widgets.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>


namespace Loom
{
	namespace
	{
		constexpr float Percent = 100;
		constexpr float Half = 0.5f;
		constexpr float SlimBarScale = 0.4f;
		constexpr int64_t Minute = 60;
		constexpr int64_t Hour = 3600;
		constexpr float Opaque = 1.0f;
	};

	std::string Widgets::WholePercent(const double share)
	{
		return std::to_string(std::lround(share * Percent)) + "%";
	};

	std::string Widgets::ShortAge(const int64_t seconds)
	{
		constexpr struct
		{
			int64_t size;
			const char* name;
		} units[] =
		{
			{ 1, "s" },
			{ Minute, "m" },
			{ Hour, "h" },
		};

		const int64_t whole = std::max<int64_t>(0, seconds);
		size_t index = 0;

		while (index + 1 < std::size(units) && whole >= units[index + 1].size)
			++index;

		int64_t value = (whole + units[index].size / 2) / units[index].size;

		if (index + 1 < std::size(units) && value * units[index].size >= units[index + 1].size)
		{
			++index;
			value = (whole + units[index].size / 2) / units[index].size;
		};

		return std::to_string(value) + units[index].name;
	};

	std::string Widgets::Age(
		const std::chrono::system_clock::time_point now,
		const std::chrono::system_clock::time_point time)
	{
		if (time == std::chrono::system_clock::time_point{ })
			return { };

		return ShortAge(std::chrono::duration_cast<std::chrono::seconds>(now - time).count());
	};

	void Widgets::Flip(
		std::set<std::string>& ids,
		const std::string& id)
	{
		if (!ids.erase(id))
			ids.insert(id);
	};

	std::string_view Widgets::FirstLine(const std::string_view text)
	{
		return text.substr(0, text.find_first_of("\r\n"));
	};

	ImVec4 Widgets::ThresholdTone(
		const double share,
		const double low,
		const double critical,
		const ImVec4& ok,
		const ImVec4& warn,
		const ImVec4& bad)
	{
		return share >= critical ? bad : share >= low ? warn : ok;
	};

	bool Widgets::CrossButton(
		const char* const id,
		const ImVec4& hover,
		const float inset,
		const float thickness)
	{
		const float side = ImGui::GetTextLineHeight();
		const bool pressed = ImGui::InvisibleButton(id, { side, side });
		const ImU32 colour = ImGui::GetColorU32(ImGui::IsItemHovered() ? hover : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
		const ImVec2 min = ImGui::GetItemRectMin();
		const ImVec2 max = ImGui::GetItemRectMax();
		const float away = side * inset;
		ImDrawList* const draw = ImGui::GetWindowDrawList();

		draw->AddLine({ min.x + away, min.y + away }, { max.x - away, max.y - away }, colour, thickness);
		draw->AddLine({ max.x - away, min.y + away }, { min.x + away, max.y - away }, colour, thickness);
		return pressed;
	};

	bool Widgets::ConfirmPopup(
		const char* const id,
		const char* const question,
		const char* const confirm,
		const char* const cancel)
	{
		if (!ImGui::BeginPopup(id))
			return false;

		ImGui::TextUnformatted(question);

		const bool confirmed = ImGui::Button(confirm);
		ImGui::SameLine();

		if (confirmed || ImGui::Button(cancel))
			ImGui::CloseCurrentPopup();

		ImGui::EndPopup();
		return confirmed;
	};

	void Widgets::SlimBar(
		const char* const label,
		const float labelWidth,
		const double share,
		const ImVec4& from,
		const ImVec4& to)
	{
		const float fill = std::clamp((float)share, 0.0f, 1.0f);
		const float height = ImGui::GetTextLineHeight() * SlimBarScale;
		const float left = ImGui::GetCursorPosX();

		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(label);
		ImGui::SameLine(left + labelWidth + ImGui::GetStyle().ItemSpacing.x);

		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		const float top = at.y + (ImGui::GetFrameHeight() - height) * Half;
		const ImVec2 min{ at.x, top };
		const ImVec2 max{ at.x + width, top + height };
		const ImVec2 split{ at.x + width * fill, max.y };
		const ImU32 start = ImGui::GetColorU32(from);
		const ImU32 end = ImGui::GetColorU32(to);

		ImGui::InvisibleButton(label, { width, ImGui::GetFrameHeight() });

		ImDrawList* const draw = ImGui::GetWindowDrawList();

		draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBg), height * Half);
		draw->AddRectFilledMultiColor(min, split, start, end, end, start);
	};

	void Widgets::DashedLine(
		ImDrawList* const draw,
		const std::vector<ImVec2>& points,
		const ImU32 colour,
		const float length,
		const float gap,
		const float thickness)
	{
		float into = 0;

		for (size_t index = 1; index < points.size(); ++index)
		{
			const ImVec2 from = points[index - 1];
			const ImVec2 step{ points[index].x - from.x, points[index].y - from.y };
			const float span = std::hypot(step.x, step.y);

			for (float start = -into; start < span; start += length + gap)
			{
				const float on = std::max(start, 0.0f);
				const float off = std::min(start + length, span);

				if (off > on)
					draw->AddLine(
						{ from.x + step.x * on / span, from.y + step.y * on / span },
						{ from.x + step.x * off / span, from.y + step.y * off / span },
						colour,
						thickness);
			};

			into = std::fmod(into + span, length + gap);
		};
	};

	void Widgets::PushRowSpan()
	{
		const ImDrawList& draw = *ImGui::GetWindowDrawList();
		ImGui::PushClipRect(draw.GetClipRectMin(), { ImGui::GetCurrentTable()->InnerClipRect.Max.x, draw.GetClipRectMax().y }, false);
	};

	void Widgets::PopRowSpan()
	{
		ImGui::PopClipRect();
	};

	void Widgets::SectionRow(
		const char* const name,
		const float inset,
		const float tint)
	{
		ImGui::TableNextRow();
		ImVec4 solid = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
		solid.w = Opaque;

		ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(solid));
		ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(ImGuiCol_Header, tint));
		ImGui::TableSetColumnIndex(0);
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetTextLineHeight() * inset);
		PushRowSpan();
		ImGui::TextUnformatted(name);
		PopRowSpan();
	};

	namespace
	{
		constexpr float ChoicesMaxLines = 8;
		constexpr float ToneIdle = 0.35f;
		constexpr float ToneHover = 0.55f;
		constexpr float TonePress = 0.75f;
		constexpr float ToneFrame = 0.9f;
		constexpr float HintAlpha = 0.5f;
		constexpr float ToneBorder = 1.0f;

		int ResizeText(ImGuiInputTextCallbackData* const data)
		{
			if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
			{
				std::string& text = *(std::string*)data->UserData;

				text.resize((size_t)data->BufTextLen);
				data->Buf = text.data();
			};

			return 0;
		};

		ImVec4 Tinted(
			const ImVec4& tone,
			const float strength)
		{
			return { tone.x, tone.y, tone.z, strength };
		};
	};

	bool Widgets::Choices(
		const char* const id,
		const std::vector<std::string>& options,
		const bool multiple,
		Choice& choice,
		const float width,
		const char* const hint,
		const std::function<void(size_t index)>& below)
	{
		bool changed = choice.ticked.size() != options.size();

		choice.ticked.resize(options.size());
		ImGui::PushID(id);

		for (size_t index = 0; index < options.size(); ++index)
		{
			ImGui::PushID((int)index);

			bool ticked = choice.ticked[index];

			if (multiple)
			{
				if (ImGui::Checkbox(options[index].c_str(), &ticked))
				{
					choice.ticked[index] = ticked;
					changed = true;
				};
			}
			else if (ImGui::RadioButton(options[index].c_str(), ticked))
			{
				choice.ticked.assign(options.size(), false);
				choice.ticked[index] = !ticked;
				changed = true;
			};

			if (below)
				below(index);

			ImGui::PopID();
		};

		changed |= GrowingText("##text", choice.text, width, hint);

		ImGui::PopID();
		return changed;
	};

	bool Widgets::GrowingText(
		const char* const id,
		std::string& text,
		const float width,
		const char* const hint)
	{
		const ImGuiStyle& style = ImGui::GetStyle();
		const float line = ImGui::GetTextLineHeight();
		const float wrap = std::max(width - style.FramePadding.x * 2, 1.0f);
		const float wrapped = text.empty() ? line : ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap).y;
		const float lines = std::clamp(std::ceil(wrapped / line), 1.0f, ChoicesMaxLines);
		const float height = lines * line + style.FramePadding.y * 2;

		const bool changed = ImGui::InputTextMultiline(
			id,
			text.data(),
			text.capacity() + 1,
			{ width, height },
			ImGuiInputTextFlags_WordWrap | ImGuiInputTextFlags_CallbackResize,
			ResizeText,
			&text);

		if (text.empty() && hint != nullptr && !ImGui::IsItemActive())
			ImGui::GetWindowDrawList()->AddText(
				{ ImGui::GetItemRectMin().x + style.FramePadding.x, ImGui::GetItemRectMin().y + style.FramePadding.y },
				ImGui::GetColorU32(ImGuiCol_Text, HintAlpha),
				hint);

		return changed;
	};

	bool Widgets::Answered(const Choice& choice)
	{
		return std::ranges::any_of(choice.ticked, [](const bool ticked) { return ticked; })
			|| choice.text.find_first_not_of(" \t\r\n") != std::string::npos;
	};

	std::vector<std::string> Widgets::Chosen(
		const std::vector<std::string>& options,
		const Choice& choice)
	{
		std::vector<std::string> chosen;

		for (size_t index = 0; index < options.size() && index < choice.ticked.size(); ++index)
			if (choice.ticked[index])
				chosen.push_back(options[index]);

		return chosen;
	};

	bool Widgets::ToneButton(
		const char* const label,
		const ImVec4& tone,
		const bool enabled)
	{
		ImGui::BeginDisabled(!enabled);
		ImGui::PushStyleColor(ImGuiCol_Button, Tinted(tone, ToneIdle));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Tinted(tone, ToneHover));
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, Tinted(tone, TonePress));
		ImGui::PushStyleColor(ImGuiCol_Border, Tinted(tone, ToneFrame));
		ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, ToneBorder);

		const bool pressed = ImGui::Button(label);

		ImGui::PopStyleVar();
		ImGui::PopStyleColor(4);
		ImGui::EndDisabled();
		return pressed && enabled;
	};
};
