#include "ImageCache.h"

#include "Text.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <cstdint>
#include <algorithm>
#include <cstring>
#include <optional>
#include <utility>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <GL/gl.h>


namespace Loom
{
	namespace
	{
		constexpr int texture_side = 1536;
		constexpr auto unused_limit = std::chrono::seconds(30);
		constexpr int bytes_per_pixel = 4;

		std::optional<std::chrono::steady_clock::time_point>& Due()
		{
			static std::optional<std::chrono::steady_clock::time_point> due;

			return due;
		};

		// The OpenGL backend keeps nothing but the GL texture in TexID, so a texture can be freed
		// without a frame to run the backend's own destroy, which a library about to unload cannot wait for.
		void Discard(ImTextureData* texture)
		{
			if (texture->TexID != ImTextureID_Invalid && wglGetCurrentContext() != nullptr)
			{
				const GLuint id = (GLuint)(intptr_t)texture->TexID;
				glDeleteTextures(1, &id);
			};

			ImGui::GetPlatformIO().Textures.find_erase(texture);
			ImGui::UnregisterUserTexture(texture);
			IM_DELETE(texture);
		};
	};

	ImageCache::ImageCache(
		std::function<void()> finished,
		Loader loader) :
		m_finished(std::move(finished)),
		m_loader(std::move(loader))
	{
	};

	ImageCache::~ImageCache()
	{
		m_jobs.clear();

		if (m_running.valid())
			m_running.wait();

		if (ImGui::GetCurrentContext() == nullptr)
			return;

		for (std::pair<const std::string, Entry>& item : m_entries)
			Release(item.first, item.second);

		for (ImTextureData* const texture : m_dying)
			Discard(texture);
	};

	void ImageCache::Update()
	{
		if (m_result.valid() && m_result.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
			Take(m_result.get());

		Advance();
		Start();

		const auto now = std::chrono::steady_clock::now();

		for (std::pair<const std::string, Entry>& item : m_entries)
			if (item.second.texture != nullptr && now - item.second.used > unused_limit)
				Release(item.first, item.second);

		Bury();
	};

	std::optional<std::chrono::steady_clock::time_point> ImageCache::TakeDue()
	{
		return std::exchange(Due(), std::nullopt);
	};

	void ImageCache::Advance()
	{
		const auto now = std::chrono::steady_clock::now();

		for (std::pair<const std::string, Playing>& item : m_playing)
		{
			Playing& playing = item.second;

			if (playing.animation == nullptr || playing.done || !playing.drawn || now < playing.due)
				continue;

			playing.drawn = false;
			m_jobs.push_front({ item.first, false, true, playing.serial, std::move(playing.animation) });
		};
	};

	const ImageCache::Entry& ImageCache::Find(const std::string& path)
	{
		const auto [found, added] = m_entries.try_emplace(path);

		if (added)
		{
			m_jobs.push_back({ path, false });
			Start();
		};

		return found->second;
	};

	const ImageCache::Entry& ImageCache::Use(const std::string& path)
	{
		Find(path);

		Entry& entry = m_entries.at(path);
		entry.used = std::chrono::steady_clock::now();

		if (const auto playing = m_playing.find(path); playing != m_playing.end())
		{
			playing->second.drawn = true;

			if (!playing->second.done)
			{
				std::optional<std::chrono::steady_clock::time_point>& due = Due();
				due = due ? std::min(*due, playing->second.due) : playing->second.due;
			};
		};

		if (entry.state == State::Ready && entry.texture == nullptr && !entry.decoding)
		{
			entry.decoding = true;
			m_jobs.push_front({ path, true, entry.frames > 1 });
			Start();
		};

		return entry;
	};

	void ImageCache::Start()
	{
		if (m_result.valid()
			|| m_jobs.empty())
			return;

		std::promise<Finished> result;
		m_result = result.get_future();

		// The result is set before finished is called, so a loop woken by finished always finds it ready.
		m_running = std::async(
			std::launch::async,
			[job = std::move(m_jobs.front()), finished = m_finished, loader = m_loader, result = std::move(result)]() mutable
			{
				result.set_value(Run(std::move(job), loader));

				if (finished)
					finished();
			});

		m_jobs.pop_front();
	};

	ImageCache::Finished ImageCache::Play(Job job)
	{
		Finished finished;
		finished.path = std::move(job.path);
		finished.animate = true;
		finished.serial = job.serial;
		finished.loaded = job.animation->Advance(finished.pixels, finished.dirty, finished.delay);
		finished.animation = std::move(job.animation);

		return finished;
	};

	ImageCache::Finished ImageCache::Run(Job job, const Loader& loader)
	{
		if (job.animation != nullptr)
			return Play(std::move(job));

		Finished finished;
		finished.path = std::move(job.path);
		finished.decode = job.decode;

		std::string bytes;
		const bool supplied = loader && loader(finished.path, bytes);

		if (job.decode && job.animate)
		{
			finished.loaded = supplied || Images::ReadFile(Text::Utf8Path(finished.path), bytes, finished.error);

			if (finished.loaded)
			{
				finished.animation = Images::Animation::Open(std::move(bytes), texture_side);
				finished.loaded = finished.animation != nullptr
					&& finished.animation->Advance(finished.pixels, finished.dirty, finished.delay);

				if (!finished.loaded)
				{
					finished.animation.reset();
					finished.error = "Not an image.";
				};
			};

			return finished;
		};

		if (supplied)
		{
			finished.loaded = job.decode
				? Images::DecodeBytes(bytes, texture_side, finished.pixels, finished.error)
				: Images::MeasureBytes(bytes, finished.width, finished.height, finished.error, &finished.frames);

			return finished;
		};

		const std::filesystem::path file = Text::Utf8Path(finished.path);

		finished.loaded = job.decode
			? Images::Decode(file, texture_side, finished.pixels, finished.error)
			: Images::Measure(file, finished.width, finished.height, finished.error, &finished.frames);

		return finished;
	};

	void ImageCache::Take(Finished finished)
	{
		Entry& entry = m_entries[finished.path];

		if (finished.animate && !finished.decode)
		{
			TakeFrame(std::move(finished), entry);
			return;
		};

		if (finished.decode)
			entry.decoding = false;

		if (!finished.loaded)
		{
			entry.state = State::Failed;
			entry.error = std::move(finished.error);
			m_changes++;
			return;
		};

		if (!finished.decode)
		{
			entry.state = State::Ready;
			entry.width = finished.width;
			entry.height = finished.height;
			entry.frames = finished.frames;
			m_changes++;
			return;
		};

		ImTextureData* const texture = IM_NEW(ImTextureData)();
		texture->Create(ImTextureFormat_RGBA32, finished.pixels.width, finished.pixels.height);
		std::memcpy(texture->GetPixels(), finished.pixels.rgba.data(), finished.pixels.rgba.size());
		ImGui::RegisterUserTexture(texture);

		entry.texture = texture;
		entry.used = std::chrono::steady_clock::now();

		if (finished.animation != nullptr)
		{
			Playing& playing = m_playing[finished.path];
			playing.serial = ++m_serial;
			playing.done = finished.animation->Done();
			playing.drawn = true;
			playing.due = entry.used + std::chrono::milliseconds(finished.delay);
			playing.animation = std::move(finished.animation);
		};
	};

	void ImageCache::TakeFrame(Finished finished, Entry& entry)
	{
		const auto found = m_playing.find(finished.path);

		if (found == m_playing.end()
			|| found->second.serial != finished.serial
			|| entry.texture == nullptr)
			return;

		Playing& playing = found->second;
		playing.animation = std::move(finished.animation);

		if (!finished.loaded)
		{
			playing.done = true;
			return;
		};

		ImTextureData* const texture = entry.texture;
		const Images::Region& dirty = finished.dirty;
		const size_t row = (size_t)finished.pixels.width * bytes_per_pixel;

		for (int y = 0; y < dirty.height; ++y)
			std::memcpy(texture->GetPixelsAt(dirty.x, dirty.y + y), finished.pixels.rgba.data() + y * row, row);

		if (texture->Status != ImTextureStatus_Destroyed && texture->Status != ImTextureStatus_WantDestroy)
			ImTextureDataQueueUpload(texture, dirty.x, dirty.y, dirty.width, dirty.height);

		playing.done = playing.animation->Done();
		playing.due = std::max(playing.due + std::chrono::milliseconds(finished.delay), std::chrono::steady_clock::now());
	};

	void ImageCache::Release(const std::string& path, Entry& entry)
	{
		m_playing.erase(path);

		if (entry.texture == nullptr)
			return;

		entry.texture->WantDestroyNextFrame = true;
		m_dying.push_back(std::exchange(entry.texture, nullptr));
	};

	void ImageCache::Bury()
	{
		std::erase_if(m_dying,
			[](ImTextureData* texture)
			{
				if (texture->Status != ImTextureStatus_Destroyed)
					return false;

				ImGui::UnregisterUserTexture(texture);
				IM_DELETE(texture);

				return true;
			});
	};
};
