#include "shellextension.hpp"

#include <Shlwapi.h>

#include <iterator>
#include <string>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shlwapi.lib")

std::optional<CLSID> inProcessShellExtension(const wchar_t* const extension, REFIID interfaceId)
{
	wchar_t interfaceIdString[39]; // A GUID in braces
	if (::StringFromGUID2(interfaceId, interfaceIdString, static_cast<int>(std::size(interfaceIdString))) == 0)
		return {};

	wchar_t handlerId[39];
	DWORD handlerIdSize = static_cast<DWORD>(std::size(handlerId));
	if (FAILED(::AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_SHELLEXTENSION, extension, interfaceIdString, handlerId, &handlerIdSize)))
		return {};

	CLSID handler{};
	if (FAILED(::CLSIDFromString(handlerId, &handler)))
		return {};

	// HKEY_CLASSES_ROOT is the view of this process's bitness: a handler registered only for the other one is absent there
	const std::wstring serverKey = L"CLSID\\" + std::wstring{ handlerId } + L"\\InprocServer32";
	if (::RegGetValueW(HKEY_CLASSES_ROOT, serverKey.c_str(), nullptr, RRF_RT_ANY, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
		return {};

	return handler;
}
