#include "primaryinstancechannel.hpp"

#ifdef _WIN32
#include "../assert/advanced_assert.h"

#include <Lmcons.h> // UNLEN

#include <algorithm>
#include <thread>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")

namespace {

// Marks this channel's WM_COPYDATA: a message from any other sender is refused
constexpr ULONG_PTR CopyDataTag = 0x50494348; // "PICH"
// Posted to the window to deliver what WM_COPYDATA copied
constexpr UINT DeliverMessage = WM_APP + 1;
constexpr auto WindowPollInterval = std::chrono::milliseconds{ 50 };
constexpr auto MinimumAnswerTime = std::chrono::milliseconds{ 1000 }; // for a window found as the deadline runs out

std::wstring channelName(std::wstring_view appKey)
{
	wchar_t userName[UNLEN + 1];
	DWORD size = UNLEN + 1;
	std::wstring name{ appKey };
	if (GetUserNameW(userName, &size))
		name.append(L"-").append(userName);
	return name;
}

std::wstring mutexName(const std::wstring& channelName)
{
	return L"Local\\" + channelName; // the session's namespace
}

} // namespace

PrimaryInstanceChannel::PrimaryInstanceChannel(std::wstring_view appKey) :
	_name{ channelName(appKey) }
{
	HANDLE mutex = CreateMutexW(nullptr, FALSE, mutexName(_name).c_str());
	// A secondary closes its handle at once: the name must vanish with the primary, or a later launch takes it for one
	if (mutex && GetLastError() == ERROR_ALREADY_EXISTS)
	{
		CloseHandle(mutex);
		mutex = nullptr;
	}
	_mutex = mutex;
}

PrimaryInstanceChannel::~PrimaryInstanceChannel()
{
	if (_window)
		DestroyWindow(_window);
	if (_mutex)
		CloseHandle(_mutex);
}

bool PrimaryInstanceChannel::sendToPrimary(std::span<const std::byte> message, std::chrono::milliseconds timeout) const
{
	assert_and_return_r(!isPrimary(), false);

	const auto deadline = std::chrono::steady_clock::now() + timeout;
	for (;;)
	{
		// The primary creates its window after the mutex, once it is ready to receive
		if (const HWND window = FindWindowExW(HWND_MESSAGE, nullptr, _name.c_str(), _name.c_str()))
		{
			DWORD primaryProcess = 0;
			GetWindowThreadProcessId(window, &primaryProcess);
			// The launching process holds the foreground right; the primary needs it to raise a window
			AllowSetForegroundWindow(primaryProcess);

			COPYDATASTRUCT data{ .dwData = CopyDataTag, .cbData = static_cast<DWORD>(message.size()),
				.lpData = const_cast<std::byte*>(message.data()) };
			const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
			DWORD_PTR accepted = FALSE;
			return SendMessageTimeoutW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG,
				static_cast<UINT>(std::max(remaining, MinimumAnswerTime).count()), &accepted) != 0 && accepted == TRUE;
		}

		// The primary is gone: no window will appear
		const HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, mutexName(_name).c_str());
		if (!mutex)
			return false;
		CloseHandle(mutex);

		if (std::chrono::steady_clock::now() >= deadline)
			return false;
		std::this_thread::sleep_for(WindowPollInterval);
	}
}

void PrimaryInstanceChannel::receiveMessages(std::function<void(std::vector<std::byte>)> onMessage)
{
	assert_and_return_r(isPrimary() && !_window, );
	_onMessage = std::move(onMessage);

	// The class belongs to the module this code is linked into, which may be a DLL
	HMODULE module = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(&windowProcedure), &module);
	const WNDCLASSEXW windowClass{ .cbSize = sizeof(WNDCLASSEXW), .lpfnWndProc = &windowProcedure, .hInstance = module, .lpszClassName = _name.c_str() };
	// A channel constructed earlier in this process with the same key registered the class already
	assert_and_return_r(RegisterClassExW(&windowClass) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS, );

	_window = CreateWindowExW(0, _name.c_str(), _name.c_str(), 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, module, nullptr);
	assert_and_return_r(_window, );
	SetWindowLongPtrW(_window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
}

LRESULT CALLBACK PrimaryInstanceChannel::windowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
	auto* channel = reinterpret_cast<PrimaryInstanceChannel*>(GetWindowLongPtrW(window, GWLP_USERDATA)); // null until receiveMessages() sets it
	if (channel && message == WM_COPYDATA)
	{
		const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
		if (data->dwData != CopyDataTag)
			return FALSE;

		// The data lives only for this call; the sender stays blocked until it returns
		const auto* bytes = static_cast<const std::byte*>(data->lpData);
		channel->_received.emplace_back(bytes, bytes + data->cbData);
		PostMessageW(window, DeliverMessage, 0, 0);
		return TRUE;
	}
	if (channel && message == DeliverMessage)
	{
		channel->deliverReceivedMessages();
		return 0;
	}
	return DefWindowProcW(window, message, wParam, lParam);
}

void PrimaryInstanceChannel::deliverReceivedMessages()
{
	// A nested loop inside onMessage may deliver the later messages before this call returns
	while (!_received.empty())
	{
		std::vector<std::byte> message = std::move(_received.front());
		_received.pop_front();
		_onMessage(std::move(message));
	}
}
#endif
