#include "shellidlist.hpp"

#include <ShlObj.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

using Microsoft::WRL::ComPtr;

namespace {

// The bind context object of simple parsing: the find data of the path's last element
class FindDataBindData final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IFileSystemBindData>
{
public:
	explicit FindDataBindData(const WIN32_FIND_DATAW& findData) noexcept : _findData{ findData } {}

	HRESULT STDMETHODCALLTYPE SetFindData(const WIN32_FIND_DATAW* findData) override
	{
		if (!findData)
			return E_POINTER;

		_findData = *findData;
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE GetFindData(WIN32_FIND_DATAW* findData) override
	{
		if (!findData)
			return E_POINTER;

		*findData = _findData;
		return S_OK;
	}

private:
	WIN32_FIND_DATAW _findData;
};

} // namespace

PIDLIST_ABSOLUTE simpleParsedIdList(const wchar_t* const path) noexcept
{
	WIN32_FIND_DATAW findData{};
	const HANDLE find = ::FindFirstFileW(path, &findData);
	if (find == INVALID_HANDLE_VALUE)
		return nullptr;
	::FindClose(find);

	ComPtr<IBindCtx> bindContext;
	if (FAILED(::CreateBindCtx(0, &bindContext)))
		return nullptr;

	const ComPtr<FindDataBindData> bindData = Microsoft::WRL::Make<FindDataBindData>(findData);
	if (!bindData || FAILED(bindContext->RegisterObjectParam(const_cast<LPOLESTR>(STR_FILE_SYS_BIND_DATA), bindData.Get())))
		return nullptr;

	PIDLIST_ABSOLUTE idList = nullptr;
	if (FAILED(::SHParseDisplayName(path, bindContext.Get(), &idList, 0, nullptr)))
		return nullptr;

	return idList;
}

HRESULT shellItemForPath(const wchar_t* const path, IShellItem** const item) noexcept
{
	const HRESULT parsed = ::SHCreateItemFromParsingName(path, nullptr, IID_PPV_ARGS(item));
	if (SUCCEEDED(parsed))
		return parsed;

	const PIDLIST_ABSOLUTE idList = simpleParsedIdList(path);
	if (!idList)
		return parsed;

	const HRESULT created = ::SHCreateItemFromIDList(idList, IID_PPV_ARGS(item));
	::ILFree(idList);
	return created;
}
