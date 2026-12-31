#pragma once
#include <windows.h>
#include <string>

// Native, modal editor for a Logitech mouse's onboard DPI levels (G304 and similar).
// Reads the current profile, lets the user set up to five sensitivity levels and pick the
// active one, then writes it back. Returns false if the device cannot be read or the user cancels.
bool PromptMouseSensitivity(HWND owner, const std::wstring& deviceKey, const std::wstring& deviceName);
