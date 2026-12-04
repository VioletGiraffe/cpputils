#pragma once

#ifdef _WIN32
#include <Windows.h>

#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Single-instance support: elects one primary instance of an application per user and session, and carries messages
// to it from the instances started after it.
// The first process to construct a channel with a given key is the primary, for as long as that channel lives.
// A named mutex decides the primary; a message-only window receives the messages as WM_COPYDATA.
class PrimaryInstanceChannel
{
public:
	// `appKey` names the application. The user name is appended to it; the mutex lives in the session's namespace.
	explicit PrimaryInstanceChannel(std::wstring_view appKey);
	~PrimaryInstanceChannel();

	PrimaryInstanceChannel(const PrimaryInstanceChannel&) = delete;
	PrimaryInstanceChannel& operator=(const PrimaryInstanceChannel&) = delete;

	[[nodiscard]] bool isPrimary() const noexcept { return _mutex != nullptr; }

	// Secondary only. Waits up to `timeout` for the primary to start receiving, then hands it `message`; stops waiting once
	// the primary has exited.
	// true: the primary holds the message and may take the foreground.
	// false: no primary received it in time, it is hung, or privilege isolation blocks the message (an elevated primary).
	// The channel stays a secondary: a new channel stands for election again, in case the primary has exited.
	[[nodiscard]] bool sendToPrimary(std::span<const std::byte> message, std::chrono::milliseconds timeout) const;

	// Primary only, once. Requires a Win32 message loop on the calling thread for as long as this channel lives,
	// and must be destroyed on that thread.
	// `onMessage` runs from that loop after the sender has been released, so it may show dialogs or spin a nested loop.
	void receiveMessages(std::function<void(std::vector<std::byte>)> onMessage);

private:
	static LRESULT CALLBACK windowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
	void deliverReceivedMessages();

private:
	const std::wstring _name; // the mutex's, the window class's and the window's
	HANDLE _mutex = nullptr; // held by the primary alone
	HWND _window = nullptr;
	std::function<void(std::vector<std::byte>)> _onMessage;
	std::deque<std::vector<std::byte>> _received; // copied out of WM_COPYDATA, delivered from the posted notification
};
#endif
