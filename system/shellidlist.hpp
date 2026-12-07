#pragma once

#ifdef _WIN32
#include <Windows.h>
#include <ShTypes.h>

struct IShellItem;

// The ID list of an existing file or folder, built by simple parsing from its find data. Null on failure; free with ILFree.
// Succeeds for a file in a folder whose namespace extension rejects its file names (C:\Windows\Fonts), where SHParseDisplayName and ILCreateFromPathW fail.
// A fallback after the caller's own parse: SHParseDisplayName and ILCreateFromPathW already differ under the user profile (a known folder's alias vs the full path).
// Adds no second network timeout: once a parse of an unreachable server's path fails, Windows fails that server's paths at once.
[[nodiscard]] PIDLIST_ABSOLUTE simpleParsedIdList(const wchar_t* path) noexcept;

// The shell item of an existing file or folder: SHCreateItemFromParsingName, then simpleParsedIdList when that fails. Requires COM.
[[nodiscard]] HRESULT shellItemForPath(const wchar_t* path, IShellItem** item) noexcept;
#endif
