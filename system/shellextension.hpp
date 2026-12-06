#pragma once

#ifdef _WIN32
#include <Windows.h>

#include <optional>

// The handler a file extension (".pdf") resolves to for a shell extension interface, such as IPreviewHandler.
// Empty when none is registered, or when it has no in-process server for this process's bitness.
[[nodiscard]] std::optional<CLSID> inProcessShellExtension(const wchar_t* extension, REFIID interfaceId);
#endif
