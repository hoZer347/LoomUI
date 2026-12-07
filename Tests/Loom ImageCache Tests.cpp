#include "doctest.h"

#include "Testing/Headless.h"
#include "Testing/Load.h"

#include "ImageCache.h"
#include "Images.h"
#include "Text.h"

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

using Loom::Testing::load_slack;

using Loom::ImageCache;

#pragma region Helpers

namespace
{
	constexpr auto wait_limit = std::chrono::seconds(20) * load_slack;
	constexpr auto wait_step = std::chrono::milliseconds(5);
	constexpr auto slow_load = std::chrono::milliseconds(200);
	constexpr auto settle = std::chrono::milliseconds(100);
	constexpr uint8_t grey = 128;
	constexpr uint8_t opaque = 255;
	constexpr int loaded_width = 6;
	constexpr int loaded_height = 4;
	constexpr int file_width = 9;
	constexpr int file_height = 3;
	constexpr const char* loaded_key = "loom:loaded";
	constexpr const char* empty_key = "loom:empty";
	constexpr const char* slow_key = "loom:slow";

	struct Context final
	{
		const Loom::Testing::Headless screen{ Loom::Testing::Headless::Options{ .buildFonts = false } };
	};

	struct Scratch final
	{
		Scratch() :
			path(std::filesystem::temp_directory_path() / "Loom ImageCache")
		{
			std::filesystem::create_directories(path);
		};

		~Scratch()
		{
			std::error_code ignored;
			std::filesystem::remove_all(path, ignored);
		};

		Scratch(const Scratch&) = delete;
		Scratch& operator=(const Scratch&) = delete;

		const std::filesystem::path path;
	};

	std::string Png(
		int width,
		int height)
	{
		Loom::Images::Pixels pixels;
		pixels.width = width;
		pixels.height = height;

		for (int index = 0; index < width * height; index++)
			pixels.rgba.insert(pixels.rgba.end(), { grey, grey, grey, opaque });

		const std::string bytes = Loom::Images::Encode(pixels, Loom::Images::Format::Png);

		REQUIRE(!bytes.empty());

		return bytes;
	};

	// Counts each key it is asked for, and supplies bytes only for the keys it was given.
	struct Loads final
	{
		ImageCache::Loader Loader()
		{
			return [this](const std::string& key, std::string& bytes)
			{
				if (key == slow_key)
					std::this_thread::sleep_for(slow_load);

				const std::lock_guard lock(m_mutex);
				m_asked[key]++;

				const auto found = m_supplied.find(key);

				if (found == m_supplied.end())
					return false;

				bytes = found->second;

				return true;
			};
		};

		void Supply(
			const std::string& key,
			const std::string& bytes)
		{
			const std::lock_guard lock(m_mutex);
			m_supplied[key] = bytes;
		};

		int Asked(const std::string& key)
		{
			const std::lock_guard lock(m_mutex);
			return m_asked[key];
		};

	private:
		std::mutex m_mutex;
		std::map<std::string, std::string> m_supplied;
		std::map<std::string, int> m_asked;
	};

	template<typename Done>
	bool Pump(
		ImageCache& cache,
		Done&& done)
	{
		const auto deadline = std::chrono::steady_clock::now() + wait_limit;

		while (!done() && std::chrono::steady_clock::now() < deadline)
		{
			cache.Update();
			std::this_thread::sleep_for(wait_step);
		};

		return done();
	};

	bool Settled(
		ImageCache& cache,
		const std::string& key)
	{
		return Pump(cache, [&cache, &key] { return cache.Find(key).state != ImageCache::State::Waiting; });
	};

	bool Reached(
		const std::atomic<int>& count,
		int wanted)
	{
		const auto deadline = std::chrono::steady_clock::now() + wait_limit;

		while (count < wanted && std::chrono::steady_clock::now() < deadline)
			std::this_thread::sleep_for(wait_step);

		return count >= wanted;
	};

	constexpr const char* animated_key = "loom:animated";
	constexpr const char* still_key = "loom:still";
	constexpr int gif_side = 2;
	constexpr int gif_pixels = gif_side * gif_side;
	constexpr int fast_delay = 2;
	constexpr int no_delay = 0;
	constexpr int keep = 1;
	constexpr int clear = 2;
	constexpr uint16_t forever = 0;
	constexpr auto default_delay = std::chrono::milliseconds(100);
	constexpr auto delay_floor = std::chrono::milliseconds(80);
	constexpr auto played_out = std::chrono::milliseconds(300);

	// The four colours of the test GIFs' global table, by index. see_through is drawn as transparent.
	enum Colour : uint8_t { red, green, blue, see_through };

	constexpr uint8_t table[] = { 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0 };
	constexpr uint8_t colour_rgb[][3] = { { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 } };

	struct GifFrame final
	{
		std::vector<uint8_t> indices;
		int left = 0;
		int top = 0;
		int width = gif_side;
		int height = gif_side;
		int delay = fast_delay;
		int disposal = keep;
	};

	// A GIF on a 2x2 canvas, encoded by hand: a clear code before every pixel keeps each LZW code three bits wide.
	std::string Gif(
		const std::vector<GifFrame>& frames,
		std::optional<uint16_t> loops)
	{
		constexpr uint8_t min_code_size = 2;
		constexpr uint32_t clear_code = 4;
		constexpr uint32_t end_code = 5;
		constexpr int code_bits = 3;
		constexpr uint8_t global_table = 0x91;
		constexpr uint8_t transparent_flag = 1;
		constexpr int disposal_shift = 2;
		constexpr size_t block_limit = 255;

		std::string bytes = "GIF89a";
		const auto byte = [&bytes](int value) { bytes.push_back(static_cast<char>(value)); };
		const auto word = [&byte](int value) { byte(value & 0xFF); byte(value >> 8); };

		word(gif_side);
		word(gif_side);
		byte(global_table);
		byte(0);
		byte(0);
		bytes.append(reinterpret_cast<const char*>(table), sizeof(table));

		if (loops)
		{
			byte(0x21);
			byte(0xFF);
			byte(11);
			bytes += "NETSCAPE2.0";
			byte(3);
			byte(1);
			word(*loops);
			byte(0);
		};

		for (const GifFrame& frame : frames)
		{
			byte(0x21);
			byte(0xF9);
			byte(4);
			byte(frame.disposal << disposal_shift | transparent_flag);
			word(frame.delay);
			byte(see_through);
			byte(0);

			byte(0x2C);
			word(frame.left);
			word(frame.top);
			word(frame.width);
			word(frame.height);
			byte(0);

			std::string packed;
			uint32_t pending = 0;
			int filled = 0;
			const auto code = [&packed, &pending, &filled](uint32_t value)
			{
				pending |= value << filled;
				filled += code_bits;

				while (filled >= 8)
				{
					packed.push_back(static_cast<char>(pending & 0xFF));
					pending >>= 8;
					filled -= 8;
				};
			};

			for (const uint8_t index : frame.indices)
			{
				code(clear_code);
				code(index);
			};

			code(end_code);

			if (filled > 0)
				packed.push_back(static_cast<char>(pending & 0xFF));

			byte(min_code_size);

			for (size_t at = 0; at < packed.size(); at += block_limit)
			{
				const size_t length = std::min(block_limit, packed.size() - at);
				byte(static_cast<int>(length));
				bytes.append(packed, at, length);
			};

			byte(0);
		};

		byte(0x3B);

		return bytes;
	};

	// The texture's pixel at index, as a colour of the table, or see_through when its alpha is zero.
	std::optional<Colour> Shown(
		const ImTextureData& texture,
		int index)
	{
		constexpr int channels = 4;
		const uint8_t* const pixel = static_cast<const uint8_t*>(texture.Pixels) + index * channels;

		if (pixel[3] == 0)
			return see_through;

		for (uint8_t colour = red; colour < see_through; colour++)
			if (pixel[0] == colour_rgb[colour][0] && pixel[1] == colour_rgb[colour][1] && pixel[2] == colour_rgb[colour][2])
				return static_cast<Colour>(colour);

		return std::nullopt;
	};

	std::vector<std::optional<Colour>> Canvas(const ImTextureData& texture)
	{
		std::vector<std::optional<Colour>> canvas;

		for (int index = 0; index < gif_pixels; index++)
			canvas.push_back(Shown(texture, index));

		return canvas;
	};

	using Expected = std::vector<std::optional<Colour>>;

	// Draws the key each pass, as a frame loop would, until its texture shows wanted.
	bool Plays(
		ImageCache& cache,
		const std::string& key,
		const Expected& wanted)
	{
		return Pump(cache, [&cache, &key, &wanted]
		{
			const ImageCache::Entry& entry = cache.Use(key);
			return entry.texture != nullptr && Canvas(*entry.texture) == wanted;
		});
	};

	void Drop(const ImageCache::Entry& entry)
	{
		if (entry.texture != nullptr)
			entry.texture->Status = ImTextureStatus_Destroyed;
	};
};

#pragma endregion

TEST_SUITE("Loom ImageCache")
{
	TEST_CASE("a key the loader supplies measures from its bytes, with no file")
	{
		Loads loads;
		loads.Supply(loaded_key, Png(loaded_width, loaded_height));

		ImageCache cache({ }, loads.Loader());

		REQUIRE(Settled(cache, loaded_key));

		const ImageCache::Entry& entry = cache.Find(loaded_key);

		CHECK(entry.error.empty());
		REQUIRE(entry.state == ImageCache::State::Ready);
		CHECK(entry.width == loaded_width);
		CHECK(entry.height == loaded_height);
		CHECK(loads.Asked(loaded_key) == 1);
	};

	TEST_CASE("a key the loader passes on is read as a file path")
	{
		const Scratch scratch;
		const std::filesystem::path file = scratch.path / "shot.png";
		const std::string png = Png(file_width, file_height);

		{
			std::ofstream stream(file, std::ios::binary);
			stream.write(png.data(), (std::streamsize)png.size());
		};

		Loads loads;
		ImageCache cache({ }, loads.Loader());
		const std::string key = Loom::Text::PathUtf8(file);

		REQUIRE(Settled(cache, key));

		const ImageCache::Entry& entry = cache.Find(key);

		REQUIRE(entry.state == ImageCache::State::Ready);
		CHECK(entry.width == file_width);
		CHECK(entry.height == file_height);
		CHECK(loads.Asked(key) == 1);
	};

	TEST_CASE("with no loader every key is a file path, and a missing one fails by name")
	{
		const Scratch scratch;
		ImageCache cache;
		const std::string key = Loom::Text::PathUtf8(scratch.path / "gone.png");

		REQUIRE(Settled(cache, key));

		const ImageCache::Entry& entry = cache.Find(key);

		CHECK(entry.state == ImageCache::State::Failed);
		CHECK(entry.error == "Image not found: gone.png");
	};

	TEST_CASE("empty bytes from the loader fail as not an image, not as a missing file")
	{
		Loads loads;
		loads.Supply(empty_key, "");

		ImageCache cache({ }, loads.Loader());

		REQUIRE(Settled(cache, empty_key));

		const ImageCache::Entry& entry = cache.Find(empty_key);

		CHECK(entry.state == ImageCache::State::Failed);
		CHECK(entry.error == "Not an image.");
	};

	TEST_CASE("a measured key is cached, so finding it again asks the loader nothing")
	{
		Loads loads;
		loads.Supply(loaded_key, Png(loaded_width, loaded_height));

		ImageCache cache({ }, loads.Loader());

		REQUIRE(Settled(cache, loaded_key));

		const uint32_t changes = cache.Changes();

		for (int round = 0; round < 3; round++)
		{
			cache.Find(loaded_key);
			cache.Update();
		};

		std::this_thread::sleep_for(settle);
		cache.Update();

		CHECK(loads.Asked(loaded_key) == 1);
		CHECK(cache.Changes() == changes);
	};

	TEST_CASE("a used key decodes through the loader once, and its texture is kept")
	{
		const Context context;
		Loads loads;
		loads.Supply(loaded_key, Png(loaded_width, loaded_height));

		ImageCache cache({ }, loads.Loader());

		REQUIRE(Pump(cache, [&cache] { return cache.Use(loaded_key).texture != nullptr; }));

		ImTextureData* const texture = cache.Find(loaded_key).texture;

		CHECK(texture->Width == loaded_width);
		CHECK(texture->Height == loaded_height);
		CHECK(loads.Asked(loaded_key) == 2);

		for (int round = 0; round < 3; round++)
		{
			CHECK(cache.Use(loaded_key).texture == texture);
			cache.Update();
		};

		std::this_thread::sleep_for(settle);
		cache.Update();

		CHECK(loads.Asked(loaded_key) == 2);
		CHECK_FALSE(cache.Find(loaded_key).decoding);

		Drop(cache.Find(loaded_key));
	};

	TEST_CASE("each result counts as a change, failed or ready, and finished is called for each job")
	{
		Loads loads;
		loads.Supply(loaded_key, Png(loaded_width, loaded_height));
		loads.Supply(empty_key, "");

		std::atomic<int> finished = 0;
		ImageCache cache([&finished]() { ++finished; }, loads.Loader());
		const uint32_t start = cache.Changes();

		cache.Find(loaded_key);
		cache.Find(empty_key);

		REQUIRE(Settled(cache, loaded_key));
		REQUIRE(Settled(cache, empty_key));

		CHECK(Reached(finished, 2));
		CHECK(cache.Changes() == start + 2);
	};

	TEST_CASE("a cache let go while its loader is still running waits for it and leaves nothing behind")
	{
		Loads loads;
		loads.Supply(slow_key, Png(loaded_width, loaded_height));

		std::atomic<int> finished = 0;

		{
			ImageCache cache([&finished]() { ++finished; }, loads.Loader());

			cache.Find(slow_key);
			cache.Find(loaded_key);
		};

		CHECK(loads.Asked(slow_key) == 1);
		CHECK(loads.Asked(loaded_key) == 0);
		CHECK(finished == 1);
	};

	TEST_CASE("an animated GIF is measured with its frame count, and a still image has one frame")
	{
		Loads loads;
		loads.Supply(animated_key, Gif({ { { red, red, red, red } }, { { green, green, green, green } }, { { blue, blue, blue, blue } } }, forever));
		loads.Supply(still_key, Png(loaded_width, loaded_height));

		ImageCache cache({ }, loads.Loader());

		REQUIRE(Settled(cache, animated_key));
		REQUIRE(Settled(cache, still_key));

		CHECK(cache.Find(animated_key).frames == 3);
		CHECK(cache.Find(animated_key).width == gif_side);
		CHECK(cache.Find(still_key).frames == 1);
	};

	TEST_CASE("a drawn GIF plays in its texture, each frame over the last where it is not transparent, and loops")
	{
		const Context context;
		Loads loads;
		loads.Supply(animated_key, Gif({
			{ { red, red, red, red } },
			{ { green, see_through, see_through, blue } },
			{ { blue }, 1, 0, 1, 1 } }, forever));

		ImageCache cache({ }, loads.Loader());

		CHECK(Plays(cache, animated_key, { red, red, red, red }));
		CHECK(Plays(cache, animated_key, { green, red, red, blue }));
		CHECK(Plays(cache, animated_key, { green, blue, red, blue }));
		CHECK(Plays(cache, animated_key, { red, red, red, red }));

		Drop(cache.Find(animated_key));
	};

	TEST_CASE("a frame that disposes to the background leaves its area transparent for the next")
	{
		const Context context;
		Loads loads;
		GifFrame cleared{ { red, red, red, red } };
		cleared.disposal = clear;
		loads.Supply(animated_key, Gif({ cleared, { { green }, 0, 0, 1, 1 } }, forever));

		ImageCache cache({ }, loads.Loader());

		CHECK(Plays(cache, animated_key, { green, see_through, see_through, see_through }));

		Drop(cache.Find(animated_key));
	};

	TEST_CASE("a GIF with no loop count plays once and stays on its last frame")
	{
		const Context context;
		Loads loads;
		loads.Supply(animated_key, Gif({ { { red, red, red, red } }, { { blue, blue, blue, blue } } }, std::nullopt));

		ImageCache cache({ }, loads.Loader());

		REQUIRE(Plays(cache, animated_key, { blue, blue, blue, blue }));

		const auto until = std::chrono::steady_clock::now() + played_out;

		while (std::chrono::steady_clock::now() < until)
		{
			cache.Use(animated_key);
			cache.Update();
			std::this_thread::sleep_for(wait_step);
		};

		CHECK(Canvas(*cache.Find(animated_key).texture) == Expected{ blue, blue, blue, blue });

		Drop(cache.Find(animated_key));
	};

	TEST_CASE("a drawn animation asks for a wake at its next frame, once, and a still image never does")
	{
		const Context context;
		Loads loads;
		loads.Supply(animated_key, Gif({ { { red, red, red, red }, 0, 0, gif_side, gif_side, no_delay }, { { blue, blue, blue, blue } } }, forever));
		loads.Supply(still_key, Png(loaded_width, loaded_height));

		ImageCache cache({ }, loads.Loader());

		REQUIRE(Pump(cache, [&cache] { return cache.Use(still_key).texture != nullptr; }));
		ImageCache::TakeDue();
		cache.Use(still_key);
		CHECK_FALSE(ImageCache::TakeDue().has_value());

		REQUIRE(Plays(cache, animated_key, { red, red, red, red }));
		ImageCache::TakeDue();
		cache.Use(animated_key);

		const auto now = std::chrono::steady_clock::now();
		const std::optional<std::chrono::steady_clock::time_point> due = ImageCache::TakeDue();

		REQUIRE(due.has_value());
		CHECK(*due - now <= default_delay);
		CHECK_FALSE(ImageCache::TakeDue().has_value());

		Drop(cache.Find(still_key));
		Drop(cache.Find(animated_key));
	};

	TEST_CASE("a frame with no delay shows for a tenth of a second, as browsers play it")
	{
		const Context context;
		Loads loads;
		loads.Supply(animated_key, Gif({ { { red, red, red, red }, 0, 0, gif_side, gif_side, no_delay }, { { blue, blue, blue, blue } } }, forever));

		ImageCache cache({ }, loads.Loader());

		REQUIRE(Plays(cache, animated_key, { red, red, red, red }));
		const auto shown = std::chrono::steady_clock::now();
		REQUIRE(Plays(cache, animated_key, { blue, blue, blue, blue }));

		CHECK(std::chrono::steady_clock::now() - shown >= delay_floor);

		Drop(cache.Find(animated_key));
	};
};
