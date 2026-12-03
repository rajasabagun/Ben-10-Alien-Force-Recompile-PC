#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <commctrl.h>
#include <filesystem>
#include <string>
#include <thread>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comctl32.lib")

namespace {
constexpr int kIdBackendCombo = 101;
constexpr int kIdAudioCheck = 102;
constexpr int kIdBrowseDisc = 103;
constexpr int kIdExtractDisc = 111;
constexpr int kIdPlayBtn = 104;
constexpr int kIdStatusText = 105;
constexpr int kIdDiscPathText = 106;
constexpr int kIdProgress = 107;
constexpr int kIdResolutionCombo = 108;
constexpr int kIdUnlockFps = 109;
constexpr int kIdVsync = 110;
constexpr int kIdBorderless = 112;
constexpr int kIdWidescreen = 113;
constexpr int kIdUpscale = 114;
constexpr UINT kMsgGameExited = WM_APP + 1;

HWND hBackendCombo = nullptr;
HWND hAudioCheck = nullptr;
HWND hStatusText = nullptr;
HWND hDiscPathText = nullptr;
HWND hPlayBtn = nullptr;
HWND hProgress = nullptr;
HWND hResolutionCombo = nullptr;
HWND hUnlockFps = nullptr;
HWND hVsync = nullptr;
HWND hBorderless = nullptr;
HWND hWidescreen = nullptr;
HWND hUpscale = nullptr;

std::filesystem::path exeDir;
std::filesystem::path discDir;
std::filesystem::path settingsFile;

int ReadSetting(const wchar_t* key, int fallback) {
    return GetPrivateProfileIntW(L"Settings", key, fallback, settingsFile.c_str());
}
void WriteSetting(const wchar_t* key, int value) {
    wchar_t text[16]{}; swprintf_s(text, L"%d", value);
    WritePrivateProfileStringW(L"Settings", key, text, settingsFile.c_str());
}
void LoadSettings() {
    SendMessageW(hBackendCombo, CB_SETCURSEL, ReadSetting(L"Backend", 1), 0);
    SendMessageW(hResolutionCombo, CB_SETCURSEL, ReadSetting(L"Resolution", 0), 0);
    SendMessageW(hUpscale, CB_SETCURSEL, ReadSetting(L"Upscale", 0), 0);
    SendMessageW(hAudioCheck, BM_SETCHECK, ReadSetting(L"Audio", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(hUnlockFps, BM_SETCHECK, ReadSetting(L"UnlockFps", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(hVsync, BM_SETCHECK, ReadSetting(L"Vsync", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(hBorderless, BM_SETCHECK, ReadSetting(L"Borderless", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(hWidescreen, BM_SETCHECK, ReadSetting(L"Widescreen", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
}
void SaveSettings() {
    WriteSetting(L"Backend", static_cast<int>(SendMessageW(hBackendCombo, CB_GETCURSEL, 0, 0)));
    WriteSetting(L"Resolution", static_cast<int>(SendMessageW(hResolutionCombo, CB_GETCURSEL, 0, 0)));
    WriteSetting(L"Upscale", static_cast<int>(SendMessageW(hUpscale, CB_GETCURSEL, 0, 0)));
    WriteSetting(L"Audio", SendMessageW(hAudioCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
    WriteSetting(L"UnlockFps", SendMessageW(hUnlockFps, BM_GETCHECK, 0, 0) == BST_CHECKED);
    WriteSetting(L"Vsync", SendMessageW(hVsync, BM_GETCHECK, 0, 0) == BST_CHECKED);
    WriteSetting(L"Borderless", SendMessageW(hBorderless, BM_GETCHECK, 0, 0) == BST_CHECKED);
    WriteSetting(L"Widescreen", SendMessageW(hWidescreen, BM_GETCHECK, 0, 0) == BST_CHECKED);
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

void UpdateDiscStatus() {
    if (IsValidDiscDir(discDir)) {
        SetWindowTextW(hStatusText, L"Status Disc: SIAP (RWTEG9 ditemukan)");
        EnableWindow(hPlayBtn, TRUE);
    } else {
        SetWindowTextW(hStatusText, L"Status Disc: BELUM ADA - Ekstrak ISO RWTEG9 lalu pilih folder");
        EnableWindow(hPlayBtn, FALSE);
    }
    SetWindowTextW(hDiscPathText, discDir.c_str());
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
                    UpdateDiscStatus();
                }
                item->Release();
            }
        }
        dlg->Release();
    }
}

void ExtractDiscImage(HWND owner) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg)))) return;
    COMDLG_FILTERSPEC filters[] = {
        {L"Wii disc images", L"*.iso;*.wbfs;*.rvz"},
        {L"All files", L"*.*"}
    };
    dlg->SetFileTypes(2, filters);
    dlg->SetTitle(L"Select your legally owned Ben 10 ISO, WBFS, or RVZ");
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        PWSTR path = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            const auto image = std::filesystem::path(path);
            const auto tool = exeDir.parent_path() / L"work" / L"nodtool.exe";
            discDir = exeDir.parent_path() / L"work" / L"ben10-disc";
            std::filesystem::create_directories(discDir);
            if (!std::filesystem::exists(tool)) {
                MessageBoxW(owner, L"work\\nodtool.exe is missing. Download the project tools or extract the disc with Dolphin.", L"Extraction tool missing", MB_ICONERROR);
            } else {
                SetWindowTextW(hStatusText, L"Extracting disc... please wait");
                EnableWindow(hPlayBtn, FALSE);
                std::wstring cmd = L"\"" + tool.wstring() + L"\" extract \"" + image.wstring() + L"\" \"" + discDir.wstring() + L"\"";
                STARTUPINFOW si{}; si.cb = sizeof(si); PROCESS_INFORMATION pi{};
                if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, tool.parent_path().c_str(), &si, &pi)) {
                    WaitForSingleObject(pi.hProcess, INFINITE);
                    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
                    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
                    if (code != 0) MessageBoxW(owner, L"Disc extraction failed. Verify the image is a Ben 10 Alien Force RWTEG9 disc.", L"Extraction failed", MB_ICONERROR);
                } else {
                    MessageBoxW(owner, L"Could not start nodtool.exe.", L"Extraction failed", MB_ICONERROR);
                }
                UpdateDiscStatus();
            }
            CoTaskMemFree(path);
        }
        if (item) item->Release();
    }
    dlg->Release();
}

void LaunchGame(HWND owner) {
    SaveSettings();
    const auto bootExe = exeDir / L"ben10-boot.exe";
    const auto auroraDll = exeDir / L"aurora-probe" / L"ben10-aurora.dll";
    const auto cacheDir = exeDir.parent_path() / L"work" / L"ben10-aurora-cache";
    const auto coefFile = exeDir / L"dsp_coef.bin";

    if (!std::filesystem::exists(bootExe)) {
        MessageBoxW(owner, L"ben10-boot.exe tidak ditemukan di folder outputs.", L"Error", MB_ICONERROR);
        return;
    }
    if (!std::filesystem::exists(coefFile)) {
        MessageBoxW(owner, L"dsp_coef.bin is missing. Reinstall the complete release package.", L"Runtime file missing", MB_ICONERROR);
        return;
    }

    int sel = static_cast<int>(SendMessageW(hBackendCombo, CB_GETCURSEL, 0, 0));
    const wchar_t* backend = (sel == 1) ? L"D3D12" : (sel == 2) ? L"D3D11" : L"VULKAN";
    bool audioOn = (SendMessageW(hAudioCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
    const int resolutionSel = static_cast<int>(SendMessageW(hResolutionCombo, CB_GETCURSEL, 0, 0));
    const wchar_t* width = resolutionSel == 1 ? L"1280" : resolutionSel == 2 ? L"1920" : resolutionSel == 3 ? L"2560" : L"640";
    const wchar_t* height = resolutionSel == 1 ? L"720" : resolutionSel == 2 ? L"1080" : resolutionSel == 3 ? L"1440" : L"480";

    SetEnvironmentVariableW(L"BEN10_BACKEND", backend);
    SetEnvironmentVariableW(L"BEN10_AUDIO", audioOn ? L"1" : L"0");
    SetEnvironmentVariableW(L"BEN10_WIDTH", width);
    SetEnvironmentVariableW(L"BEN10_HEIGHT", height);
    SetEnvironmentVariableW(L"BEN10_UNLOCK_FPS", SendMessageW(hUnlockFps, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"1" : L"0");
    SetEnvironmentVariableW(L"BEN10_VSYNC", SendMessageW(hVsync, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"1" : L"0");
    SetEnvironmentVariableW(L"BEN10_BORDERLESS", SendMessageW(hBorderless, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"1" : L"0");
    SetEnvironmentVariableW(L"BEN10_WIDESCREEN", SendMessageW(hWidescreen, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"1" : L"0");
    const int upscaleSel = static_cast<int>(SendMessageW(hUpscale, CB_GETCURSEL, 0, 0));
    const float upscale = upscaleSel == 1 ? 1.5f : upscaleSel == 2 ? 2.f : 1.f;
    wchar_t upscaleValue[16]{}; swprintf_s(upscaleValue, L"%.1f", upscale);
    SetEnvironmentVariableW(L"BEN10_RENDER_SCALE", upscaleValue);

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

    EnableWindow(hPlayBtn, FALSE);
    SetWindowTextW(hPlayBtn, L"Game Sedang Berjalan...");
    ShowWindow(hProgress, SW_SHOW);
    SendMessageW(hProgress, PBM_SETMARQUEE, TRUE, 30);

    HANDLE hProcess = pi.hProcess;
    HANDLE hThread = pi.hThread;
    std::thread([owner, hProcess, hThread]() {
        WaitForSingleObject(hProcess, INFINITE);
        CloseHandle(hProcess);
        CloseHandle(hThread);
        PostMessageW(owner, kMsgGameExited, 0, 0);
    }).detach();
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

        makeCtrl(L"STATIC", L"Ben 10: Alien Force (Wii RWTEG9) - PC Recompile", SS_LEFT, 20, 16, 420, 20, 0);
        hStatusText = makeCtrl(L"STATIC", L"", SS_LEFT, 20, 44, 420, 20, kIdStatusText);
        hDiscPathText = makeCtrl(L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL | WS_BORDER, 20, 68, 320, 24, kIdDiscPathText);
        makeCtrl(L"BUTTON", L"Choose Folder", BS_PUSHBUTTON, 350, 68, 90, 24, kIdBrowseDisc);
        makeCtrl(L"BUTTON", L"Extract ISO/RVZ...", BS_PUSHBUTTON, 20, 96, 150, 24, kIdExtractDisc);

        makeCtrl(L"BUTTON", L"Graphics and performance", BS_GROUPBOX, 12, 116, 445, 148, 0);
        makeCtrl(L"BUTTON", L"Window and image", BS_GROUPBOX, 12, 270, 445, 65, 0);
        makeCtrl(L"STATIC", L"Backend:", SS_LEFT, 20, 142, 60, 20, 0);
        hBackendCombo = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 80, 139, 170, 100, kIdBackendCombo);
        SendMessageW(hBackendCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Vulkan (Default)"));
        SendMessageW(hBackendCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Direct3D 12 (D3D12)"));
        SendMessageW(hBackendCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Direct3D 11 (D3D11)"));
        SendMessageW(hBackendCombo, CB_SETCURSEL, 0, 0);

        hAudioCheck = makeCtrl(L"BUTTON", L"Audio", BS_AUTOCHECKBOX, 260, 141, 70, 20, kIdAudioCheck);
        SendMessageW(hAudioCheck, BM_SETCHECK, BST_CHECKED, 0);

        makeCtrl(L"STATIC", L"Resolution:", SS_LEFT, 20, 174, 75, 20, 0);
        hResolutionCombo = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 100, 171, 150, 120, kIdResolutionCombo);
        for (const wchar_t* item : {L"640 x 480", L"1280 x 720", L"1920 x 1080", L"2560 x 1440"})
            SendMessageW(hResolutionCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
        SendMessageW(hResolutionCombo, CB_SETCURSEL, 0, 0);
        hUnlockFps = makeCtrl(L"BUTTON", L"60 Hz game timing", BS_AUTOCHECKBOX, 260, 174, 120, 20, kIdUnlockFps);
        hVsync = makeCtrl(L"BUTTON", L"VSync", BS_AUTOCHECKBOX, 380, 174, 70, 20, kIdVsync);
        SendMessageW(hVsync, BM_SETCHECK, BST_UNCHECKED, 0);

        hBorderless = makeCtrl(L"BUTTON", L"Borderless fullscreen", BS_AUTOCHECKBOX, 20, 290, 160, 20, kIdBorderless);
        hWidescreen = makeCtrl(L"BUTTON", L"16:9", BS_AUTOCHECKBOX, 190, 290, 70, 20, kIdWidescreen);
        makeCtrl(L"STATIC", L"Render scale:", SS_LEFT, 270, 290, 82, 20, 0);
        hUpscale = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 355, 287, 90, 90, kIdUpscale);
        for (const wchar_t* item : {L"Native", L"1.5x", L"2x"}) SendMessageW(hUpscale, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
        SendMessageW(hUpscale, CB_SETCURSEL, 0, 0);
        hPlayBtn = makeCtrl(L"BUTTON", L"Play Game", BS_DEFPUSHBUTTON, 20, 345, 420, 36, kIdPlayBtn);
        hProgress = makeCtrl(PROGRESS_CLASSW, L"", PBS_MARQUEE, 20, 385, 420, 12, kIdProgress);
        ShowWindow(hProgress, SW_HIDE);
        LoadSettings();
        UpdateDiscStatus();
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == kIdBrowseDisc) BrowseForDiscFolder(hwnd);
        if (LOWORD(wp) == kIdExtractDisc) ExtractDiscImage(hwnd);
        if (LOWORD(wp) == kIdPlayBtn) LaunchGame(hwnd);
        return 0;
    case WM_DESTROY:
        SaveSettings();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    InitCommonControls();

    exeDir = GetExeDir();
    discDir = exeDir.parent_path() / L"work" / L"ben10-disc";
    settingsFile = exeDir / L"Ben10-Launcher.ini";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"Ben10LauncherWnd";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Ben 10: Alien Force Launcher",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                CW_USEDEFAULT, CW_USEDEFAULT, 475, 425,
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
