#include <cstdlib>
#include <cstring>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>


namespace
{
	using Microsoft::WRL::ComPtr;

	constexpr DWORD default_duration_ms = 2000;
	constexpr REFERENCE_TIME buffer_duration = 10000000;
	constexpr DWORD feed_step_ms = 10;
	constexpr int usage_error = 2;
	constexpr int audio_error = 3;
	constexpr int success = 0;

	bool Play(DWORD duration)
	{
		ComPtr<IMMDeviceEnumerator> enumerator;
		ComPtr<IMMDevice> device;
		ComPtr<IAudioClient> client;
		ComPtr<IAudioRenderClient> render;
		WAVEFORMATEX* format = nullptr;
		UINT32 frames = 0;

		if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))
			|| FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))
			|| FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)client.GetAddressOf()))
			|| FAILED(client->GetMixFormat(&format)))
			return false;

		const bool started = SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, buffer_duration, 0, format, nullptr))
			&& SUCCEEDED(client->GetBufferSize(&frames))
			&& SUCCEEDED(client->GetService(IID_PPV_ARGS(&render)));
		const UINT32 frame_size = format->nBlockAlign;

		CoTaskMemFree(format);

		if (!started || FAILED(client->Start()))
			return false;

		const ULONGLONG end = GetTickCount64() + duration;

		while (GetTickCount64() < end)
		{
			UINT32 padding = 0;
			BYTE* data = nullptr;

			if (FAILED(client->GetCurrentPadding(&padding)))
				return false;

			const UINT32 room = frames - padding;

			if (room > 0 && SUCCEEDED(render->GetBuffer(room, &data)))
			{
				std::memset(data, 0, (size_t)room * frame_size);
				render->ReleaseBuffer(room, AUDCLNT_BUFFERFLAGS_SILENT);
			}

			Sleep(feed_step_ms);
		}

		client->Stop();

		return true;
	};
};

int wmain(int count, wchar_t** arguments)
{
	DWORD duration = default_duration_ms;

	if (count > 2)
		return usage_error;

	if (count == 2)
	{
		wchar_t* end = nullptr;
		duration = (DWORD)wcstoul(arguments[1], &end, 10);

		if (end == arguments[1] || *end != L'\0')
			return usage_error;
	}

	if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
		return audio_error;

	const bool played = Play(duration);

	CoUninitialize();

	return played ? success : audio_error;
}
