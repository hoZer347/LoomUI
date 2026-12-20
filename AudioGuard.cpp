#include "AudioGuard.h"

#include "Text.h"

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>


namespace Loom
{
	namespace
	{
		#pragma region Constants

		using Microsoft::WRL::ComPtr;

		constexpr GUID mute_context = { 0x5c1a3e0b, 0x8d47, 0x4f2e, { 0x9a, 0x6b, 0xc0, 0xde, 0x0a, 0x0d, 0x10, 0xa1 } };
		constexpr DWORD poll_ms = 500;
		constexpr size_t path_capacity = 32768;
		constexpr const wchar_t* local_app_data = L"LOCALAPPDATA";
		constexpr const wchar_t* ledger_folder = L"Corrin Code";
		constexpr const wchar_t* ledger_name = L"audio-mutes.json";
		constexpr const wchar_t* ledger_mutex = L"Local\\CorrinCodeAudioMutesLedger";
		constexpr DWORD ledger_wait_ms = 5000;
		constexpr const char* exe_key = "exe";
		constexpr const char* pid_key = "pid";
		constexpr const char* session_key = "session";
		constexpr int json_indent = 1;

		#pragma endregion

		#pragma region Helpers

		struct ComScope final
		{
			ComScope() : m_result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) { };
			~ComScope() { if (SUCCEEDED(m_result)) CoUninitialize(); };

			ComScope(const ComScope&) = delete;
			ComScope& operator=(const ComScope&) = delete;

		private:
			const HRESULT m_result;
		};

		struct HandleCloser final
		{
			void operator()(HANDLE handle) const { if (handle != nullptr) CloseHandle(handle); };
		};

		std::wstring ImagePath(DWORD pid)
		{
			const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);

			if (process == nullptr)
				return { };

			std::wstring path(path_capacity, L'\0');
			DWORD size = (DWORD)path.size();
			const bool read = QueryFullProcessImageNameW(process, 0, path.data(), &size) != FALSE;

			CloseHandle(process);
			path.resize(read ? size : 0);

			return path;
		};

		bool SamePath(const std::wstring& left, const std::wstring& right)
		{
			return left.size() == right.size()
				&& std::equal(left.begin(), left.end(), right.begin(), [](wchar_t a, wchar_t b) { return std::towlower(a) == std::towlower(b); });
		};

		bool RunningAs(DWORD pid, const std::wstring& exe)
		{
			const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);

			if (process == nullptr)
				return false;

			const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;

			CloseHandle(process);

			return running && SamePath(ImagePath(pid), exe);
		};

		bool InJob(DWORD pid, HANDLE job)
		{
			const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);

			if (process == nullptr)
				return false;

			BOOL inside = FALSE;
			const bool member = IsProcessInJob(process, job, &inside) && inside;

			CloseHandle(process);

			return member;
		};

		std::wstring TakeString(LPWSTR text)
		{
			const std::wstring copy = text != nullptr ? text : L"";

			CoTaskMemFree(text);

			return copy;
		};

		#pragma endregion

		#pragma region Ledger

		struct Entry
		{
			std::wstring exe;
			DWORD pid;
			std::wstring session;
		};

		std::filesystem::path LedgerPath()
		{
			std::wstring base(path_capacity, L'\0');
			const DWORD length = GetEnvironmentVariableW(local_app_data, base.data(), (DWORD)base.size());

			if (length == 0 || length >= base.size())
				return { };

			base.resize(length);

			return std::filesystem::path(base) / ledger_folder / ledger_name;
		};

		std::vector<Entry> ReadLedger(const std::filesystem::path& path)
		{
			std::vector<Entry> entries;
			std::ifstream stream(path, std::ios::binary);

			if (!stream)
				return entries;

			const nlohmann::json document = nlohmann::json::parse(stream, nullptr, false);

			if (!document.is_array())
				return entries;

			for (const nlohmann::json& item : document)
				if (item.is_object()
					&& item.value(exe_key, std::string()).size() > 0
					&& item.value(pid_key, 0ull) > 0)
					entries.push_back({
						Text::Wide(item.value(exe_key, std::string())),
						(DWORD)item.value(pid_key, 0ull),
						Text::Wide(item.value(session_key, std::string())) });

			return entries;
		};

		void WriteLedger(const std::filesystem::path& path, const std::vector<Entry>& entries)
		{
			std::error_code code;

			if (entries.empty())
			{
				std::filesystem::remove(path, code);
				return;
			}

			nlohmann::json document = nlohmann::json::array();

			for (const Entry& entry : entries)
				document.push_back({
					{ exe_key, Text::Narrow(entry.exe) },
					{ pid_key, entry.pid },
					{ session_key, Text::Narrow(entry.session) } });

			std::filesystem::create_directories(path.parent_path(), code);

			const std::filesystem::path temporary = path.wstring() + L".tmp";
			{
				std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
				stream << document.dump(json_indent);
			}

			std::filesystem::rename(temporary, path, code);
		};

		template<typename Change>
		void UpdateLedger(Change change)
		{
			const std::filesystem::path path = LedgerPath();

			if (path.empty())
				return;

			const std::unique_ptr<void, HandleCloser> lock(CreateMutexW(nullptr, FALSE, ledger_mutex));

			if (lock == nullptr || WaitForSingleObject(lock.get(), ledger_wait_ms) == WAIT_TIMEOUT)
				return;

			std::vector<Entry> entries = ReadLedger(path);

			change(entries);
			WriteLedger(path, entries);
			ReleaseMutex(lock.get());
		};

		#pragma endregion

		#pragma region Sessions

		class Wake final : public IAudioSessionNotification, public IAudioSessionEvents
		{
		public:
			explicit Wake(HANDLE event) : m_event(event) { };

			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** result) override
			{
				if (id == __uuidof(IAudioSessionEvents))
					*result = static_cast<IAudioSessionEvents*>(this);
				else if (id == __uuidof(IUnknown) || id == __uuidof(IAudioSessionNotification))
					*result = static_cast<IAudioSessionNotification*>(this);
				else
				{
					*result = nullptr;
					return E_NOINTERFACE;
				}

				AddRef();

				return S_OK;
			};

			ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&m_count); };

			ULONG STDMETHODCALLTYPE Release() override
			{
				const ULONG left = (ULONG)InterlockedDecrement(&m_count);

				if (left == 0)
					delete this;

				return left;
			};

			HRESULT STDMETHODCALLTYPE OnSessionCreated(IAudioSessionControl*) override
			{
				SetEvent(m_event);
				return S_OK;
			};

			HRESULT STDMETHODCALLTYPE OnStateChanged(AudioSessionState state) override
			{
				if (state == AudioSessionStateExpired)
					SetEvent(m_event);

				return S_OK;
			};

			HRESULT STDMETHODCALLTYPE OnSessionDisconnected(AudioSessionDisconnectReason) override
			{
				SetEvent(m_event);
				return S_OK;
			};

			HRESULT STDMETHODCALLTYPE OnDisplayNameChanged(LPCWSTR, LPCGUID) override { return S_OK; };
			HRESULT STDMETHODCALLTYPE OnIconPathChanged(LPCWSTR, LPCGUID) override { return S_OK; };
			HRESULT STDMETHODCALLTYPE OnSimpleVolumeChanged(float, BOOL, LPCGUID) override { return S_OK; };
			HRESULT STDMETHODCALLTYPE OnChannelVolumeChanged(DWORD, float[], DWORD, LPCGUID) override { return S_OK; };
			HRESULT STDMETHODCALLTYPE OnGroupingParamChanged(LPCGUID, LPCGUID) override { return S_OK; };

		private:
			~Wake() = default;

			HANDLE m_event;
			volatile LONG m_count = 1;
		};

		struct Session
		{
			ComPtr<IAudioSessionControl2> control;
			DWORD pid;
			std::wstring id;
		};

		ComPtr<IMMDeviceEnumerator> Enumerator()
		{
			ComPtr<IMMDeviceEnumerator> enumerator;

			CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));

			return enumerator;
		};

		std::unordered_map<std::wstring, ComPtr<IAudioSessionManager2>> Managers(
			IMMDeviceEnumerator* enumerator,
			std::unordered_map<std::wstring, ComPtr<IAudioSessionManager2>>& known,
			IAudioSessionNotification* wake)
		{
			std::unordered_map<std::wstring, ComPtr<IAudioSessionManager2>> current;
			ComPtr<IMMDeviceCollection> devices;
			UINT count = 0;

			if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices)) || FAILED(devices->GetCount(&count)))
				return current;

			for (UINT index = 0; index < count; ++index)
			{
				ComPtr<IMMDevice> device;
				LPWSTR raw = nullptr;

				if (FAILED(devices->Item(index, &device)) || FAILED(device->GetId(&raw)))
					continue;

				const std::wstring id = TakeString(raw);
				const auto found = known.find(id);

				if (found != known.end())
				{
					current.emplace(id, found->second);
					continue;
				}

				ComPtr<IAudioSessionManager2> manager;

				if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)manager.GetAddressOf())))
					continue;

				if (wake != nullptr)
					manager->RegisterSessionNotification(wake);

				current.emplace(id, manager);
			}

			if (wake != nullptr)
				for (const auto& [id, manager] : known)
					if (!current.contains(id))
						manager->UnregisterSessionNotification(wake);

			return current;
		};

		std::vector<Session> SessionsOf(IAudioSessionManager2* manager)
		{
			std::vector<Session> sessions;
			ComPtr<IAudioSessionEnumerator> list;
			int count = 0;

			if (FAILED(manager->GetSessionEnumerator(&list)) || FAILED(list->GetCount(&count)))
				return sessions;

			for (int index = 0; index < count; ++index)
			{
				ComPtr<IAudioSessionControl> control;
				ComPtr<IAudioSessionControl2> detail;
				DWORD pid = 0;
				LPWSTR raw = nullptr;

				if (FAILED(list->GetSession(index, &control))
					|| FAILED(control.As(&detail))
					|| detail->IsSystemSoundsSession() == S_OK
					|| FAILED(detail->GetProcessId(&pid))
					|| pid == 0
					|| FAILED(detail->GetSessionInstanceIdentifier(&raw)))
					continue;

				sessions.push_back({ detail, pid, TakeString(raw) });
			}

			return sessions;
		};

		bool IsMuted(IAudioSessionControl2* control)
		{
			ComPtr<ISimpleAudioVolume> volume;
			BOOL muted = FALSE;

			return SUCCEEDED(control->QueryInterface(IID_PPV_ARGS(&volume)))
				&& SUCCEEDED(volume->GetMute(&muted))
				&& muted;
		};

		bool Expired(IAudioSessionControl2* control)
		{
			AudioSessionState state = AudioSessionStateInactive;

			return SUCCEEDED(control->GetState(&state)) && state == AudioSessionStateExpired;
		};

		struct Tracked
		{
			DWORD pid;
			std::wstring id;
			ComPtr<IAudioSessionControl2> control;
			ComPtr<ISimpleAudioVolume> volume;
			std::unique_ptr<void, HandleCloser> process;
			std::wstring exe;
			bool flipped;
		};

		bool LedgerHolds(DWORD pid)
		{
			const std::filesystem::path path = LedgerPath();

			if (path.empty())
				return false;

			const std::vector<Entry> entries = ReadLedger(path);

			return std::any_of(entries.begin(), entries.end(), [pid](const Entry& entry)
			{
				return entry.pid == pid && RunningAs(entry.pid, entry.exe);
			});
		};

		#pragma endregion
	};


	Process::AudioGuard::AudioGuard(void* job, std::function<bool(unsigned long process)> exempt)
		: m_job(job)
		, m_exempt(std::move(exempt))
		, m_stop(CreateEventW(nullptr, TRUE, FALSE, nullptr))
		, m_worker(&AudioGuard::Run, this)
	{
	};

	Process::AudioGuard::~AudioGuard()
	{
		SetEvent((HANDLE)m_stop);
		m_worker.join();
		CloseHandle((HANDLE)m_stop);
	};

	std::optional<bool> Process::AudioGuard::Muted(unsigned long pid)
	{
		const ComScope com;
		const ComPtr<IMMDeviceEnumerator> enumerator = Enumerator();

		if (enumerator == nullptr)
			return std::nullopt;

		std::unordered_map<std::wstring, ComPtr<IAudioSessionManager2>> none;
		std::optional<bool> result;

		for (const auto& [id, manager] : Managers(enumerator.Get(), none, nullptr))
			for (const Session& session : SessionsOf(manager.Get()))
				if (session.pid == pid)
					result = result.value_or(true) && IsMuted(session.control.Get());

		return result;
	};

	void Process::AudioGuard::Run()
	{
		const ComScope com;
		const ComPtr<IMMDeviceEnumerator> enumerator = Enumerator();
		const std::unique_ptr<void, HandleCloser> wakeEvent(CreateEventW(nullptr, FALSE, FALSE, nullptr));

		if (enumerator == nullptr || wakeEvent == nullptr)
			return;

		ComPtr<IAudioSessionNotification> wake;
		wake.Attach(new Wake(wakeEvent.get()));

		ComPtr<IAudioSessionEvents> expiry;
		wake.As(&expiry);

		std::unordered_map<std::wstring, ComPtr<IAudioSessionManager2>> managers;
		std::vector<Tracked> tracked;
		std::unordered_set<std::wstring> pending;
		std::unordered_set<std::wstring> outsiders;
		std::vector<std::wstring> released;
		bool first = true;

		const auto unmute = [&expiry](Tracked& item)
		{
			item.control->UnregisterAudioSessionNotification(expiry.Get());
			item.volume->SetMute(FALSE, &mute_context);
		};

		const auto forget = [](const std::wstring& id)
		{
			UpdateLedger([&id](std::vector<Entry>& entries)
			{
				std::erase_if(entries, [&id](const Entry& entry) { return entry.session == id; });
			});
		};

		UpdateLedger([&pending](std::vector<Entry>& entries)
		{
			for (const Entry& entry : entries)
				if (!RunningAs(entry.pid, entry.exe))
					pending.insert(entry.exe);
		});

		const auto sweep = [&pending](
			const Session& session,
			const std::unordered_set<DWORD>& ours,
			const bool arrived,
			std::unordered_set<std::wstring>& settled)
		{
			if (pending.empty() || ours.contains(session.pid))
				return;

			const std::wstring exe = ImagePath(session.pid);
			const auto match = std::find_if(pending.begin(), pending.end(), [&exe](const std::wstring& item) { return SamePath(item, exe); });

			if (match == pending.end())
				return;

			if (!IsMuted(session.control.Get()))
			{
				if (arrived)
					settled.insert(*match);

				return;
			}

			ComPtr<ISimpleAudioVolume> volume;

			if (LedgerHolds(session.pid) || FAILED(session.control.As(&volume)))
				return;

			volume->SetMute(FALSE, &mute_context);
			settled.insert(*match);
		};

		const auto release = [&tracked, &released](const Session& session)
		{
			const std::wstring exe = ImagePath(session.pid);

			if (exe.empty() || !IsMuted(session.control.Get()))
				return;

			const bool held = std::any_of(tracked.begin(), tracked.end(), [&exe](const Tracked& item)
				{
					return item.flipped && SamePath(item.exe, exe);
				})
				|| std::any_of(released.begin(), released.end(), [&exe](const std::wstring& path)
				{
					return SamePath(path, exe);
				});

			ComPtr<ISimpleAudioVolume> volume;

			if (!held || LedgerHolds(session.pid) || FAILED(session.control.As(&volume)))
				return;

			volume->SetMute(FALSE, &mute_context);
		};

		const HANDLE waits[] = { (HANDLE)m_stop, wakeEvent.get() };

		do
		{
			managers = Managers(enumerator.Get(), managers, wake.Get());

			std::unordered_set<std::wstring> seen;
			std::unordered_set<DWORD> ours;
			std::vector<Session> fresh;
			std::unordered_set<std::wstring> settled;

			for (const Tracked& item : tracked)
				ours.insert(item.pid);

			for (const auto& [deviceId, manager] : managers)
				for (const Session& session : SessionsOf(manager.Get()))
				{
					if (Expired(session.control.Get()))
						continue;

					seen.insert(session.id);

					const auto known = std::find_if(tracked.begin(), tracked.end(), [&session](const Tracked& item) { return item.id == session.id; });

					if (known != tracked.end())
					{
						if (!IsMuted(session.control.Get()))
							known->volume->SetMute(TRUE, &mute_context);

						continue;
					}

					if (!InJob(session.pid, (HANDLE)m_job) || (m_exempt && m_exempt(session.pid)))
					{
						const bool arrived = outsiders.insert(session.id).second;

						sweep(session, ours, arrived && !first, settled);

						if (arrived)
							fresh.push_back(session);

						continue;
					}

					ComPtr<ISimpleAudioVolume> volume;
					const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, session.pid);

					if (process == nullptr || FAILED(session.control.As(&volume)))
					{
						if (process != nullptr)
							CloseHandle(process);

						continue;
					}

					const Entry entry{ ImagePath(session.pid), session.pid, session.id };
					const bool flipped = !IsMuted(session.control.Get());

					UpdateLedger([&entry](std::vector<Entry>& entries) { entries.push_back(entry); });
					volume->SetMute(TRUE, &mute_context);
					session.control->RegisterAudioSessionNotification(expiry.Get());
					tracked.push_back({ session.pid, session.id, session.control, volume, std::unique_ptr<void, HandleCloser>(process), entry.exe, flipped });
					ours.insert(session.pid);
				}

			if (!first)
				for (const Session& session : fresh)
					release(session);

			for (const std::wstring& exe : settled)
			{
				pending.erase(exe);
				UpdateLedger([&exe](std::vector<Entry>& entries)
				{
					std::erase_if(entries, [&exe](const Entry& entry) { return SamePath(entry.exe, exe) && !RunningAs(entry.pid, entry.exe); });
				});
			}

			std::erase_if(outsiders, [&seen](const std::wstring& id) { return !seen.contains(id); });
			first = false;

			const auto gone = std::stable_partition(tracked.begin(), tracked.end(), [&seen](const Tracked& item)
			{
				return seen.contains(item.id);
			});

			const auto exited = std::stable_partition(tracked.begin(), gone, [](const Tracked& item)
			{
				return WaitForSingleObject(item.process.get(), 0) == WAIT_TIMEOUT;
			});

			released.clear();

			for (auto item = exited; item != tracked.end(); ++item)
			{
				if (item->flipped)
					released.push_back(item->exe);

				unmute(*item);
				forget(item->id);
			}

			tracked.erase(exited, tracked.end());
		}
		while (WaitForMultipleObjects((DWORD)std::size(waits), waits, FALSE, poll_ms) != WAIT_OBJECT_0);

		for (Tracked& item : tracked)
		{
			unmute(item);
			forget(item.id);
		}

		for (const auto& [id, manager] : managers)
			manager->UnregisterSessionNotification(wake.Get());
	};
};
