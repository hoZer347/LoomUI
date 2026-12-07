#pragma once

#include "Images.h"

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>


struct ImTextureData;

namespace Loom
{
	/**
	* Loom::ImageCache
	* - The images a window shows. Sizes are read once for laying out, on a thread,
	*   so a long scrolling list decodes nothing until it scrolls into view
	* - ImGui's backend does the upload, so this works on either renderer.
	*   Textures not drawn for a while go, and come back when next drawn
	* - A key is a file path unless the loader supplies the bytes for it, which it does by returning true
	*   and setting them, empty bytes failing as not an image
	* - An animated GIF plays in its texture: the next frame is composed on the worker once its time has come,
	*   if it was drawn since the last, and only the rectangle that changed is uploaded. A texture let go stops it
	* - A job starts as soon as it is asked for, and finished is called from its thread
	*   when it ends, so the owner can wake a waiting frame loop to take the result
	*/
	struct ImageCache final
	{
		enum class State : uint8_t
		{
			Waiting,
			Ready,
			Failed,
		};

		struct Entry
		{
			State state = State::Waiting;
			int width = 0;
			int height = 0;
			int frames = 1;
			std::string error;
			ImTextureData* texture = nullptr;
			bool decoding = false;
			std::chrono::steady_clock::time_point used{ };
		};

		using Loader = std::function<bool(const std::string& key, std::string& bytes)>;

		explicit ImageCache(std::function<void()> finished = { }, Loader loader = { });
		~ImageCache();

		ImageCache(const ImageCache&) = delete;
		ImageCache& operator=(const ImageCache&) = delete;

		void Update();

		const Entry& Find(const std::string& path);

		const Entry& Use(const std::string& path);

		uint32_t Changes() const { return m_changes; };

		// The soonest time an animation drawn with Use since the last call shows its next frame. Nothing when none was drawn.
		static std::optional<std::chrono::steady_clock::time_point> TakeDue();

	private:
		struct Job
		{
			std::string path;
			bool decode = false;
			bool animate = false;
			uint64_t serial = 0;
			std::unique_ptr<Images::Animation> animation;
		};

		struct Playing
		{
			std::unique_ptr<Images::Animation> animation;
			uint64_t serial = 0;
			bool drawn = false;
			bool done = false;
			std::chrono::steady_clock::time_point due{ };
		};

		struct Finished
		{
			std::string path;
			bool decode = false;
			bool loaded = false;
			bool animate = false;
			uint64_t serial = 0;
			int width = 0;
			int height = 0;
			int frames = 1;
			int delay = 0;
			Images::Region dirty;
			std::string error;
			Images::Pixels pixels;
			std::unique_ptr<Images::Animation> animation;
		};

		static Finished Run(Job job, const Loader& loader);
		static Finished Play(Job job);

		void Start();
		void Take(Finished finished);
		void TakeFrame(Finished finished, Entry& entry);
		void Advance();
		void Release(const std::string& path, Entry& entry);
		void Bury();

		std::unordered_map<std::string, Entry> m_entries{ };
		std::deque<Job> m_jobs{ };
		std::future<void> m_running{ };
		std::future<Finished> m_result{ };
		std::unordered_map<std::string, Playing> m_playing{ };
		std::vector<ImTextureData*> m_dying{ };
		uint64_t m_serial = 0;
		uint32_t m_changes = 0;
		const std::function<void()> m_finished;
		const Loader m_loader;
	};
};
