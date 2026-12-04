// Windows dialogs of cmr2net (Polish UI).
#pragma once

#include <windows.h>

#include <string>

// Asks for the server address; `address` is the initial text and the answer.
// false = cancelled.
bool AskServerAddress(HMODULE module, std::string &address);
// reason: UTF-8 text.
void ShowConnectError(const std::string &address, const std::string &reason);
HWND GameWindow();
