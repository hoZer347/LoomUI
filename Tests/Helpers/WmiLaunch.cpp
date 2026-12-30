#include "WmiLaunch.h"

#include <string_view>

#include <wbemidl.h>
#include <wrl/client.h>

namespace Loom::Testing
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

		// WMI refuses CREATE_NO_WINDOW, and SW_HIDE alone still lets a console program open a console.
		constexpr DWORD detached_flag = DETACHED_PROCESS;
		constexpr int hidden_window = SW_HIDE;
		constexpr const wchar_t* wmi_namespace = L"ROOT\\CIMV2";
		constexpr std::string_view script_head =
			"$startup = New-CimInstance -ClassName Win32_ProcessStartup -ClientOnly -Property @{ CreateFlags = [uint32]";
		constexpr std::string_view script_middle =
			" }; $made = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = '";
		constexpr std::string_view script_tail =
			"'; ProcessStartupInformation = $startup }; [Console]::Out.WriteLine($made.ProcessId); [Console]::Out.Flush(); ";

		struct ComScope final
		{
			ComScope() : m_result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) { };
			~ComScope() { if (SUCCEEDED(m_result)) CoUninitialize(); };

			ComScope(const ComScope&) = delete;
			ComScope& operator=(const ComScope&) = delete;

		private:
			HRESULT m_result;
		};

		struct Bstr final
		{
			explicit Bstr(const wchar_t* text) : value(SysAllocString(text)) { };
			~Bstr() { SysFreeString(value); };

			Bstr(const Bstr&) = delete;
			Bstr& operator=(const Bstr&) = delete;

			BSTR value;
		};

		struct Variant final
		{
			Variant() { VariantInit(&value); };
			~Variant() { VariantClear(&value); };

			Variant(const Variant&) = delete;
			Variant& operator=(const Variant&) = delete;

			VARIANT value;
		};

		bool PutProperty(IWbemClassObject* object, const wchar_t* name, Variant& variant)
		{
			return SUCCEEDED(object->Put(name, 0, &variant.value, 0));
		};
	}

	DWORD StartThroughWmi(const std::wstring& commandLine)
	{
		const ComScope com;
		ComPtr<IWbemLocator> locator;
		ComPtr<IWbemServices> services;
		ComPtr<IWbemClassObject> processClass;
		ComPtr<IWbemClassObject> startupClass;
		ComPtr<IWbemClassObject> signature;
		ComPtr<IWbemClassObject> input;
		ComPtr<IWbemClassObject> startup;
		ComPtr<IWbemClassObject> output;
		const Bstr wmiNamespace(wmi_namespace);
		const Bstr processClassName(L"Win32_Process");
		const Bstr startupClassName(L"Win32_ProcessStartup");
		const Bstr createName(L"Create");
		Variant command;
		Variant showWindow;
		Variant createFlags;
		Variant startupObject;
		Variant returned;
		Variant started;

		if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&locator)))
			|| FAILED(locator->ConnectServer(wmiNamespace.value, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &services))
			|| FAILED(CoSetProxyBlanket(services.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE))
			|| FAILED(services->GetObject(processClassName.value, 0, nullptr, &processClass, nullptr))
			|| FAILED(services->GetObject(startupClassName.value, 0, nullptr, &startupClass, nullptr))
			|| FAILED(processClass->GetMethod(createName.value, 0, &signature, nullptr))
			|| FAILED(signature->SpawnInstance(0, &input))
			|| FAILED(startupClass->SpawnInstance(0, &startup)))
			return 0;

		command.value.vt = VT_BSTR;
		command.value.bstrVal = SysAllocString(commandLine.c_str());
		showWindow.value.vt = VT_I4;
		showWindow.value.lVal = hidden_window;
		createFlags.value.vt = VT_I4;
		createFlags.value.lVal = static_cast<LONG>(detached_flag);
		startupObject.value.vt = VT_UNKNOWN;
		startupObject.value.punkVal = startup.Get();
		startupObject.value.punkVal->AddRef();

		if (!PutProperty(startup.Get(), L"ShowWindow", showWindow)
			|| !PutProperty(startup.Get(), L"CreateFlags", createFlags)
			|| !PutProperty(input.Get(), L"CommandLine", command)
			|| !PutProperty(input.Get(), L"ProcessStartupInformation", startupObject)
			|| FAILED(services->ExecMethod(processClassName.value, createName.value, 0, nullptr, input.Get(), &output, nullptr))
			|| FAILED(output->Get(L"ReturnValue", 0, &returned.value, nullptr, nullptr))
			|| returned.value.lVal != 0
			|| FAILED(output->Get(L"ProcessId", 0, &started.value, nullptr, nullptr)))
			return 0;

		return static_cast<DWORD>(started.value.lVal);
	};

	std::string WmiStartScript(const std::string& commandLine)
	{
		std::string quoted;

		for (const char letter : commandLine)
		{
			quoted += letter;

			if (letter == '\'')
				quoted += letter;
		}

		std::string script;

		script += script_head;
		script += std::to_string(detached_flag);
		script += script_middle;
		script += quoted;
		script += script_tail;

		return script;
	};
}
