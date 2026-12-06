#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>
#include <shlobj.h>
#include <commctrl.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <atomic>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

constexpr int kIdBackendCombo   = 101;
constexpr int kIdResCombo       = 102;
constexpr int kIdPresentCombo   = 103;
constexpr int kIdVsyncCheck     = 104;
constexpr int kIdUnlockFpsCheck = 105;
constexpr int kIdWidescreenChk  = 106;
constexpr int kIdBorderlessChk  = 107;
constexpr int kIdAudioCheck     = 108;
constexpr int kIdBrowseDisc     = 109;
constexpr int kIdExtractIso     = 110;
constexpr int kIdControlsBtn    = 111;
constexpr int kIdPlayBtn        = 112;
constexpr int kIdStatusText     = 113;
constexpr int kIdDiscPathText   = 114;
constexpr int kIdPadStatusText  = 115;
constexpr int kIdProgress       = 116;
constexpr int kIdScaleCombo     = 117;

constexpr UINT kMsgGameExited      = WM_APP + 1;
constexpr UINT kMsgExtractProgress = WM_APP + 2;
constexpr UINT kMsgExtractDone     = WM_APP + 3;
constexpr UINT_PTR kTimerPadPoll   = 1;

struct ResPreset {
    const wchar_t* label;
    int width;
    int height;
};

constexpr ResPreset kResolutions[] = {
    {L"640 x 480 (Native Wii)", 640, 480},
    {L"1280 x 720 (HD 720p)", 1280, 720},
    {L"1600 x 900 (HD+ 900p)", 1600, 900},
    {L"1920 x 1080 (Full HD 1080p)", 1920, 1080},
    {L"2560 x 1440 (QHD 1440p)", 2560, 1440},
    {L"3840 x 2160 (4K UHD)", 3840, 2160},
};

struct KeyBindItem {
    const wchar_t* iniKey;
    const wchar_t* label;
    int defaultSdlScancode;
    int currentSdlScancode;
};

KeyBindItem g_keyItems[] = {
    {L"BtnA",       L"A (Confirm / Interact)", 40, 40}, // Return
    {L"BtnB",       L"B (Back / Cancel)",      42, 42}, // Backspace
    {L"Btn1",       L"1 (Action / Omnitrix)",  30, 30}, // 1
    {L"Btn2",       L"2 (Special)",            31, 31}, // 2
    {L"BtnZ",       L"Z (Block / Lock-on)",    29, 29}, // Z
    {L"BtnC",       L"C (Jump / Heavy)",        6,  6}, // C
    {L"BtnPlus",    L"+ (Pause / Start)",      44, 44}, // Space
    {L"BtnMinus",   L"- (Minus / Select)",     43, 43}, // Tab
    {L"StickUp",    L"Stick Atas (Move)",      26, 26}, // W
    {L"StickDown",  L"Stick Bawah (Move)",     22, 22}, // S
    {L"StickLeft",  L"Stick Kiri (Move)",       4,  4}, // A
    {L"StickRight", L"Stick Kanan (Move)",      7,  7}, // D
    {L"DpadUp",     L"D-Pad Atas",             82, 82}, // Up
    {L"DpadDown",   L"D-Pad Bawah",            81, 81}, // Down
    {L"DpadLeft",   L"D-Pad Kiri",             80, 80}, // Left
    {L"DpadRight",  L"D-Pad Kanan",            79, 79}, // Right
};

struct PadBindItem {
    const wchar_t* iniKey;
    const wchar_t* label;
    WORD defaultMask;
    WORD currentMask;
};

PadBindItem g_padItems[] = {
    {L"BtnA",     L"Wii A (Attack/OK)",   XINPUT_GAMEPAD_A,              XINPUT_GAMEPAD_A},
    {L"BtnB",     L"Wii B (Back/Alt)",    XINPUT_GAMEPAD_B,              XINPUT_GAMEPAD_B},
    {L"Btn1",     L"Wii 1 (Action 1)",    XINPUT_GAMEPAD_X,              XINPUT_GAMEPAD_X},
    {L"Btn2",     L"Wii 2 (Action 2)",    XINPUT_GAMEPAD_Y,              XINPUT_GAMEPAD_Y},
    {L"BtnZ",     L"Nunchuk Z (LB/LT)",   XINPUT_GAMEPAD_LEFT_SHOULDER,  XINPUT_GAMEPAD_LEFT_SHOULDER},
    {L"BtnC",     L"Nunchuk C (RB/RT)",   XINPUT_GAMEPAD_RIGHT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER},
    {L"BtnPlus",  L"Wii + (Start)",       XINPUT_GAMEPAD_START,          XINPUT_GAMEPAD_START},
    {L"BtnMinus", L"Wii - (Back/Select)", XINPUT_GAMEPAD_BACK,           XINPUT_GAMEPAD_BACK},
};

HWND hBackendCombo   = nullptr;
HWND hResCombo       = nullptr;
HWND hScaleCombo     = nullptr;
HWND hPresentCombo   = nullptr;
HWND hVsyncCheck     = nullptr;
HWND hUnlockFpsCheck = nullptr;
HWND hWidescreenChk  = nullptr;
HWND hBorderlessChk  = nullptr;
HWND hAudioCheck     = nullptr;
HWND hStatusText     = nullptr;
HWND hDiscPathText   = nullptr;
HWND hPadStatusText  = nullptr;
HWND hPlayBtn        = nullptr;
HWND hBrowseBtn      = nullptr;
HWND hExtractBtn     = nullptr;
HWND hControlsBtn    = nullptr;
HWND hProgress       = nullptr;

std::filesystem::path exeDir;
std::filesystem::path discDir;
std::filesystem::path iniFilePath;
std::atomic_bool isBusy{false};

using FnXInputGetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
FnXInputGetState GetXInputFn() {
    static FnXInputGetState fn = []() -> FnXInputGetState {
        HMODULE mod = LoadLibraryW(L"xinput1_4.dll");
        if (!mod) mod = LoadLibraryW(L"xinput9_1_0.dll");
        return mod ? reinterpret_cast<FnXInputGetState>(GetProcAddress(mod, "XInputGetState")) : nullptr;
    }();
    return fn;
}

int VkToSdlScancode(UINT vk) {
    if (vk >= 'A' && vk <= 'Z') return 4 + static_cast<int>(vk - 'A');
    if (vk >= '1' && vk <= '9') return 30 + static_cast<int>(vk - '1');
    if (vk == '0') return 39;
    switch (vk) {
    case VK_RETURN: return 40;
    case VK_ESCAPE: return 41;
    case VK_BACK:   return 42;
    case VK_TAB:    return 43;
    case VK_SPACE:  return 44;
    case VK_RIGHT:  return 79;
    case VK_LEFT:   return 80;
    case VK_DOWN:   return 81;
    case VK_UP:     return 82;
    case VK_LSHIFT: case VK_SHIFT: return 225;
    case VK_RSHIFT: return 229;
    case VK_LCONTROL: case VK_CONTROL: return 224;
    case VK_RCONTROL: return 228;
    case VK_LMENU: case VK_MENU: return 226;
    case VK_RMENU: return 230;
    case VK_OEM_COMMA: return 54;
    case VK_OEM_PERIOD: return 55;
    case VK_OEM_2: return 56; // Slash
    case VK_OEM_1: return 51; // Semicolon
    default: return 0;
    }
}

std::wstring SdlScancodeName(int sc) {
    if (sc >= 4 && sc <= 29) {
        wchar_t s[2] = {static_cast<wchar_t>(L'A' + (sc - 4)), 0};
        return s;
    }
    if (sc >= 30 && sc <= 38) {
        wchar_t s[2] = {static_cast<wchar_t>(L'1' + (sc - 30)), 0};
        return s;
    }
    if (sc == 39) return L"0";
    switch (sc) {
    case 40: return L"Enter";
    case 41: return L"Esc";
    case 42: return L"Backspace";
    case 43: return L"Tab";
    case 44: return L"Space";
    case 79: return L"Right";
    case 80: return L"Left";
    case 81: return L"Down";
    case 82: return L"Up";
    case 225: return L"LShift";
    case 229: return L"RShift";
    case 224: return L"LCtrl";
    case 228: return L"RCtrl";
    case 226: return L"LAlt";
    case 230: return L"RAlt";
    case 54: return L",";
    case 55: return L".";
    case 56: return L"/";
    case 51: return L";";
    default: return L"Key(" + std::to_wstring(sc) + L")";
    }
}

std::wstring XInputMaskName(WORD m) {
    switch (m) {
    case XINPUT_GAMEPAD_A: return L"A / Cross";
    case XINPUT_GAMEPAD_B: return L"B / Circle";
    case XINPUT_GAMEPAD_X: return L"X / Square";
    case XINPUT_GAMEPAD_Y: return L"Y / Triangle";
    case XINPUT_GAMEPAD_LEFT_SHOULDER: return L"LB / L1";
    case XINPUT_GAMEPAD_RIGHT_SHOULDER: return L"RB / R1";
    case XINPUT_GAMEPAD_START: return L"Start / Options";
    case XINPUT_GAMEPAD_BACK: return L"Back / Share";
    case XINPUT_GAMEPAD_LEFT_THUMB: return L"L3";
    case XINPUT_GAMEPAD_RIGHT_THUMB: return L"R3";
    default: return L"Btn(" + std::to_wstring(m) + L")";
    }
}

std::filesystem::path GetExeDir() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path();
}

bool IsValidDiscDir(const std::filesystem::path& p) {
    return std::filesystem::exists(p / L"sys" / L"main.dol") ||
           std::filesystem::exists(p / L"DATA" / L"sys" / L"main.dol");
}

void LoadAllSettings() {
    const auto ini = iniFilePath.wstring();
    wchar_t discBuf[MAX_PATH]{};
    if (GetPrivateProfileStringW(L"Display", L"DiscDir", L"", discBuf, MAX_PATH, ini.c_str()) > 0) {
        if (std::filesystem::exists(discBuf)) discDir = discBuf;
    }
    for (auto& k : g_keyItems) {
        k.currentSdlScancode = static_cast<int>(
            GetPrivateProfileIntW(L"Keyboard", k.iniKey, k.defaultSdlScancode, ini.c_str()));
    }
    for (auto& p : g_padItems) {
        p.currentMask = static_cast<WORD>(
            GetPrivateProfileIntW(L"Gamepad", p.iniKey, p.defaultMask, ini.c_str()));
    }
}

void SaveDisplaySettings() {
    const auto ini = iniFilePath.wstring();
    int backendSel = static_cast<int>(SendMessageW(hBackendCombo, CB_GETCURSEL, 0, 0));
    const wchar_t* backend = (backendSel == 1) ? L"D3D12" : (backendSel == 2) ? L"D3D11" : L"VULKAN";

    int resSel = static_cast<int>(SendMessageW(hResCombo, CB_GETCURSEL, 0, 0));
    if (resSel < 0 || resSel >= static_cast<int>(std::size(kResolutions))) resSel = 1;

    int presSel = static_cast<int>(SendMessageW(hPresentCombo, CB_GETCURSEL, 0, 0));
    const wchar_t* present = (presSel == 1) ? L"IMMEDIATE" : (presSel == 2) ? L"FIFO" : L"MAILBOX";

    int scaleSel = static_cast<int>(SendMessageW(hScaleCombo, CB_GETCURSEL, 0, 0));
    const wchar_t* renderScale = (scaleSel == 1) ? L"1.5" : (scaleSel == 2) ? L"2.0" : (scaleSel == 3) ? L"0" : L"1.0";

    auto chk = [](HWND h) { return SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"1" : L"0"; };

    WritePrivateProfileStringW(L"Display", L"DiscDir", discDir.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Display", L"Backend", backend, ini.c_str());
    WritePrivateProfileStringW(L"Display", L"Width", std::to_wstring(kResolutions[resSel].width).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Display", L"Height", std::to_wstring(kResolutions[resSel].height).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Display", L"RenderScale", renderScale, ini.c_str());
    WritePrivateProfileStringW(L"Display", L"PresentMode", present, ini.c_str());
    WritePrivateProfileStringW(L"Display", L"VSync", chk(hVsyncCheck), ini.c_str());
    WritePrivateProfileStringW(L"Display", L"UnlockFPS", chk(hUnlockFpsCheck), ini.c_str());
    WritePrivateProfileStringW(L"Display", L"Widescreen", chk(hWidescreenChk), ini.c_str());
    WritePrivateProfileStringW(L"Display", L"Borderless", chk(hBorderlessChk), ini.c_str());
    WritePrivateProfileStringW(L"Display", L"Audio", chk(hAudioCheck), ini.c_str());
}

void SaveControlSettings() {
    const auto ini = iniFilePath.wstring();
    for (const auto& k : g_keyItems) {
        WritePrivateProfileStringW(L"Keyboard", k.iniKey, std::to_wstring(k.currentSdlScancode).c_str(), ini.c_str());
    }
    for (const auto& p : g_padItems) {
        WritePrivateProfileStringW(L"Gamepad", p.iniKey, std::to_wstring(p.currentMask).c_str(), ini.c_str());
    }
}

void UpdateDiscStatus() {
    if (IsValidDiscDir(discDir)) {
        SetWindowTextW(hStatusText, L"Status Disc: [SIAP] Ben 10: Alien Force (RWTEG9) terdeteksi.");
        if (!isBusy.load()) EnableWindow(hPlayBtn, TRUE);
    } else {
        SetWindowTextW(hStatusText, L"Status Disc: [BELUM ADA] Pilih folder hasil ekstrak atau klik Ekstrak ISO/RVZ.");
        EnableWindow(hPlayBtn, FALSE);
    }
    SetWindowTextW(hDiscPathText, discDir.c_str());
}

void UpdatePadStatus() {
    auto fn = GetXInputFn();
    bool p1 = false, p2 = false;
    if (fn) {
        XINPUT_STATE xs{};
        p1 = (fn(0, &xs) == ERROR_SUCCESS);
        p2 = (fn(1, &xs) == ERROR_SUCCESS);
    }
    std::wstring txt = L"Gamepad Co-op: Player 1 [";
    txt += p1 ? L"Terhubung + Keyboard" : L"Keyboard Saja";
    txt += L"]  |  Player 2 [";
    txt += p2 ? L"Terhubung (Co-op Aktif)" : L"Belum Terhubung";
    txt += L"]";
    SetWindowTextW(hPadStatusText, txt.c_str());
}

void SetUiBusy(bool busy, const wchar_t* statusLabel = nullptr, bool marquee = false) {
    isBusy.store(busy);
    EnableWindow(hBrowseBtn, !busy);
    EnableWindow(hExtractBtn, !busy);
    EnableWindow(hControlsBtn, !busy);
    EnableWindow(hBackendCombo, !busy);
    EnableWindow(hResCombo, !busy);
    EnableWindow(hScaleCombo, !busy);
    EnableWindow(hPresentCombo, !busy);
    EnableWindow(hVsyncCheck, !busy);
    EnableWindow(hUnlockFpsCheck, !busy);
    EnableWindow(hWidescreenChk, !busy);
    EnableWindow(hBorderlessChk, !busy);
    EnableWindow(hAudioCheck, !busy);

    if (busy) {
        EnableWindow(hPlayBtn, FALSE);
        if (statusLabel) SetWindowTextW(hPlayBtn, statusLabel);
        LONG_PTR style = GetWindowLongPtrW(hProgress, GWL_STYLE);
        if (marquee) {
            SetWindowLongPtrW(hProgress, GWL_STYLE, style | PBS_MARQUEE);
            SendMessageW(hProgress, PBM_SETMARQUEE, TRUE, 30);
        } else {
            SendMessageW(hProgress, PBM_SETMARQUEE, FALSE, 0);
            SetWindowLongPtrW(hProgress, GWL_STYLE, style & ~PBS_MARQUEE);
            SendMessageW(hProgress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
            SendMessageW(hProgress, PBM_SETPOS, 0, 0);
        }
        ShowWindow(hProgress, SW_SHOW);
    } else {
        SendMessageW(hProgress, PBM_SETMARQUEE, FALSE, 0);
        ShowWindow(hProgress, SW_HIDE);
        SetWindowTextW(hPlayBtn, L"Play Game");
        UpdateDiscStatus();
    }
}

void BrowseForDiscFolder(HWND owner) {
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST);
        dlg->SetTitle(L"Pilih Folder Hasil Ekstrak Disc Ben 10 (RWTEG9)");
        if (SUCCEEDED(dlg->Show(owner))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    discDir = path;
                    CoTaskMemFree(path);
                    SaveDisplaySettings();
                    UpdateDiscStatus();
                }
                item->Release();
            }
        }
        dlg->Release();
    }
}

std::filesystem::path FindNodtool() {
    const std::filesystem::path candidates[] = {
        exeDir / L"nodtool.exe",
        exeDir.parent_path() / L"work" / L"nodtool.exe",
        exeDir.parent_path() / L"nodtool.exe",
    };
    for (const auto& c : candidates) {
        if (std::filesystem::exists(c)) return c;
    }
    return {};
}

void ExtractDiscIso(HWND owner) {
    const auto nodtool = FindNodtool();
    if (nodtool.empty()) {
        MessageBoxW(owner,
            L"nodtool.exe tidak ditemukan di folder work\\ atau outputs\\.\n"
            L"Silakan ekstrak ISO menggunakan Dolphin atau taruh nodtool.exe di folder work\\.",
            L"nodtool.exe Tidak Ditemukan", MB_ICONWARNING);
        return;
    }

    std::wstring isoPath;
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg)))) {
        COMDLG_FILTERSPEC spec[] = {
            {L"Wii Disc Images (*.iso;*.rvz;*.wbfs;*.gcm;*.ciso)", L"*.iso;*.rvz;*.wbfs;*.gcm;*.ciso"},
            {L"All Files (*.*)", L"*.*"}
        };
        dlg->SetFileTypes(2, spec);
        dlg->SetTitle(L"Pilih File ISO / RVZ / WBFS Ben 10: Alien Force (RWTEG9)");
        if (SUCCEEDED(dlg->Show(owner))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    isoPath = path;
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (isoPath.empty()) return;

    std::error_code ec;
    std::filesystem::create_directories(discDir, ec);

    SetUiBusy(true, L"Mengekstrak Game Disc... (0%)", false);
    SetWindowTextW(hStatusText, L"Status Disc: Mengekstrak ISO/RVZ ke folder work\\ben10-disc...");

    const std::wstring outDir = discDir.wstring();
    const std::wstring nodExe = nodtool.wstring();

    std::thread([owner, nodExe, isoPath, outDir]() {
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        HANDLE hRead = nullptr, hWrite = nullptr;
        CreatePipe(&hRead, &hWrite, &sa, 0);
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

        std::wstring cmd = L"\"" + nodExe + L"\" --no-color extract \"" + isoPath + L"\" \"" + outDir + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = hWrite;
        si.hStdError = hWrite;
        PROCESS_INFORMATION pi{};

        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                            CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(hRead);
            CloseHandle(hWrite);
            PostMessageW(owner, kMsgExtractDone, 0, 0);
            return;
        }
        CloseHandle(hWrite);

        std::string tail;
        char buf[256];
        DWORD bytesRead = 0;
        int lastPct = -1;
        while (ReadFile(hRead, buf, sizeof(buf) - 1, &bytesRead, nullptr) && bytesRead > 0) {
            buf[bytesRead] = '\0';
            tail += buf;
            if (tail.size() > 512) tail.erase(0, tail.size() - 256);
            // Parse percentage digits right before '%'
            for (size_t i = 1; i < tail.size(); ++i) {
                if (tail[i] == '%') {
                    size_t start = i;
                    while (start > 0 && ((tail[start - 1] >= '0' && tail[start - 1] <= '9') || tail[start - 1] == '.')) {
                        --start;
                    }
                    if (start < i) {
                        int pct = std::atoi(tail.c_str() + start);
                        if (pct >= 0 && pct <= 100 && pct != lastPct) {
                            lastPct = pct;
                            PostMessageW(owner, kMsgExtractProgress, static_cast<WPARAM>(pct), 0);
                        }
                    }
                }
            }
        }
        CloseHandle(hRead);
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD exitCode = 1;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        PostMessageW(owner, kMsgExtractDone, exitCode == 0 ? 1 : 0, 0);
    }).detach();
}

// --- Modal Control Remapping Window ---
struct ControlsDialogState {
    HWND hwnd = nullptr;
    HWND keyBtns[std::size(g_keyItems)]{};
    HWND padBtns[std::size(g_padItems)]{};
    int waitingKeyIdx = -1;
    int waitingPadIdx = -1;
};

ControlsDialogState* g_ctrlDlg = nullptr;

void RefreshControlsDialogButtons(ControlsDialogState* st) {
    if (!st) return;
    for (size_t i = 0; i < std::size(g_keyItems); ++i) {
        std::wstring txt = (static_cast<int>(i) == st->waitingKeyIdx)
            ? L"[Tekan Keyboard...]"
            : SdlScancodeName(g_keyItems[i].currentSdlScancode);
        SetWindowTextW(st->keyBtns[i], txt.c_str());
    }
    for (size_t i = 0; i < std::size(g_padItems); ++i) {
        std::wstring txt = (static_cast<int>(i) == st->waitingPadIdx)
            ? L"[Tekan Gamepad...]"
            : XInputMaskName(g_padItems[i].currentMask);
        SetWindowTextW(st->padBtns[i], txt.c_str());
    }
}

LRESULT CALLBACK ControlsWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = g_ctrlDlg;
    switch (msg) {
    case WM_CREATE: {
        HFONT hFont = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, int x, int y, int w, int h, int id) {
            HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                                     hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
            return c;
        };
        mk(L"BUTTON", L"Keyboard Mapping (Klik tombol lalu tekan key baru)", BS_GROUPBOX, 14, 10, 310, 425, 0);
        for (size_t i = 0; i < std::size(g_keyItems); ++i) {
            int y = 32 + static_cast<int>(i) * 24;
            mk(L"STATIC", g_keyItems[i].label, SS_LEFT, 26, y + 3, 165, 18, 0);
            st->keyBtns[i] = mk(L"BUTTON", L"", BS_PUSHBUTTON, 195, y, 118, 22, 1000 + static_cast<int>(i));
        }

        mk(L"BUTTON", L"Gamepad P1 & P2 Mapping (XInput)", BS_GROUPBOX, 336, 10, 290, 240, 0);
        for (size_t i = 0; i < std::size(g_padItems); ++i) {
            int y = 32 + static_cast<int>(i) * 25;
            mk(L"STATIC", g_padItems[i].label, SS_LEFT, 348, y + 3, 140, 18, 0);
            st->padBtns[i] = mk(L"BUTTON", L"", BS_PUSHBUTTON, 492, y, 122, 22, 2000 + static_cast<int>(i));
        }

        mk(L"STATIC",
           L"Info Local Co-op:\n"
           L"- Player 1: Keyboard + Gamepad 1\n"
           L"- Player 2: Gamepad 2 (Otomatis aktif saat\n"
           L"  stik kedua dicolokkan).\n"
           L"- Analog kiri Nunchuk & LT/RT didukung penuh.",
           SS_LEFT, 340, 262, 285, 95, 0);

        mk(L"BUTTON", L"Reset Default", BS_PUSHBUTTON, 336, 365, 138, 30, 3001);
        mk(L"BUTTON", L"Simpan && Tutup", BS_DEFPUSHBUTTON, 488, 365, 138, 30, 3002);

        SetTimer(hwnd, 2, 50, nullptr);
        RefreshControlsDialogButtons(st);
        return 0;
    }
    case WM_TIMER:
        if (st && st->waitingPadIdx >= 0) {
            auto fn = GetXInputFn();
            if (fn) {
                for (DWORD c = 0; c < 2; ++c) {
                    XINPUT_STATE xs{};
                    if (fn(c, &xs) == ERROR_SUCCESS) {
                        const WORD maskCandidates[] = {
                            XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
                            XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER,
                            XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_BACK,
                            XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB
                        };
                        for (WORD m : maskCandidates) {
                            if (xs.Gamepad.wButtons & m) {
                                g_padItems[st->waitingPadIdx].currentMask = m;
                                st->waitingPadIdx = -1;
                                RefreshControlsDialogButtons(st);
                                break;
                            }
                        }
                    }
                }
            }
        }
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id >= 1000 && id < 1000 + static_cast<int>(std::size(g_keyItems))) {
            st->waitingKeyIdx = id - 1000;
            st->waitingPadIdx = -1;
            RefreshControlsDialogButtons(st);
            SetFocus(hwnd);
        } else if (id >= 2000 && id < 2000 + static_cast<int>(std::size(g_padItems))) {
            st->waitingPadIdx = id - 2000;
            st->waitingKeyIdx = -1;
            RefreshControlsDialogButtons(st);
            SetFocus(hwnd);
        } else if (id == 3001) {
            for (auto& k : g_keyItems) k.currentSdlScancode = k.defaultSdlScancode;
            for (auto& p : g_padItems) p.currentMask = p.defaultMask;
            st->waitingKeyIdx = st->waitingPadIdx = -1;
            RefreshControlsDialogButtons(st);
        } else if (id == 3002) {
            SaveControlSettings();
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (st && st->waitingKeyIdx >= 0) {
            int sc = VkToSdlScancode(static_cast<UINT>(wp));
            if (sc != 0) {
                g_keyItems[st->waitingKeyIdx].currentSdlScancode = sc;
                st->waitingKeyIdx = -1;
                RefreshControlsDialogButtons(st);
            }
            return 0;
        }
        break;
    case WM_DESTROY:
        KillTimer(hwnd, 2);
        if (st) st->hwnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void OpenControlsDialog(HWND owner) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ControlsWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"Ben10ControlsDlg";
        RegisterClassExW(&wc);
        registered = true;
    }
    ControlsDialogState state{};
    g_ctrlDlg = &state;
    EnableWindow(owner, FALSE);
    state.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"Ben10ControlsDlg",
                                 L"Atur Kontrol - Keyboard & Dual Gamepad",
                                 WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 650, 480,
                                 owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    MSG msg{};
    while (state.hwnd && GetMessageW(&msg, nullptr, 0, 0)) {
        if (state.waitingKeyIdx >= 0 && (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN)) {
            SendMessageW(state.hwnd, msg.message, msg.wParam, msg.lParam);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    g_ctrlDlg = nullptr;
}

void LaunchGame(HWND owner) {
    const auto bootExe = exeDir / L"ben10-boot.exe";
    const auto auroraDll = exeDir / L"aurora-probe" / L"ben10-aurora.dll";
    const auto cacheDir = exeDir.parent_path() / L"work" / L"ben10-aurora-cache";

    if (!std::filesystem::exists(bootExe)) {
        MessageBoxW(owner, L"ben10-boot.exe tidak ditemukan di folder outputs.", L"Error", MB_ICONERROR);
        return;
    }
    if (!std::filesystem::exists(auroraDll)) {
        MessageBoxW(owner, L"aurora-probe\\ben10-aurora.dll tidak ditemukan.", L"Error", MB_ICONERROR);
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(cacheDir, ec);

    SaveDisplaySettings();
    SaveControlSettings();

    int backendSel = static_cast<int>(SendMessageW(hBackendCombo, CB_GETCURSEL, 0, 0));
    const wchar_t* backend = (backendSel == 1) ? L"D3D12" : (backendSel == 2) ? L"D3D11" : L"VULKAN";

    int resSel = static_cast<int>(SendMessageW(hResCombo, CB_GETCURSEL, 0, 0));
    if (resSel < 0 || resSel >= static_cast<int>(std::size(kResolutions))) resSel = 1;

    int presSel = static_cast<int>(SendMessageW(hPresentCombo, CB_GETCURSEL, 0, 0));
    const wchar_t* present = (presSel == 1) ? L"IMMEDIATE" : (presSel == 2) ? L"FIFO" : L"MAILBOX";

    int scaleSel = static_cast<int>(SendMessageW(hScaleCombo, CB_GETCURSEL, 0, 0));
    const wchar_t* renderScale = (scaleSel == 1) ? L"1.5" : (scaleSel == 2) ? L"2.0" : (scaleSel == 3) ? L"0" : L"1.0";

    auto chk = [](HWND h) { return SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"1" : L"0"; };

    SetEnvironmentVariableW(L"BEN10_BACKEND", backend);
    SetEnvironmentVariableW(L"BEN10_WIDTH", std::to_wstring(kResolutions[resSel].width).c_str());
    SetEnvironmentVariableW(L"BEN10_HEIGHT", std::to_wstring(kResolutions[resSel].height).c_str());
    SetEnvironmentVariableW(L"BEN10_RENDER_SCALE", renderScale);
    SetEnvironmentVariableW(L"BEN10_PRESENT", present);
    SetEnvironmentVariableW(L"BEN10_VSYNC", chk(hVsyncCheck));
    SetEnvironmentVariableW(L"BEN10_UNLOCK_FPS", chk(hUnlockFpsCheck));
    SetEnvironmentVariableW(L"BEN10_WIDESCREEN", chk(hWidescreenChk));
    SetEnvironmentVariableW(L"BEN10_BORDERLESS", chk(hBorderlessChk));
    SetEnvironmentVariableW(L"BEN10_AUDIO", chk(hAudioCheck));

    std::wstring cmd = L"\"" + bootExe.wstring() + L"\" --run-gx \"" +
                       auroraDll.wstring() + L"\" \"" + cacheDir.wstring() +
                       L"\" --disc-dir \"" + discDir.wstring() + L"\"";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, exeDir.c_str(), &si, &pi)) {
        MessageBoxW(owner, L"Gagal menjalankan ben10-boot.exe.", L"Error", MB_ICONERROR);
        return;
    }

    SetUiBusy(true, L"Game Sedang Berjalan...", true);

    HANDLE hProcess = pi.hProcess;
    HANDLE hThread = pi.hThread;
    std::thread([owner, hProcess, hThread]() {
        WaitForSingleObject(hProcess, INFINITE);
        CloseHandle(hProcess);
        CloseHandle(hThread);
        PostMessageW(owner, kMsgGameExited, 0, 0);
    }).detach();
}

void ApplySavedUiState() {
    const auto ini = iniFilePath.wstring();
    wchar_t buf[64]{};

    GetPrivateProfileStringW(L"Display", L"Backend", L"VULKAN", buf, 64, ini.c_str());
    int backendIdx = (_wcsicmp(buf, L"D3D12") == 0) ? 1 : (_wcsicmp(buf, L"D3D11") == 0) ? 2 : 0;
    SendMessageW(hBackendCombo, CB_SETCURSEL, backendIdx, 0);

    int w = static_cast<int>(GetPrivateProfileIntW(L"Display", L"Width", 1280, ini.c_str()));
    int resIdx = 1; // Default 1280x720
    for (size_t i = 0; i < std::size(kResolutions); ++i) {
        if (kResolutions[i].width == w) { resIdx = static_cast<int>(i); break; }
    }
    SendMessageW(hResCombo, CB_SETCURSEL, resIdx, 0);

    GetPrivateProfileStringW(L"Display", L"PresentMode", L"MAILBOX", buf, 64, ini.c_str());
    int presIdx = (_wcsicmp(buf, L"IMMEDIATE") == 0) ? 1 : (_wcsicmp(buf, L"FIFO") == 0) ? 2 : 0;
    SendMessageW(hPresentCombo, CB_SETCURSEL, presIdx, 0);

    GetPrivateProfileStringW(L"Display", L"RenderScale", L"1.0", buf, 64, ini.c_str());
    int scaleIdx = (_wcsicmp(buf, L"1.5") == 0) ? 1 : (_wcsicmp(buf, L"2.0") == 0) ? 2 : (_wcsicmp(buf, L"0") == 0) ? 3 : 0;
    SendMessageW(hScaleCombo, CB_SETCURSEL, scaleIdx, 0);

    auto setChk = [&](HWND h, const wchar_t* key, int defVal) {
        int v = static_cast<int>(GetPrivateProfileIntW(L"Display", key, defVal, ini.c_str()));
        SendMessageW(h, BM_SETCHECK, v ? BST_CHECKED : BST_UNCHECKED, 0);
    };
    setChk(hVsyncCheck, L"VSync", 0);
    setChk(hUnlockFpsCheck, L"UnlockFPS", 0);
    setChk(hWidescreenChk, L"Widescreen", 1);
    setChk(hBorderlessChk, L"Borderless", 0);
    setChk(hAudioCheck, L"Audio", 1);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        HFONT hFont = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        auto makeCtrl = [&](const wchar_t* cls, const wchar_t* text, DWORD style,
                            int x, int y, int w, int h, int id) -> HWND {
            HWND ctrl = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                                        x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                        nullptr, nullptr);
            SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
            return ctrl;
        };

        makeCtrl(L"BUTTON", L"Game Disc (Ben 10: Alien Force - USA RWTEG9)", BS_GROUPBOX, 16, 12, 520, 86, 0);
        hStatusText = makeCtrl(L"STATIC", L"", SS_LEFT, 28, 32, 495, 18, kIdStatusText);
        hDiscPathText = makeCtrl(L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL | WS_BORDER, 28, 56, 290, 24, kIdDiscPathText);
        hBrowseBtn = makeCtrl(L"BUTTON", L"Pilih Folder...", BS_PUSHBUTTON, 324, 56, 96, 24, kIdBrowseDisc);
        hExtractBtn = makeCtrl(L"BUTTON", L"Ekstrak ISO...", BS_PUSHBUTTON, 426, 56, 98, 24, kIdExtractIso);

        makeCtrl(L"BUTTON", L"Pengaturan Grafis & Performa", BS_GROUPBOX, 16, 106, 520, 174, 0);
        makeCtrl(L"STATIC", L"Backend API:", SS_LEFT, 28, 130, 85, 18, 0);
        hBackendCombo = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 118, 126, 145, 120, kIdBackendCombo);
        SendMessageW(hBackendCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Vulkan (Default)"));
        SendMessageW(hBackendCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Direct3D 12 (D3D12)"));
        SendMessageW(hBackendCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Direct3D 11 (D3D11)"));

        makeCtrl(L"STATIC", L"Resolusi:", SS_LEFT, 278, 130, 60, 18, 0);
        hResCombo = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 340, 126, 184, 160, kIdResCombo);
        for (const auto& r : kResolutions) {
            SendMessageW(hResCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(r.label));
        }

        makeCtrl(L"STATIC", L"Render Scale:", SS_LEFT, 28, 160, 85, 18, 0);
        hScaleCombo = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 118, 156, 260, 120, kIdScaleCombo);
        SendMessageW(hScaleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1.0x Cepat (Stabil 60 FPS - iGPU)"));
        SendMessageW(hScaleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1.5x Tajam (HD)"));
        SendMessageW(hScaleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2.0x Ultra (GPU Dedicated)"));
        SendMessageW(hScaleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Auto (Ikuti Resolusi Window)"));

        hVsyncCheck     = makeCtrl(L"BUTTON", L"VSync", BS_AUTOCHECKBOX, 392, 158, 65, 20, kIdVsyncCheck);
        hAudioCheck     = makeCtrl(L"BUTTON", L"Audio", BS_AUTOCHECKBOX, 462, 158, 62, 20, kIdAudioCheck);

        makeCtrl(L"STATIC", L"Present Mode:", SS_LEFT, 28, 190, 85, 18, 0);
        hPresentCombo = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 118, 186, 260, 120, kIdPresentCombo);
        SendMessageW(hPresentCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Mailbox (Anti-30FPS Drop / Mulus)"));
        SendMessageW(hPresentCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Immediate (Low Latency)"));
        SendMessageW(hPresentCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"FIFO (Standard VSync)"));

        hWidescreenChk  = makeCtrl(L"BUTTON", L"Widescreen 16:9", BS_AUTOCHECKBOX, 28, 222, 125, 20, kIdWidescreenChk);
        hBorderlessChk  = makeCtrl(L"BUTTON", L"Borderless Fullscreen", BS_AUTOCHECKBOX, 165, 222, 155, 20, kIdBorderlessChk);
        hUnlockFpsCheck = makeCtrl(L"BUTTON", L"Unlock FPS (Experimental)", BS_AUTOCHECKBOX, 332, 222, 190, 20, kIdUnlockFpsCheck);

        hPadStatusText = makeCtrl(L"STATIC", L"", SS_LEFT, 28, 252, 495, 18, kIdPadStatusText);

        hControlsBtn = makeCtrl(L"BUTTON", L"Atur Kontrol && Gamepad...", BS_PUSHBUTTON, 16, 292, 175, 38, kIdControlsBtn);
        hPlayBtn     = makeCtrl(L"BUTTON", L"Play Game", BS_DEFPUSHBUTTON, 202, 292, 334, 38, kIdPlayBtn);

        hProgress = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD,
                                    16, 338, 520, 16, hwnd,
                                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdProgress)),
                                    nullptr, nullptr);

        ApplySavedUiState();
        UpdateDiscStatus();
        UpdatePadStatus();
        SetTimer(hwnd, kTimerPadPoll, 1500, nullptr);
        return 0;
    }
    case WM_TIMER:
        if (wp == kTimerPadPoll) UpdatePadStatus();
        return 0;
    case kMsgExtractProgress: {
        int pct = static_cast<int>(wp);
        SendMessageW(hProgress, PBM_SETPOS, pct, 0);
        std::wstring lbl = L"Mengekstrak Game Disc... (" + std::to_wstring(pct) + L"%)";
        SetWindowTextW(hPlayBtn, lbl.c_str());
        return 0;
    }
    case kMsgExtractDone:
        SetUiBusy(false);
        SaveDisplaySettings();
        if (wp == 1 && IsValidDiscDir(discDir)) {
            MessageBoxW(hwnd, L"Ekstraksi disc selesai! Game siap dimainkan.", L"Sukses", MB_ICONINFORMATION);
        } else if (!IsValidDiscDir(discDir)) {
            MessageBoxW(hwnd, L"Ekstraksi selesai tetapi sys\\main.dol tidak ditemukan. Pastikan file ISO adalah Ben 10: Alien Force (RWTEG9).",
                        L"Peringatan", MB_ICONWARNING);
        }
        return 0;
    case kMsgGameExited:
        SetUiBusy(false);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case kIdBrowseDisc: BrowseForDiscFolder(hwnd); break;
        case kIdExtractIso: ExtractDiscIso(hwnd); break;
        case kIdControlsBtn: OpenControlsDialog(hwnd); break;
        case kIdPlayBtn: LaunchGame(hwnd); break;
        }
        return 0;
    case WM_CLOSE:
        SaveDisplaySettings();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerPadPoll);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&icc);

    exeDir = GetExeDir();
    discDir = exeDir.parent_path() / L"work" / L"ben10-disc";
    iniFilePath = exeDir / L"ben10-settings.ini";
    LoadAllSettings();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"Ben10LauncherWnd";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Ben 10: Alien Force - PC Recompile Launcher",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                CW_USEDEFAULT, CW_USEDEFAULT, 568, 404,
                                nullptr, nullptr, hInst, nullptr);
    ShowWindow(hwnd, nCmdShow);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return 0;
}
