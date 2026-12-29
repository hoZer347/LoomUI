#include "Images.h"

#include "Text.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <objidl.h>
#include <shellapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>


namespace Loom::Images
{
	using Microsoft::WRL::ComPtr;

	namespace
	{
		constexpr uintmax_t read_limit = 64 * 1024 * 1024;

		constexpr std::string_view gif_media = "image/gif";
		constexpr std::string_view gif_mark = "GIF8";
		constexpr std::string_view webp_media = "image/webp";
		constexpr std::string_view mp4_media = "video/mp4";
		constexpr std::string_view webm_media = "video/webm";

		constexpr std::string_view image_extensions[] = { ".png", ".jpg", ".jpeg", ".gif", ".webp", ".bmp" };

		constexpr wchar_t pick_filter[] = L"Images\0*.png;*.jpg;*.jpeg;*.gif;*.webp;*.bmp\0";
		constexpr DWORD pick_buffer = 32 * 1024;

		constexpr std::string_view base64_digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		constexpr size_t base64_group = 4;
		constexpr size_t byte_group = 3;
		constexpr int digit_bits = 6;
		constexpr int byte_bits = 8;
		constexpr uint32_t digit_mask = 63;
		constexpr uint32_t byte_mask = 255;

		#pragma region Windows Imaging

		struct ComScope final
		{
			explicit ComScope(DWORD model = COINIT_MULTITHREADED) :
				m_result(CoInitializeEx(nullptr, model))
			{
			};

			~ComScope()
			{
				if (SUCCEEDED(m_result))
					CoUninitialize();
			};

			ComScope(const ComScope&) = delete;
			ComScope& operator=(const ComScope&) = delete;

		private:
			HRESULT m_result;
		};

		ComPtr<IWICImagingFactory> Factory()
		{
			ComPtr<IWICImagingFactory> factory;
			CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));

			return factory;
		};

		ComPtr<IWICBitmapDecoder> DecoderOf(IWICImagingFactory& factory, const std::string& bytes)
		{
			ComPtr<IWICStream> stream;
			ComPtr<IWICBitmapDecoder> decoder;

			if (FAILED(factory.CreateStream(&stream)) ||
				FAILED(stream->InitializeFromMemory((BYTE*)bytes.data(), (DWORD)bytes.size())) ||
				FAILED(factory.CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)))
				return nullptr;

			return decoder;
		};

		ComPtr<IWICBitmapFrameDecode> FirstFrame(IWICImagingFactory& factory, const std::string& bytes)
		{
			const ComPtr<IWICBitmapDecoder> decoder = DecoderOf(factory, bytes);
			ComPtr<IWICBitmapFrameDecode> frame;

			if (!decoder || FAILED(decoder->GetFrame(0, &frame)))
				return nullptr;

			return frame;
		};

		bool Number(IWICMetadataQueryReader* reader, const wchar_t* name, UINT& value)
		{
			PROPVARIANT variant;
			PropVariantInit(&variant);

			if (reader == nullptr || FAILED(reader->GetMetadataByName(name, &variant)))
				return false;

			bool found = true;

			switch (variant.vt)
			{
			case VT_UI1:
				value = variant.bVal;
				break;
			case VT_UI2:
				value = variant.uiVal;
				break;
			case VT_UI4:
				value = variant.ulVal;
				break;
			default:
				found = false;
			};

			PropVariantClear(&variant);

			return found;
		};

		// The size a GIF shows at, which is its logical screen: a frame is only the part of it that changed.
		bool CanvasSize(IWICBitmapDecoder& decoder, UINT& width, UINT& height)
		{
			ComPtr<IWICMetadataQueryReader> reader;

			return SUCCEEDED(decoder.GetMetadataQueryReader(&reader))
				&& Number(reader.Get(), L"/logscrdesc/Width", width)
				&& Number(reader.Get(), L"/logscrdesc/Height", height)
				&& width != 0
				&& height != 0;
		};

		// How many times the file plays: 0 is without end. A GIF with no loop extension plays once,
		// and one with a count of n plays n more times after the first.
		int Plays(IWICBitmapDecoder& decoder)
		{
			constexpr size_t name_length = 8;
			constexpr char netscape_name[] = "NETSCAPE";
			constexpr char animexts_name[] = "ANIMEXTS";
			constexpr int loop_block = 1;
			constexpr size_t counted_block = 3;
			constexpr int byte_shift = 8;

			ComPtr<IWICMetadataQueryReader> reader;
			PROPVARIANT application;
			PropVariantInit(&application);

			if (FAILED(decoder.GetMetadataQueryReader(&reader)) ||
				FAILED(reader->GetMetadataByName(L"/appext/application", &application)))
				return 1;

			const bool looping = application.vt == (VT_UI1 | VT_VECTOR)
				&& application.caub.cElems >= name_length
				&& (std::memcmp(application.caub.pElems, netscape_name, name_length) == 0
					|| std::memcmp(application.caub.pElems, animexts_name, name_length) == 0);

			PropVariantClear(&application);

			PROPVARIANT data;
			PropVariantInit(&data);

			if (!looping || FAILED(reader->GetMetadataByName(L"/appext/data", &data)))
				return 1;

			int plays = 1;

			if (data.vt == (VT_UI1 | VT_VECTOR))
			{
				// WIC hands the data block with its length byte in front, though not always.
				const ULONG count = data.caub.cElems;
				const BYTE* const bytes = data.caub.pElems;
				const size_t at = count >= counted_block + 1 && bytes[0] == counted_block && bytes[1] == loop_block ? 2
					: count >= counted_block && bytes[0] == loop_block ? 1
					: count;

				if (at + 2 <= count)
				{
					const int loops = bytes[at] | bytes[at + 1] << byte_shift;
					plays = loops == 0 ? 0 : loops + 1;
				};
			};

			PropVariantClear(&data);

			return plays;
		};

		Region Joined(const Region& first, const Region& second)
		{
			if (first.width == 0 || first.height == 0)
				return second;

			if (second.width == 0 || second.height == 0)
				return first;

			const int left = std::min(first.x, second.x);
			const int top = std::min(first.y, second.y);
			const int right = std::max(first.x + first.width, second.x + second.width);
			const int bottom = std::max(first.y + first.height, second.y + second.height);

			return { left, top, right - left, bottom - top };
		};

		bool Convert(IWICImagingFactory& factory, IWICBitmapSource* frame, int side, Pixels& pixels)
		{
			constexpr UINT channels = 4;

			UINT width = 0;
			UINT height = 0;

			if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0)
				return false;

			ComPtr<IWICBitmapSource> source = frame;
			const UINT longest = std::max(width, height);

			if (longest > (UINT)side)
			{
				const double scale = (double)side / longest;
				width = std::max(1u, (UINT)(width * scale));
				height = std::max(1u, (UINT)(height * scale));

				ComPtr<IWICBitmapScaler> scaler;

				if (FAILED(factory.CreateBitmapScaler(&scaler)) ||
					FAILED(scaler->Initialize(source.Get(), width, height, WICBitmapInterpolationModeFant)))
					return false;

				source = scaler;
			};

			ComPtr<IWICFormatConverter> converter;

			if (FAILED(factory.CreateFormatConverter(&converter)) ||
				FAILED(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppRGBA,
					WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
				return false;

			pixels.width = (int)width;
			pixels.height = (int)height;
			pixels.rgba.resize((size_t)width * height * channels);

			return SUCCEEDED(converter->CopyPixels(nullptr, width * channels, (UINT)pixels.rgba.size(), pixels.rgba.data()));
		};

		std::string EncodeAs(IWICImagingFactory& factory, const Pixels& pixels, const GUID& container)
		{
			constexpr UINT channels = 4;

			ComPtr<IWICBitmap> bitmap;
			ComPtr<IStream> stream;
			ComPtr<IWICBitmapEncoder> encoder;
			ComPtr<IWICBitmapFrameEncode> frame;

			if (FAILED(factory.CreateBitmapFromMemory((UINT)pixels.width, (UINT)pixels.height, GUID_WICPixelFormat32bppRGBA,
					(UINT)pixels.width * channels, (UINT)pixels.rgba.size(), (BYTE*)pixels.rgba.data(), &bitmap)) ||
				FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
				FAILED(factory.CreateEncoder(container, nullptr, &encoder)) ||
				FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
				FAILED(encoder->CreateNewFrame(&frame, nullptr)) ||
				FAILED(frame->Initialize(nullptr)) ||
				FAILED(frame->WriteSource(bitmap.Get(), nullptr)) ||
				FAILED(frame->Commit()) ||
				FAILED(encoder->Commit()))
				return { };

			HGLOBAL memory = nullptr;
			STATSTG stat{ };

			if (FAILED(GetHGlobalFromStream(stream.Get(), &memory)) || FAILED(stream->Stat(&stat, STATFLAG_NONAME)))
				return { };

			const void* const locked = GlobalLock(memory);
			std::string bytes((const char*)locked, (size_t)stat.cbSize.QuadPart);
			GlobalUnlock(memory);

			return bytes;
		};

		#pragma endregion

		#pragma region Clipboard

		std::string BitmapFile(const std::string& dib)
		{
			constexpr WORD bitmap_mark = 0x4D42;
			constexpr size_t bitfield_masks = 3;
			constexpr WORD palette_depth = 8;

			if (dib.size() < sizeof(BITMAPINFOHEADER))
				return { };

			BITMAPINFOHEADER info{ };
			std::memcpy(&info, dib.data(), sizeof(info));

			size_t colors = info.biClrUsed;

			if (colors == 0 && info.biBitCount <= palette_depth)
				colors = (size_t)1 << info.biBitCount;

			if (info.biCompression == BI_BITFIELDS && info.biSize == sizeof(BITMAPINFOHEADER))
				colors = bitfield_masks;

			BITMAPFILEHEADER header{ };
			header.bfType = bitmap_mark;
			header.bfSize = (DWORD)(sizeof(header) + dib.size());
			header.bfOffBits = (DWORD)(sizeof(header) + info.biSize + colors * sizeof(RGBQUAD));

			std::string bytes((const char*)&header, sizeof(header));
			bytes += dib;

			return bytes;
		};

		std::string ClipboardBytes(UINT format)
		{
			const HANDLE handle = GetClipboardData(format);
			const void* const locked = handle != nullptr ? GlobalLock(handle) : nullptr;

			if (locked == nullptr)
				return { };

			std::string bytes((const char*)locked, GlobalSize(handle));
			GlobalUnlock(handle);

			return bytes;
		};

		#pragma endregion
	};

	bool IsImageFile(std::string_view path)
	{
		std::string extension = Text::PathUtf8(Text::Utf8Path(path).extension());
		std::ranges::transform(extension, extension.begin(), [](unsigned char letter) { return (char)std::tolower(letter); });

		return std::ranges::find(image_extensions, std::string_view(extension)) != std::end(image_extensions);
	};

	float Scale(float width, float height, float spaceWidth, float spaceHeight)
	{
		return std::min(spaceWidth / width, spaceHeight / height);
	};

	#pragma region Encoding

	std::string Base64(std::string_view bytes)
	{
		std::string text;
		text.reserve((bytes.size() + byte_group - 1) / byte_group * base64_group);

		for (size_t index = 0; index < bytes.size(); index += byte_group)
		{
			const size_t left = bytes.size() - index;
			uint32_t group = (uint32_t)(uint8_t)bytes[index] << byte_bits * 2;

			if (left > 1)
				group |= (uint32_t)(uint8_t)bytes[index + 1] << byte_bits;

			if (left > 2)
				group |= (uint8_t)bytes[index + 2];

			text += base64_digits[group >> digit_bits * 3 & digit_mask];
			text += base64_digits[group >> digit_bits * 2 & digit_mask];
			text += left > 1 ? base64_digits[group >> digit_bits & digit_mask] : '=';
			text += left > 2 ? base64_digits[group & digit_mask] : '=';
		};

		return text;
	};

	std::string FromBase64(std::string_view text)
	{
		std::string bytes;
		bytes.reserve(text.size() / base64_group * byte_group);

		uint32_t group = 0;
		int bits = 0;

		for (const char digit : text)
		{
			const size_t value = base64_digits.find(digit);

			if (value == std::string_view::npos)
				continue;

			group = group << digit_bits | (uint32_t)value;
			bits += digit_bits;

			if (bits >= byte_bits)
			{
				bits -= byte_bits;
				bytes += (char)(group >> bits & byte_mask);
			};
		};

		return bytes;
	};

	std::string HashName(std::string_view text)
	{
		constexpr uint64_t offset = 14695981039346656037ull;
		constexpr uint64_t prime = 1099511628211ull;
		constexpr size_t digits = 16;
		constexpr int digit_width = 4;
		constexpr uint64_t last_digit = 15;

		uint64_t hash = offset;

		for (const char byte : text)
			hash = (hash ^ (uint8_t)byte) * prime;

		std::string name(digits, '0');

		for (size_t index = digits; index-- > 0; hash >>= digit_width)
			name[index] = "0123456789abcdef"[hash & last_digit];

		return name;
	};

	std::string_view MediaOf(std::string_view bytes)
	{
		constexpr std::string_view png_mark = "\x89PNG";
		constexpr std::string_view jpeg_mark = "\xFF\xD8\xFF";
		constexpr std::string_view riff_mark = "RIFF";
		constexpr std::string_view webp_mark = "WEBP";
		constexpr size_t webp_offset = 8;

		if (bytes.starts_with(png_mark))
			return PngMedia;

		if (bytes.starts_with(jpeg_mark))
			return JpegMedia;

		if (bytes.starts_with(gif_mark))
			return gif_media;

		if (bytes.starts_with(riff_mark) && bytes.substr(std::min(bytes.size(), webp_offset)).starts_with(webp_mark))
			return webp_media;

		return { };
	};

	std::string_view ExtensionOf(std::string_view media)
	{
		return media == JpegMedia ? ".jpg" : media == gif_media ? ".gif" : media == webp_media ? ".webp" : ".png";
	};

	std::string_view MediaOfExtension(std::string_view extension)
	{
		const std::string lower = Text::Lower(extension);

		if (lower == ".png")
			return PngMedia;

		if (lower == ".jpg" || lower == ".jpeg")
			return JpegMedia;

		if (lower == ".gif")
			return gif_media;

		if (lower == ".webp")
			return webp_media;

		if (lower == ".mp4")
			return mp4_media;

		if (lower == ".webm")
			return webm_media;

		return { };
	};

	#pragma endregion

	#pragma region Files

	bool ReadFile(const std::filesystem::path& file, std::string& bytes, std::string& error)
	{
		std::error_code code;
		const uintmax_t size = std::filesystem::file_size(file, code);

		if (code)
		{
			error = "Image not found: " + Text::PathUtf8(file.filename());
			return false;
		};

		// A GIF's frames stay compressed in memory while it plays, so its length never makes it unreadable.
		std::string mark(gif_mark.size(), '\0');

		{
			std::ifstream header(file, std::ios::binary);
			header.read(mark.data(), (std::streamsize)mark.size());
			mark.resize((size_t)header.gcount());
		}

		if (size > read_limit && mark != gif_mark)
		{
			error = "Image too large to read: " + Text::PathUtf8(file.filename());
			return false;
		};

		std::ifstream stream(file, std::ios::binary);
		bytes.assign(std::istreambuf_iterator<char>(stream), { });

		if (bytes.size() != size)
		{
			error = "Image could not be read: " + Text::PathUtf8(file.filename());
			return false;
		};

		return true;
	};

	bool Decode(const std::filesystem::path& file, int side, Pixels& pixels, std::string& error)
	{
		std::string bytes;

		if (!ReadFile(file, bytes, error))
			return false;

		const ComScope com;
		const ComPtr<IWICImagingFactory> factory = Factory();
		const ComPtr<IWICBitmapFrameDecode> frame = factory ? FirstFrame(*factory.Get(), bytes) : nullptr;

		if (frame && Convert(*factory.Get(), frame.Get(), side, pixels))
			return true;

		error = "Not an image: " + Text::PathUtf8(file.filename());

		return false;
	};

	bool DecodeBytes(const std::string& bytes, int side, Pixels& pixels, std::string& error)
	{
		return ImageDecoder().Decode(bytes, side, pixels, error);
	};

	struct ImageDecoder::State final
	{
		const ComScope com;
		const ComPtr<IWICImagingFactory> factory = Factory();
	};

	ImageDecoder::ImageDecoder() :
		m_state(std::make_unique<State>())
	{
	};

	ImageDecoder::~ImageDecoder() = default;

	bool ImageDecoder::Decode(const std::string& bytes, int side, Pixels& pixels, std::string& error) const
	{
		IWICImagingFactory* const factory = m_state->factory.Get();
		const ComPtr<IWICBitmapFrameDecode> frame = factory != nullptr ? FirstFrame(*factory, bytes) : nullptr;

		if (frame && Convert(*factory, frame.Get(), side, pixels))
			return true;

		error = "Not an image.";

		return false;
	};

	namespace
	{
		bool Measured(IWICBitmapDecoder& decoder, int& width, int& height, int* frames)
		{
			ComPtr<IWICBitmapFrameDecode> frame;

			UINT count = 1;
			UINT wide = 0;
			UINT high = 0;

			if (FAILED(decoder.GetFrame(0, &frame)) || FAILED(frame->GetSize(&wide, &high)))
				return false;

			if (SUCCEEDED(decoder.GetFrameCount(&count)) && count > 1)
				CanvasSize(decoder, wide, high);
			else
				count = 1;

			width = (int)wide;
			height = (int)high;

			if (frames != nullptr)
				*frames = (int)count;

			return true;
		};
	};

	bool MeasureBytes(const std::string& bytes, int& width, int& height, std::string& error, int* frames)
	{
		const ComScope com;
		const ComPtr<IWICImagingFactory> factory = Factory();
		const ComPtr<IWICBitmapDecoder> decoder = factory ? DecoderOf(*factory.Get(), bytes) : nullptr;

		if (!decoder || !Measured(*decoder.Get(), width, height, frames))
		{
			error = "Not an image.";
			return false;
		};

		return true;
	};

	bool Measure(const std::filesystem::path& file, int& width, int& height, std::string& error, int* frames)
	{
		std::error_code code;

		if (!std::filesystem::exists(file, code))
		{
			error = "Image not found: " + Text::PathUtf8(file.filename());
			return false;
		};

		const ComScope com;
		const ComPtr<IWICImagingFactory> factory = Factory();
		ComPtr<IWICBitmapDecoder> decoder;

		if (!factory ||
			FAILED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
			!Measured(*decoder.Get(), width, height, frames))
		{
			error = "Not an image: " + Text::PathUtf8(file.filename());
			return false;
		};

		return true;
	};

	#pragma region Animation

	struct Animation::State final
	{
		static constexpr UINT channels = 4;
		static constexpr UINT min_delay = 2;
		static constexpr UINT slow_delay = 10;
		static constexpr int centisecond = 10;
		static constexpr int keep_disposal = 1;
		static constexpr int background_disposal = 2;
		static constexpr int previous_disposal = 3;

		std::string bytes;
		ComPtr<IWICImagingFactory> factory;
		ComPtr<IWICBitmapDecoder> decoder;
		UINT frames = 0;
		UINT next = 0;
		int plays = 1;
		int played = 0;
		bool finished = false;
		bool first = true;

		int width = 0;
		int height = 0;
		int shownWidth = 0;
		int shownHeight = 0;
		std::vector<uint8_t> canvas;

		Region last;
		int lastDisposal = keep_disposal;
		std::vector<uint8_t> kept;

		bool Scaled() const
		{
			return shownWidth != width || shownHeight != height;
		};

		uint8_t* At(int x, int y)
		{
			return canvas.data() + ((size_t)y * width + x) * channels;
		};

		void Clear(const Region& region)
		{
			for (int y = region.y; y < region.y + region.height; ++y)
				std::fill_n(At(region.x, y), (size_t)region.width * channels, (uint8_t)0);
		};

		void Restore(const Region& region)
		{
			for (int y = 0; y < region.height; ++y)
				std::copy_n(kept.begin() + (size_t)y * region.width * channels, (size_t)region.width * channels, At(region.x, region.y + y));
		};

		void Keep(const Region& region)
		{
			kept.resize((size_t)region.width * region.height * channels);

			for (int y = 0; y < region.height; ++y)
				std::copy_n(At(region.x, region.y + y), (size_t)region.width * channels, kept.begin() + (size_t)y * region.width * channels);
		};

		void Draw(const Region& region, const Pixels& frame)
		{
			for (int y = 0; y < region.height; ++y)
			{
				const uint8_t* source = frame.rgba.data() + (size_t)y * frame.width * channels;
				uint8_t* target = At(region.x, region.y + y);

				for (int x = 0; x < region.width; ++x, source += channels, target += channels)
					if (source[3] != 0)
						std::copy_n(source, channels, target);
			};
		};

		bool Compose(Region& dirty, int& delay)
		{
			if (next >= frames)
			{
				next = 0;
				std::fill(canvas.begin(), canvas.end(), (uint8_t)0);
				lastDisposal = keep_disposal;
				dirty = { 0, 0, width, height };
			}
			else if (lastDisposal == background_disposal)
			{
				Clear(last);
				dirty = last;
			}
			else if (lastDisposal == previous_disposal)
			{
				Restore(last);
				dirty = last;
			};

			ComPtr<IWICBitmapFrameDecode> frame;
			ComPtr<IWICMetadataQueryReader> reader;
			Pixels pixels;

			if (FAILED(decoder->GetFrame(next, &frame)) ||
				!Convert(*factory.Get(), frame.Get(), INT_MAX, pixels))
				return false;

			UINT left = 0;
			UINT top = 0;
			UINT disposal = keep_disposal;
			UINT centiseconds = 0;

			if (SUCCEEDED(frame->GetMetadataQueryReader(&reader)))
			{
				Number(reader.Get(), L"/imgdesc/Left", left);
				Number(reader.Get(), L"/imgdesc/Top", top);
				Number(reader.Get(), L"/grctlext/Disposal", disposal);
				Number(reader.Get(), L"/grctlext/Delay", centiseconds);
			};

			Region region{ (int)left, (int)top, pixels.width, pixels.height };
			region.width = std::max(0, std::min(region.width, width - region.x));
			region.height = std::max(0, std::min(region.height, height - region.y));

			if (region.x >= width || region.y >= height)
				region.width = region.height = 0;

			if ((int)disposal == previous_disposal)
				Keep(region);

			Draw(region, pixels);

			last = region;
			lastDisposal = (int)disposal;
			dirty = Joined(dirty, region);
			delay = (int)(centiseconds < min_delay ? slow_delay : centiseconds) * centisecond;

			next++;

			if (next >= frames)
			{
				played++;
				finished = plays != 0 && played >= plays;
			};

			return true;
		};

		bool Shown(Pixels& patch, Region& dirty)
		{
			if (!Scaled())
			{
				patch.width = dirty.width;
				patch.height = dirty.height;
				patch.rgba.resize((size_t)dirty.width * dirty.height * channels);

				for (int y = 0; y < dirty.height; ++y)
					std::copy_n(At(dirty.x, dirty.y + y), (size_t)dirty.width * channels, patch.rgba.begin() + (size_t)y * dirty.width * channels);

				return true;
			};

			ComPtr<IWICBitmap> bitmap;
			ComPtr<IWICBitmapScaler> scaler;

			patch.width = shownWidth;
			patch.height = shownHeight;
			patch.rgba.resize((size_t)shownWidth * shownHeight * channels);
			dirty = { 0, 0, shownWidth, shownHeight };

			return SUCCEEDED(factory->CreateBitmapFromMemory((UINT)width, (UINT)height, GUID_WICPixelFormat32bppRGBA,
					(UINT)width * channels, (UINT)canvas.size(), canvas.data(), &bitmap))
				&& SUCCEEDED(factory->CreateBitmapScaler(&scaler))
				&& SUCCEEDED(scaler->Initialize(bitmap.Get(), (UINT)shownWidth, (UINT)shownHeight, WICBitmapInterpolationModeFant))
				&& SUCCEEDED(scaler->CopyPixels(nullptr, (UINT)shownWidth * channels, (UINT)patch.rgba.size(), patch.rgba.data()));
		};
	};

	Animation::Animation(std::unique_ptr<State> state) :
		m_state(std::move(state))
	{
	};

	Animation::~Animation()
	{
		const ComScope com;

		m_state.reset();
	};

	std::unique_ptr<Animation> Animation::Open(std::string bytes, int side)
	{
		// The decoder outlives this call and is used on other threads, so the multithreaded apartment has to outlive every thread's own scope.
		[[maybe_unused]] static const bool apartment_kept = []
		{
			CO_MTA_USAGE_COOKIE cookie{ };

			return SUCCEEDED(CoIncrementMTAUsage(&cookie));
		}();

		const ComScope com;

		std::unique_ptr<State> state = std::make_unique<State>();
		state->bytes = std::move(bytes);
		state->factory = Factory();

		UINT wide = 0;
		UINT high = 0;
		ComPtr<IWICBitmapFrameDecode> first;

		if (!state->factory)
			return nullptr;

		state->decoder = DecoderOf(*state->factory.Get(), state->bytes);

		if (!state->decoder ||
			FAILED(state->decoder->GetFrameCount(&state->frames)) ||
			state->frames == 0 ||
			FAILED(state->decoder->GetFrame(0, &first)) ||
			FAILED(first->GetSize(&wide, &high)) ||
			wide == 0 ||
			high == 0)
			return nullptr;

		if (state->frames > 1)
			CanvasSize(*state->decoder.Get(), wide, high);

		state->plays = Plays(*state->decoder.Get());
		state->width = state->shownWidth = (int)wide;
		state->height = state->shownHeight = (int)high;
		state->canvas.resize((size_t)wide * high * State::channels);

		const UINT longest = std::max(wide, high);

		if (longest > (UINT)side)
		{
			const double scale = (double)side / longest;
			state->shownWidth = std::max(1, (int)(wide * scale));
			state->shownHeight = std::max(1, (int)(high * scale));
		};

		state->finished = state->frames == 1;

		return std::unique_ptr<Animation>(new Animation(std::move(state)));
	};

	int Animation::Frames() const
	{
		return (int)m_state->frames;
	};

	bool Animation::Done() const
	{
		return m_state->finished;
	};

	bool Animation::Advance(Pixels& patch, Region& dirty, int& delay)
	{
		const ComScope com;

		if (m_state->finished && !m_state->first)
			return false;

		dirty = { };

		if (!m_state->Compose(dirty, delay))
		{
			m_state->finished = true;
			return false;
		};

		if (m_state->first)
		{
			dirty = { 0, 0, m_state->width, m_state->height };
			m_state->first = false;
		};

		return m_state->Shown(patch, dirty);
	};

	#pragma endregion

	bool Resize(const Pixels& source, int width, int height, Pixels& pixels)
	{
		constexpr UINT channels = 4;

		const ComScope com;
		const ComPtr<IWICImagingFactory> factory = Factory();
		ComPtr<IWICBitmap> bitmap;
		ComPtr<IWICBitmapScaler> scaler;
		ComPtr<IWICFormatConverter> converter;

		if (!factory
			|| FAILED(factory->CreateBitmapFromMemory((UINT)source.width, (UINT)source.height, GUID_WICPixelFormat32bppRGBA,
				(UINT)source.width * channels, (UINT)source.rgba.size(), (BYTE*)source.rgba.data(), &bitmap))
			|| FAILED(factory->CreateBitmapScaler(&scaler))
			|| FAILED(scaler->Initialize(bitmap.Get(), (UINT)width, (UINT)height, WICBitmapInterpolationModeFant))
			|| FAILED(factory->CreateFormatConverter(&converter))
			|| FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
			return false;

		pixels.width = width;
		pixels.height = height;
		pixels.rgba.resize((size_t)width * height * channels);

		return SUCCEEDED(converter->CopyPixels(nullptr, (UINT)width * channels, (UINT)pixels.rgba.size(), pixels.rgba.data()));
	};

	Pixels Enlarged(const Pixels& source, int factor)
	{
		constexpr size_t channels = 4;

		const size_t times = (size_t)std::max(1, factor);
		const size_t width = (size_t)source.width * times;
		const size_t height = (size_t)source.height * times;

		Pixels enlarged;
		enlarged.width = (int)width;
		enlarged.height = (int)height;
		enlarged.rgba.resize(width * height * channels);

		for (size_t y = 0; y < height; ++y)
			for (size_t x = 0; x < width; ++x)
				std::copy_n(
					source.rgba.begin() + ((y / times) * (size_t)source.width + x / times) * channels,
					channels,
					enlarged.rgba.begin() + (y * width + x) * channels);

		return enlarged;
	};

	std::string Encode(const Pixels& pixels, Format format)
	{
		const ComScope com;
		const ComPtr<IWICImagingFactory> factory = Factory();

		if (!factory)
			return { };

		return EncodeAs(*factory.Get(), pixels, format == Format::Png ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg);
	};

	#pragma endregion

	ClipboardImages ReadClipboard()
	{
		ClipboardImages images;

		if (!OpenClipboard(nullptr))
			return images;

		const UINT png = RegisterClipboardFormatW(L"PNG");

		if (IsClipboardFormatAvailable(png))
			images.bytes = ClipboardBytes(png);
		else if (IsClipboardFormatAvailable(CF_DIB))
			images.bytes = BitmapFile(ClipboardBytes(CF_DIB));
		else if (const HDROP files = (HDROP)GetClipboardData(CF_HDROP); files != nullptr)
		{
			const UINT count = DragQueryFileW(files, UINT_MAX, nullptr, 0);

			for (UINT index = 0; index < count; index++)
			{
				std::wstring path(DragQueryFileW(files, index, nullptr, 0), L'\0');
				DragQueryFileW(files, index, path.data(), (UINT)path.size() + 1);
				images.files.push_back(Text::PathUtf8(path));
			};
		};

		CloseClipboard();

		return images;
	};

	std::vector<std::string> Pick(void* owner)
	{
		const ComScope com(COINIT_APARTMENTTHREADED);

		std::wstring buffer(pick_buffer, L'\0');

		OPENFILENAMEW dialog{ };
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = (HWND)owner;
		dialog.lpstrFilter = pick_filter;
		dialog.lpstrFile = buffer.data();
		dialog.nMaxFile = pick_buffer;
		dialog.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

		if (!GetOpenFileNameW(&dialog))
			return { };

		// The folder then each name, or the whole path when one was picked.
		const std::filesystem::path first(buffer.c_str());
		size_t at = wcslen(buffer.c_str()) + 1;

		if (buffer[at] == L'\0')
			return { Text::PathUtf8(first) };

		std::vector<std::string> picked;

		for (; buffer[at] != L'\0'; at += wcslen(buffer.c_str() + at) + 1)
			picked.push_back(Text::PathUtf8(first / std::filesystem::path(buffer.c_str() + at)));

		return picked;
	};

	std::string_view ExtensionOfContent(std::string_view bytes)
	{
		constexpr std::string_view bitmap_mark = "BM";
		constexpr std::string_view mp4_mark = "ftyp";
		constexpr std::string_view webm_mark = "\x1A\x45\xDF\xA3";
		constexpr std::string_view m4a_brand = "M4A ";
		constexpr std::string_view m4b_brand = "M4B ";
		constexpr std::string_view riff_mark = "RIFF";
		constexpr std::string_view wave_mark = "WAVE";
		constexpr std::string_view id3_mark = "ID3";
		constexpr std::string_view flac_mark = "fLaC";
		constexpr std::string_view ogg_mark = "OggS";
		constexpr std::string_view asf_mark = "\x30\x26\xB2\x75";
		constexpr size_t mp4_offset = 4;
		constexpr size_t brand_offset = 8;
		constexpr size_t brand_length = 4;
		constexpr size_t frame_length = 2;
		constexpr uint8_t frame_sync = 0xFF;
		constexpr uint8_t mp3_mask = 0xE6;
		constexpr uint8_t mp3_sync = 0xE2;
		constexpr uint8_t aac_mask = 0xF6;
		constexpr uint8_t aac_sync = 0xF0;

		if (const std::string_view media = MediaOf(bytes); !media.empty())
			return ExtensionOf(media);

		if (bytes.starts_with(bitmap_mark))
			return ".bmp";

		if (bytes.starts_with(webm_mark))
			return ".webm";

		if (bytes.size() >= mp4_offset + mp4_mark.size() && bytes.substr(mp4_offset, mp4_mark.size()) == mp4_mark)
		{
			const std::string_view brand = bytes.size() >= brand_offset + brand_length ? bytes.substr(brand_offset, brand_length) : std::string_view();

			return brand == m4a_brand || brand == m4b_brand ? ".m4a" : ".mp4";
		};

		if (bytes.starts_with(riff_mark) && bytes.size() >= brand_offset + wave_mark.size() && bytes.substr(brand_offset, wave_mark.size()) == wave_mark)
			return ".wav";

		if (bytes.starts_with(id3_mark))
			return ".mp3";

		if (bytes.starts_with(flac_mark))
			return ".flac";

		if (bytes.starts_with(ogg_mark))
			return ".ogg";

		if (bytes.starts_with(asf_mark))
			return ".wmv";

		if (bytes.size() >= frame_length && (uint8_t)bytes[0] == frame_sync)
		{
			const uint8_t second = (uint8_t)bytes[1];

			if ((second & mp3_mask) == mp3_sync)
				return ".mp3";

			if ((second & aac_mask) == aac_sync)
				return ".aac";
		};

		return { };
	};

	void Open(const std::string& path)
	{
		constexpr size_t header_length = 16;

		if (!Text::IsLocalDrivePath(path))
			return;

		const std::filesystem::path source = Text::Utf8Path(path);
		std::string header(header_length, '\0');

		{
			std::ifstream stream(source, std::ios::binary);
			stream.read(header.data(), (std::streamsize)header.size());
			header.resize((size_t)stream.gcount());
		}

		const std::string_view extension = ExtensionOfContent(header);

		if (extension.empty())
			return;

		std::filesystem::path shown = source;
		const std::string lower = Text::Lower(Text::PathUtf8(source.extension()));

		if (lower != extension && !(lower == ".jpeg" && extension == ".jpg"))
		{
			std::error_code code;
			const std::filesystem::path folder = std::filesystem::temp_directory_path(code) / "Loom" / "Open";

			std::filesystem::create_directories(folder, code);

			shown = folder / (HashName(path) + std::string(extension));
			std::filesystem::copy_file(source, shown, std::filesystem::copy_options::overwrite_existing, code);

			if (code)
				return;
		};

		ShellExecuteW(nullptr, L"open", shown.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	};
};
