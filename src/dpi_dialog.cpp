#include "dpi_dialog.h"
#include "logitech_dpi.h"
#include "i18n.h"

#include <cwchar>
#include <string>

// Modal editor shaped like the rename/offset dialogs: a small grid of DPI levels plus an
// "active" radio column, and Save/Cancel. Reading and writing the onboard profile happens on
// Save so a cancelled dialog never touches the mouse.
namespace {
constexpr wchar_t kWindowClass[] = L"WirelessBatteryDpiDialog";
constexpr int kIdEditFirst = 100;   // + slot
constexpr int kIdRadioFirst = 200;  // + slot

struct DpiState {
    std::wstring key;
    std::wstring name;
    logitech_dpi::DpiProfile profile;
    HWND edits[logitech_dpi::kMaxSlots] = {};
    HWND radios[logitech_dpi::kMaxSlots] = {};
    bool accepted = false;
};

DpiState* State(HWND hwnd) { return reinterpret_cast<DpiState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)); }

void SetControlFont(HWND control) {
    if (control) SendMessageW(control, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
}

// Parses one DPI cell: empty = unused (0), otherwise a ValidDpi value and not 0.
bool ParseDpi(const wchar_t* text, int& out) {
    while (*text == L' ') text++;
    if (!*text) { out = 0; return true; }
    wchar_t* end = nullptr;
    long v = wcstol(text, &end, 10);
    while (end && *end == L' ') end++;
    if (!end || *end) return false;
    if (v == 0 || !logitech_dpi::ValidDpi((int)v)) return false;
    out = (int)v;
    return true;
}

LRESULT CALLBACK DpiProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)create->lpCreateParams);
        return TRUE;
    }
    DpiState* state = State(hwnd);
    if (!state) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_CREATE: {
            HINSTANCE inst = GetModuleHandleW(nullptr);
            const int dpi = GetDpiForWindow(hwnd);
            auto scale = [dpi](int v) { return MulDiv(v, dpi, 96); };
            HWND title = CreateWindowExW(0, L"STATIC", state->name.c_str(),
                                         WS_CHILD | WS_VISIBLE, scale(16), scale(14), scale(430), scale(20),
                                         hwnd, nullptr, inst, nullptr);
            SetControlFont(title);
            HWND hint = CreateWindowExW(0, L"STATIC", T(L"Sensitivity levels (DPI). Pick the active one."),
                                        WS_CHILD | WS_VISIBLE, scale(16), scale(36), scale(430), scale(18),
                                        hwnd, nullptr, inst, nullptr);
            SetControlFont(hint);
            HWND headActive = CreateWindowExW(0, L"STATIC", T(L"Active"), WS_CHILD | WS_VISIBLE,
                                              scale(16), scale(60), scale(70), scale(18), hwnd, nullptr, inst, nullptr);
            HWND headLevel = CreateWindowExW(0, L"STATIC", T(L"Level"), WS_CHILD | WS_VISIBLE,
                                             scale(100), scale(60), scale(70), scale(18), hwnd, nullptr, inst, nullptr);
            HWND headDpi = CreateWindowExW(0, L"STATIC", T(L"DPI"), WS_CHILD | WS_VISIBLE,
                                           scale(180), scale(60), scale(120), scale(18), hwnd, nullptr, inst, nullptr);
            SetControlFont(headActive); SetControlFont(headLevel); SetControlFont(headDpi);

            for (int i = 0; i < logitech_dpi::kMaxSlots; ++i) {
                const int y = 82 + i * 30;
                DWORD radioStyle = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON;
                if (i == 0) radioStyle |= WS_GROUP;
                state->radios[i] = CreateWindowExW(0, L"BUTTON", L"", radioStyle,
                                                   scale(20), scale(y), scale(60), scale(22),
                                                   hwnd, (HMENU)(INT_PTR)(kIdRadioFirst + i), inst, nullptr);
                SetControlFont(state->radios[i]);
                std::wstring lvl = std::to_wstring(i + 1);
                HWND lbl = CreateWindowExW(0, L"STATIC", lvl.c_str(), WS_CHILD | WS_VISIBLE,
                                           scale(100), scale(y + 2), scale(70), scale(20), hwnd, nullptr, inst, nullptr);
                SetControlFont(lbl);
                std::wstring val = state->profile.dpi[i] ? std::to_wstring(state->profile.dpi[i]) : std::wstring();
                state->edits[i] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", val.c_str(),
                                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_NUMBER,
                                                  scale(180), scale(y), scale(120), scale(24),
                                                  hwnd, (HMENU)(INT_PTR)(kIdEditFirst + i), inst, nullptr);
                SetControlFont(state->edits[i]);
                SendMessageW(state->edits[i], EM_SETLIMITTEXT, 5, 0);
            }
            int active = state->profile.defaultIndex;
            if (active < 0 || active >= logitech_dpi::kMaxSlots) active = 0;
            CheckRadioButton(hwnd, kIdRadioFirst, kIdRadioFirst + logitech_dpi::kMaxSlots - 1, kIdRadioFirst + active);

            HWND save = CreateWindowExW(0, L"BUTTON", T(L"Save"),
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                        scale(275), scale(250), scale(85), scale(29),
                                        hwnd, (HMENU)(INT_PTR)IDOK, inst, nullptr);
            HWND cancel = CreateWindowExW(0, L"BUTTON", T(L"Cancel"),
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                          scale(365), scale(250), scale(85), scale(29),
                                          hwnd, (HMENU)(INT_PTR)IDCANCEL, inst, nullptr);
            SetControlFont(save); SetControlFont(cancel);
            SetFocus(state->edits[active]);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK) {
                logitech_dpi::DpiProfile profile = state->profile;
                for (int i = 0; i < logitech_dpi::kMaxSlots; ++i) {
                    wchar_t buffer[16] = {};
                    GetWindowTextW(state->edits[i], buffer, ARRAYSIZE(buffer));
                    int v = 0;
                    if (!ParseDpi(buffer, v)) {
                        std::wstring text = TF(L"Level {level}: enter a value from {min} to {max} in steps of 50, or leave it empty.",
                                               { { L"level", std::to_wstring(i + 1) },
                                                 { L"min", std::to_wstring(logitech_dpi::kMinDpi) },
                                                 { L"max", std::to_wstring(logitech_dpi::kMaxDpi) } });
                        MessageBoxW(hwnd, text.c_str(), T(L"Sensitivity"), MB_OK | MB_ICONINFORMATION);
                        SetFocus(state->edits[i]);
                        return 0;
                    }
                    profile.dpi[i] = (std::uint16_t)v;
                }
                int active = 0;
                for (int i = 0; i < logitech_dpi::kMaxSlots; ++i)
                    if (SendMessageW(state->radios[i], BM_GETCHECK, 0, 0) == BST_CHECKED) active = i;
                if (profile.dpi[active] == 0) {
                    MessageBoxW(hwnd, T(L"The active level needs a DPI value."), T(L"Sensitivity"),
                                MB_OK | MB_ICONINFORMATION);
                    SetFocus(state->edits[active]);
                    return 0;
                }
                profile.defaultIndex = active;
                std::wstring error;
                if (!logitech_dpi::WriteProfile(state->key, profile, error)) {
                    std::wstring text = TF(L"Could not save the sensitivity: {reason}", { { L"reason", error } });
                    MessageBoxW(hwnd, text.c_str(), T(L"Sensitivity"), MB_OK | MB_ICONWARNING);
                    return 0;
                }
                state->profile = profile;
                state->accepted = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (LOWORD(wp) == IDCANCEL) { DestroyWindow(hwnd); return 0; }
            break;
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}  // namespace

bool PromptMouseSensitivity(HWND owner, const std::wstring& deviceKey, const std::wstring& deviceName) {
    logitech_dpi::DpiProfile profile;
    std::wstring error;
    if (!logitech_dpi::ReadProfile(deviceKey, profile, error)) {
        std::wstring text = TF(L"Could not read the sensitivity: {reason}\n\nPlug the mouse in and try again.",
                               { { L"reason", error } });
        MessageBoxW(owner, text.c_str(), T(L"Sensitivity"), MB_OK | MB_ICONWARNING);
        return false;
    }

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = inst;
    wc.lpfnWndProc = DpiProc;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    const int dpi = owner ? GetDpiForWindow(owner) : 96;
    const int width = MulDiv(470, dpi, 96), height = MulDiv(300, dpi, 96);
    POINT p{};
    GetCursorPos(&p);
    HMONITOR monitor = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT area{};
    if (GetMonitorInfoW(monitor, &mi)) area = mi.rcWork;
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    int x = area.left + ((area.right - area.left - width) / 2);
    int y = area.top + ((area.bottom - area.top - height) / 2);
    if (x < area.left) x = area.left;
    if (y < area.top) y = area.top;

    DpiState state;
    state.key = deviceKey;
    state.name = deviceName;
    state.profile = profile;
    HWND dialog = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOOLWINDOW, kWindowClass,
                                  T(L"Sensitivity"), WS_CAPTION | WS_SYSMENU | WS_POPUP,
                                  x, y, width, height, owner, nullptr, inst, &state);
    if (!dialog) return false;

    const bool ownerEnabled = owner && IsWindowEnabled(owner);
    if (ownerEnabled) EnableWindow(owner, FALSE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);
    SetForegroundWindow(dialog);
    MSG msg{};
    while (IsWindow(dialog)) {
        BOOL code = GetMessageW(&msg, nullptr, 0, 0);
        if (code <= 0) {
            if (code == 0) PostQuitMessage((int)msg.wParam);
            break;
        }
        if (!IsDialogMessageW(dialog, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (IsWindow(dialog)) DestroyWindow(dialog);
    if (ownerEnabled) EnableWindow(owner, TRUE);
    return state.accepted;
}
