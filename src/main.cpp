#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audiopolicy.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <winhttp.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "winhttp.lib")

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

namespace {

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT WM_AUDIO_DEVICE_CHANGED = WM_APP + 2;
constexpr UINT WM_AUDIO_SESSION_CREATED = WM_APP + 3;
constexpr UINT WM_SHOW_EXISTING_FLYOUT = WM_APP + 4;
constexpr UINT WM_UPDATE_CHECK_DONE = WM_APP + 5;
constexpr UINT WM_UPDATE_DOWNLOAD_DONE = WM_APP + 6;
constexpr UINT TRAY_ICON_ID = 1001;
constexpr UINT IDI_APP_ICON = 101;

constexpr UINT ID_MENU_STARTUP = 2002;
constexpr UINT ID_MENU_EXIT = 2003;
constexpr UINT ID_MENU_UPDATE = 2004;
constexpr UINT ID_MENU_VIZ_OFF = 2100;
constexpr UINT ID_MENU_VIZ_HORIZON = 2101;
constexpr UINT ID_MENU_VIZ_TRACK = 2102;
constexpr UINT ID_MENU_VIZ_HALO = 2103;

enum VizMode : int {
    VIZ_OFF = 0,
    VIZ_HORIZON = 1,
    VIZ_TRACK_GLOW = 2,
    VIZ_THUMB_HALO = 3
};

constexpr UINT_PTR TIMER_UI_ANIM = 1;
constexpr UINT_PTR TIMER_HOVER_TIP = 2;
constexpr UINT_PTR TIMER_FLY_WIN = 3;
constexpr UINT_PTR TIMER_NOTICE_WIN = 4;

constexpr int SNAP_THRESHOLD = 3;
constexpr BYTE FLYOUT_MAX_ALPHA = 240; // ~94% subtle translucency
constexpr ULONGLONG ACTIVATE_GUARD_MS = 250;
constexpr size_t VIZ_BANDS = 20;

// Logical (96 DPI) flyout dimensions
constexpr int FLYOUT_W = 360;
constexpr int FLYOUT_H = 114;
constexpr int PAD_X = 18;
constexpr int TRACK_Y = 78;
constexpr int TRACK_H = 14;
constexpr int THUMB_R = 9;

// Startup notice popup dimensions
constexpr int NOTICE_W = 330;
constexpr int NOTICE_H = 136;
constexpr int OK_BTN_W = 76;
constexpr int OK_BTN_H = 28;

// Headphone icon hit box (top-left)
constexpr int HP_X = PAD_X - 4;
constexpr int HP_Y = 12;
constexpr int HP_SIZE = 26;

// Test button logical rect (top-right of flyout)
constexpr int BTN_W = 54;
constexpr int BTN_H = 22;
constexpr int BTN_X = FLYOUT_W - PAD_X - BTN_W;
constexpr int BTN_Y = 14;

const wchar_t* kAppName = L"SoundBalance";
const wchar_t* kAppVersion = L"1.1.0";
const wchar_t* kGithubOwner = L"tyrooooooo";
const wchar_t* kGithubRepo = L"SoundBalance";
const wchar_t* kReleasesFallbackUrl = L"https://github.com/tyrooooooo/SoundBalance/releases/latest";
const wchar_t* kRunRegPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kFlyoutClass = L"SoundBalanceFlyoutWnd";
const wchar_t* kHostClass = L"SoundBalanceHostWnd";
const wchar_t* kTipClass = L"SoundBalanceTipWnd";
const wchar_t* kNoticeClass = L"SoundBalanceNoticeWnd";
const wchar_t* kSetupClass = L"SoundBalanceSetupWnd";
const wchar_t* kAppRegPath = L"Software\\SoundBalance";

constexpr GUID kSubFormatFloat = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
constexpr GUID kSubFormatPcm   = { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

class DeviceNotificationClient;
class SessionNotificationClient;

struct AppState {
    HINSTANCE hInst = nullptr;
    HWND hostHwnd = nullptr;
    HWND flyoutHwnd = nullptr;
    HWND tipHwnd = nullptr;
    HWND noticeHwnd = nullptr;
    HICON trayIcon = nullptr;
    HICON trayIconBypassed = nullptr;
    ULONG_PTR gdiplusToken = 0;

    IMMDeviceEnumerator* enumerator = nullptr;
    DeviceNotificationClient* notifyClient = nullptr;
    IAudioSessionManager2* sessionMgr = nullptr;
    SessionNotificationClient* sessionNotify = nullptr;

    std::wstring currentDeviceId;
    std::wstring currentDeviceName = L"Connected audio";
    int balance = 0; // -100 (Left) .. 0 (Center) .. +100 (Right)
    bool bypassed = false;
    int vizMode = VIZ_OFF;

    // Smooth UI animation state
    float visualBalance = 0.0f;
    float thumbHoverAnim = 0.0f;
    float testHoverAnim = 0.0f;
    float bypassVisual = 0.0f;
    float slashProgress = 0.0f;
    bool hpAnimating = false;
    ULONGLONG hpAnimStartTick = 0;

    // Live audio visualizer state (captured via WASAPI loopback while flyout is open)
    std::atomic<bool> vizRunning{ false };
    std::thread vizThread;
    float vizTargetLeft = 0.0f;
    float vizTargetRight = 0.0f;
    float vizTargetOverall = 0.0f;
    std::array<float, VIZ_BANDS> vizTargetBands{};
    float vizLeft = 0.0f;
    float vizRight = 0.0f;
    float vizOverall = 0.0f;
    std::array<float, VIZ_BANDS> vizBands{};

    // Hover states
    bool hpHovered = false;
    bool sliderHovered = false;
    bool testHovered = false;
    bool trackingMouseLeave = false;

    // Flyout open/close glide state
    bool flyClosing = false;
    int flyTargetX = 0;
    int flyTargetY = 0;
    int flyTargetW = FLYOUT_W;
    int flyTargetH = FLYOUT_H;
    int flyGlideOffset = 10;
    BYTE flyAlpha = 0;
    ULONGLONG flyWinAnimStart = 0;

    // Startup notice fade/glide state
    bool noticeClosing = false;
    int noticeTargetX = 0;
    int noticeTargetY = 0;
    int noticeTargetW = NOTICE_W;
    int noticeTargetH = NOTICE_H;
    int noticeGlideOffset = 8;
    ULONGLONG noticeAnimStart = 0;

    bool isDraggingSlider = false;
    int soloSide = 0; // 0 = off, -1 = solo Left, +1 = solo Right
    bool isMovingWindow = false;
    POINT moveStartCursor{};
    POINT moveStartWinPos{};
    ULONGLONG lastHideTick = 0;

    std::atomic<bool> testPlaying{ false };
    std::thread testThread;

    // GitHub release update check state
    bool updateAvailable = false;
    std::wstring latestVersion;
    std::wstring latestReleaseUrl = kReleasesFallbackUrl;
    std::wstring latestDownloadUrl;
    std::atomic<bool> updateCheckInFlight{ false };
    std::atomic<bool> updateDownloadInFlight{ false };
    std::atomic<bool> shuttingDown{ false };

    std::map<std::wstring, int> deviceBalances;
    std::mutex stateMutex;
};

AppState g_app;

// -----------------------------------------------------------------------------
// UTF-8 / UTF-16 helpers & JSON persistence (%APPDATA%\SoundBalance\settings.json)
// -----------------------------------------------------------------------------
std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), len, nullptr, nullptr);
    return s;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), len);
    return w;
}

std::string EscapeJson(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char c : in) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else out += c;
    }
    return out;
}

std::wstring GetSettingsPath() {
    wchar_t* appData = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
        dir = std::wstring(appData) + L"\\SoundBalance";
        CoTaskMemFree(appData);
    } else {
        dir = L".";
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\settings.json";
}

void LoadSettings() {
    std::ifstream ifs(GetSettingsPath(), std::ios::in);
    if (!ifs.is_open()) return;

    std::stringstream buf;
    buf << ifs.rdbuf();
    std::string content = buf.str();

    std::lock_guard<std::mutex> lock(g_app.stateMutex);
    g_app.deviceBalances.clear();

    size_t vpos = content.find("\"viz_mode\"");
    if (vpos != std::string::npos) {
        size_t colon = content.find(':', vpos);
        if (colon != std::string::npos) {
            size_t p = colon + 1;
            while (p < content.size() && (content[p] == ' ' || content[p] == '\t')) ++p;
            if (p < content.size() && content[p] >= '0' && content[p] <= '3') {
                g_app.vizMode = content[p] - '0';
            }
        }
    }

    size_t pos = content.find("\"devices\"");
    if (pos == std::string::npos) return;
    pos = content.find('{', pos);
    if (pos == std::string::npos) return;
    ++pos;

    while (pos < content.size()) {
        while (pos < content.size() && (content[pos] == ' ' || content[pos] == '\n' || content[pos] == '\r' || content[pos] == '\t' || content[pos] == ',')) {
            ++pos;
        }
        if (pos >= content.size() || content[pos] == '}') break;
        if (content[pos] != '"') break;
        ++pos;

        std::string key;
        while (pos < content.size() && content[pos] != '"') {
            if (content[pos] == '\\' && pos + 1 < content.size()) {
                ++pos;
            }
            key += content[pos++];
        }
        if (pos >= content.size()) break;
        ++pos;

        pos = content.find(':', pos);
        if (pos == std::string::npos) break;
        ++pos;

        while (pos < content.size() && (content[pos] == ' ' || content[pos] == '\t')) ++pos;
        size_t endNum = pos;
        if (endNum < content.size() && (content[endNum] == '-' || content[endNum] == '+')) ++endNum;
        while (endNum < content.size() && content[endNum] >= '0' && content[endNum] <= '9') ++endNum;

        if (endNum > pos) {
            int val = std::clamp(std::stoi(content.substr(pos, endNum - pos)), -100, 100);
            g_app.deviceBalances[Utf8ToWide(key)] = val;
            pos = endNum;
        } else {
            break;
        }
    }
}

void SaveSettings() {
    std::map<std::wstring, int> snapshot;
    int vizMode = VIZ_OFF;
    {
        std::lock_guard<std::mutex> lock(g_app.stateMutex);
        snapshot = g_app.deviceBalances;
        vizMode = g_app.vizMode;
    }

    std::ofstream ofs(GetSettingsPath(), std::ios::out | std::ios::trunc);
    if (!ofs.is_open()) return;

    ofs << "{\n  \"viz_mode\": " << vizMode << ",\n  \"devices\": {\n";
    size_t idx = 0;
    for (const auto& [devId, bal] : snapshot) {
        ofs << "    \"" << EscapeJson(WideToUtf8(devId)) << "\": " << bal;
        if (++idx < snapshot.size()) ofs << ",";
        ofs << "\n";
    }
    ofs << "  }\n}\n";
}

// -----------------------------------------------------------------------------
// Windows Startup (HKCU\Software\Microsoft\Windows\CurrentVersion\Run)
// -----------------------------------------------------------------------------
bool IsStartupEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    LSTATUS res = RegQueryValueExW(hKey, kAppName, nullptr, &type, nullptr, &size);
    RegCloseKey(hKey);
    return (res == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > 0);
}

void SetStartupEnabled(bool enable, const std::wstring& overrideExePath = L"") {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return;
    }
    if (enable) {
        std::wstring target = overrideExePath;
        if (target.empty()) {
            wchar_t exePath[MAX_PATH] = {};
            GetModuleFileNameW(nullptr, exePath, MAX_PATH);
            target = exePath;
        }
        std::wstring quoted = std::wstring(L"\"") + target + L"\" --startup";
        RegSetValueExW(hKey, kAppName, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(quoted.c_str()),
                       static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(hKey, kAppName);
    }
    RegCloseKey(hKey);
}

void SelfHealStartupPath() {
    if (IsStartupEnabled()) {
        SetStartupEnabled(true);
    }
}

// -----------------------------------------------------------------------------
// Windows Core Audio Session Channel Balance
// -----------------------------------------------------------------------------
class SessionNotificationClient final : public IAudioSessionNotification {
public:
    explicit SessionNotificationClient(HWND hostHwnd) : m_ref(1), m_hostHwnd(hostHwnd) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_ref); }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = InterlockedDecrement(&m_ref);
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, VOID** ppvInterface) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioSessionNotification)) {
            *ppvInterface = static_cast<IAudioSessionNotification*>(this);
            AddRef();
            return S_OK;
        }
        *ppvInterface = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnSessionCreated(IAudioSessionControl*) override {
        if (m_hostHwnd) {
            PostMessageW(m_hostHwnd, WM_AUDIO_SESSION_CREATED, 0, 0);
        }
        return S_OK;
    }

private:
    LONG m_ref;
    HWND m_hostHwnd;
};

bool GetDefaultEndpoint(IMMDevice** outDevice) {
    *outDevice = nullptr;
    if (!g_app.enumerator) return false;
    return SUCCEEDED(g_app.enumerator->GetDefaultAudioEndpoint(eRender, eConsole, outDevice)) && (*outDevice != nullptr);
}

std::wstring GetDeviceId(IMMDevice* device) {
    LPWSTR id = nullptr;
    std::wstring result;
    if (SUCCEEDED(device->GetId(&id)) && id) {
        result = id;
        CoTaskMemFree(id);
    }
    return result;
}

std::wstring GetDeviceFriendlyName(IMMDevice* device) {
    IPropertyStore* props = nullptr;
    std::wstring name = L"Connected audio";
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props)) && props) {
        PROPVARIANT varName;
        PropVariantInit(&varName);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName)) && varName.vt == VT_LPWSTR && varName.pwszVal) {
            name = varName.pwszVal;
        }
        PropVariantClear(&varName);
        props->Release();
    }
    return name;
}

void ReleaseSessionManager() {
    if (g_app.sessionMgr) {
        if (g_app.sessionNotify) {
            g_app.sessionMgr->UnregisterSessionNotification(g_app.sessionNotify);
            g_app.sessionNotify->Release();
            g_app.sessionNotify = nullptr;
        }
        g_app.sessionMgr->Release();
        g_app.sessionMgr = nullptr;
    }
}

void AttachSessionManager(IMMDevice* device) {
    ReleaseSessionManager();
    if (!device) return;

    if (SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&g_app.sessionMgr))) && g_app.sessionMgr) {
        g_app.sessionNotify = new SessionNotificationClient(g_app.hostHwnd);
        g_app.sessionMgr->RegisterSessionNotification(g_app.sessionNotify);
    }
}

void ApplyBalanceToAllSessions(int effectiveBalance) {
    if (g_app.shuttingDown.load()) {
        effectiveBalance = 0;
    }
    float leftScale = 1.0f;
    float rightScale = 1.0f;
    if (effectiveBalance < 0) {
        rightScale = std::clamp(1.0f + (static_cast<float>(effectiveBalance) / 100.0f), 0.0f, 1.0f);
    } else if (effectiveBalance > 0) {
        leftScale = std::clamp(1.0f - (static_cast<float>(effectiveBalance) / 100.0f), 0.0f, 1.0f);
    }

    if (!g_app.sessionMgr) {
        IMMDevice* dev = nullptr;
        if (GetDefaultEndpoint(&dev)) {
            AttachSessionManager(dev);
            dev->Release();
        }
    }
    if (!g_app.sessionMgr) return;

    IAudioSessionEnumerator* sessionEnum = nullptr;
    if (SUCCEEDED(g_app.sessionMgr->GetSessionEnumerator(&sessionEnum)) && sessionEnum) {
        int count = 0;
        if (SUCCEEDED(sessionEnum->GetCount(&count))) {
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* ctrl = nullptr;
                if (SUCCEEDED(sessionEnum->GetSession(i, &ctrl)) && ctrl) {
                    IChannelAudioVolume* chanVol = nullptr;
                    if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IChannelAudioVolume), reinterpret_cast<void**>(&chanVol))) && chanVol) {
                        UINT chCount = 0;
                        if (SUCCEEDED(chanVol->GetChannelCount(&chCount)) && chCount >= 2) {
                            chanVol->SetChannelVolume(0, leftScale, nullptr);
                            chanVol->SetChannelVolume(1, rightScale, nullptr);
                        }
                        chanVol->Release();
                    }
                    ctrl->Release();
                }
            }
        }
        sessionEnum->Release();
    }
}

int GetEffectiveBalance() {
    if (g_app.shuttingDown.load()) return 0;
    std::lock_guard<std::mutex> lock(g_app.stateMutex);
    return g_app.bypassed ? 0 : g_app.balance;
}

void ResetAllActiveEndpointsToCenter() {
    // First reset cached session manager if present
    ApplyBalanceToAllSessions(0);

    if (!g_app.enumerator) return;

    IMMDeviceCollection* collection = nullptr;
    if (FAILED(g_app.enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) || !collection) {
        return;
    }

    UINT devCount = 0;
    if (SUCCEEDED(collection->GetCount(&devCount))) {
        for (UINT d = 0; d < devCount; ++d) {
            IMMDevice* dev = nullptr;
            if (SUCCEEDED(collection->Item(d, &dev)) && dev) {
                IAudioSessionManager2* mgr = nullptr;
                if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&mgr))) && mgr) {
                    IAudioSessionEnumerator* sEnum = nullptr;
                    if (SUCCEEDED(mgr->GetSessionEnumerator(&sEnum)) && sEnum) {
                        int sCount = 0;
                        if (SUCCEEDED(sEnum->GetCount(&sCount))) {
                            for (int i = 0; i < sCount; ++i) {
                                IAudioSessionControl* ctrl = nullptr;
                                if (SUCCEEDED(sEnum->GetSession(i, &ctrl)) && ctrl) {
                                    IChannelAudioVolume* chanVol = nullptr;
                                    if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IChannelAudioVolume), reinterpret_cast<void**>(&chanVol))) && chanVol) {
                                        UINT chCount = 0;
                                        if (SUCCEEDED(chanVol->GetChannelCount(&chCount)) && chCount > 0) {
                                            for (UINT c = 0; c < chCount; ++c) {
                                                chanVol->SetChannelVolume(c, 1.0f, nullptr);
                                            }
                                        }
                                        chanVol->Release();
                                    }
                                    ctrl->Release();
                                }
                            }
                        }
                        sEnum->Release();
                    }
                    mgr->Release();
                }
                dev->Release();
            }
        }
    }
    collection->Release();
}

void EnsureUiAnimTimer() {
    if (g_app.flyoutHwnd) {
        SetTimer(g_app.flyoutHwnd, TIMER_UI_ANIM, 16, nullptr);
    }
}

// -----------------------------------------------------------------------------
// WASAPI Loopback Live Audio Capture (runs ONLY while flyout is open & viz != Off)
// -----------------------------------------------------------------------------
void StopVizCapture() {
    g_app.vizRunning.store(false);
    if (g_app.vizThread.joinable()) {
        g_app.vizThread.join();
    }
    std::lock_guard<std::mutex> lock(g_app.stateMutex);
    g_app.vizTargetLeft = 0.0f;
    g_app.vizTargetRight = 0.0f;
    g_app.vizTargetOverall = 0.0f;
    g_app.vizTargetBands.fill(0.0f);
    g_app.vizLeft = 0.0f;
    g_app.vizRight = 0.0f;
    g_app.vizOverall = 0.0f;
    g_app.vizBands.fill(0.0f);
}

void StartVizCapture() {
    StopVizCapture();
    int mode = VIZ_OFF;
    {
        std::lock_guard<std::mutex> lock(g_app.stateMutex);
        mode = g_app.vizMode;
    }
    if (mode == VIZ_OFF) return;

    g_app.vizRunning.store(true);
    EnsureUiAnimTimer();

    g_app.vizThread = std::thread([]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);

        IMMDeviceEnumerator* enumr = nullptr;
        IMMDevice* dev = nullptr;
        IAudioClient* audioClient = nullptr;
        IAudioCaptureClient* captureClient = nullptr;
        WAVEFORMATEX* pwfx = nullptr;

        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumr))) &&
            SUCCEEDED(enumr->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) &&
            SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&audioClient))) &&
            SUCCEEDED(audioClient->GetMixFormat(&pwfx)) && pwfx) {

            if (SUCCEEDED(audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 400000, 0, pwfx, nullptr)) &&
                SUCCEEDED(audioClient->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&captureClient)))) {

                bool isFloat = (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
                bool isPcm16 = (pwfx->wFormatTag == WAVE_FORMAT_PCM && pwfx->wBitsPerSample == 16);
                if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->cbSize >= 22) {
                    auto* ext = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(pwfx);
                    if (IsEqualGUID(ext->SubFormat, kSubFormatFloat)) isFloat = true;
                    else if (IsEqualGUID(ext->SubFormat, kSubFormatPcm) && pwfx->wBitsPerSample == 16) isPcm16 = true;
                }

                if (SUCCEEDED(audioClient->Start())) {
                    while (g_app.vizRunning.load()) {
                        UINT32 packetLen = 0;
                        if (FAILED(captureClient->GetNextPacketSize(&packetLen))) break;

                        float peakL = 0.0f;
                        float peakR = 0.0f;
                        std::array<float, VIZ_BANDS> bands{};
                        bool gotAudio = false;

                        while (packetLen > 0 && g_app.vizRunning.load()) {
                            BYTE* data = nullptr;
                            UINT32 numFrames = 0;
                            DWORD flags = 0;
                            if (FAILED(captureClient->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr))) break;

                            if (numFrames > 0 && data && !(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                                gotAudio = true;
                                UINT32 ch = pwfx->nChannels;
                                for (UINT32 i = 0; i < numFrames; ++i) {
                                    float sL = 0.0f;
                                    float sR = 0.0f;
                                    if (isFloat) {
                                        auto* fb = reinterpret_cast<float*>(data);
                                        sL = std::abs(fb[i * ch]);
                                        sR = (ch >= 2) ? std::abs(fb[i * ch + 1]) : sL;
                                    } else if (isPcm16) {
                                        auto* ib = reinterpret_cast<int16_t*>(data);
                                        sL = std::abs(static_cast<float>(ib[i * ch]) / 32768.0f);
                                        sR = (ch >= 2) ? std::abs(static_cast<float>(ib[i * ch + 1]) / 32768.0f) : sL;
                                    }
                                    if (sL > peakL) peakL = sL;
                                    if (sR > peakR) peakR = sR;
                                    size_t bIdx = (static_cast<size_t>(i) * VIZ_BANDS) / (std::max)(1u, numFrames);
                                    if (bIdx >= VIZ_BANDS) bIdx = VIZ_BANDS - 1;
                                    float mono = 0.5f * (sL + sR);
                                    if (mono > bands[bIdx]) bands[bIdx] = mono;
                                }
                            }
                            captureClient->ReleaseBuffer(numFrames);
                            if (FAILED(captureClient->GetNextPacketSize(&packetLen))) break;
                        }

                        {
                            std::lock_guard<std::mutex> lock(g_app.stateMutex);
                            if (gotAudio) {
                                auto shape = [](float x) {
                                    return std::clamp(std::pow(x, 0.6f) * 1.15f, 0.0f, 1.0f);
                                };
                                g_app.vizTargetLeft = shape(peakL);
                                g_app.vizTargetRight = shape(peakR);
                                g_app.vizTargetOverall = shape(0.5f * (peakL + peakR));
                                for (size_t b = 0; b < VIZ_BANDS; ++b) {
                                    g_app.vizTargetBands[b] = shape(bands[b]);
                                }
                            } else {
                                g_app.vizTargetLeft *= 0.7f;
                                g_app.vizTargetRight *= 0.7f;
                                g_app.vizTargetOverall *= 0.7f;
                                for (size_t b = 0; b < VIZ_BANDS; ++b) g_app.vizTargetBands[b] *= 0.7f;
                            }
                        }
                        Sleep(16);
                    }
                    audioClient->Stop();
                }
            }
        }

        if (pwfx) CoTaskMemFree(pwfx);
        if (captureClient) captureClient->Release();
        if (audioClient) audioClient->Release();
        if (dev) dev->Release();
        if (enumr) enumr->Release();
        CoUninitialize();
    });
}

// -----------------------------------------------------------------------------
// Built-in Mono Pink-Noise Calibration Tone (WASAPI Shared Render)
// -----------------------------------------------------------------------------
void StopTestTone() {
    g_app.testPlaying.store(false);
    if (g_app.testThread.joinable()) {
        g_app.testThread.join();
    }
    if (g_app.flyoutHwnd && IsWindowVisible(g_app.flyoutHwnd)) {
        InvalidateRect(g_app.flyoutHwnd, nullptr, FALSE);
    }
}

void StartTestTone() {
    StopTestTone();
    g_app.testPlaying.store(true);
    EnsureUiAnimTimer();

    g_app.testThread = std::thread([]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);

        IMMDeviceEnumerator* enumr = nullptr;
        IMMDevice* dev = nullptr;
        IAudioClient* audioClient = nullptr;
        IAudioRenderClient* renderClient = nullptr;
        WAVEFORMATEX* pwfx = nullptr;

        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumr))) &&
            SUCCEEDED(enumr->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) &&
            SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&audioClient))) &&
            SUCCEEDED(audioClient->GetMixFormat(&pwfx)) && pwfx) {

            REFERENCE_TIME hnsRequestedDuration = 1000000;
            if (SUCCEEDED(audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, hnsRequestedDuration, 0, pwfx, nullptr)) &&
                SUCCEEDED(audioClient->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&renderClient)))) {

                UINT32 bufferFrames = 0;
                audioClient->GetBufferSize(&bufferFrames);

                bool isFloat = (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
                bool isPcm16 = (pwfx->wFormatTag == WAVE_FORMAT_PCM && pwfx->wBitsPerSample == 16);
                if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->cbSize >= 22) {
                    auto* ext = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(pwfx);
                    if (IsEqualGUID(ext->SubFormat, kSubFormatFloat)) isFloat = true;
                    else if (IsEqualGUID(ext->SubFormat, kSubFormatPcm) && pwfx->wBitsPerSample == 16) isPcm16 = true;
                }

                double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
                uint32_t rng = 0x12345678u;
                double fade = 0.0;
                const double fadeStep = 1.0 / (std::max)(1.0, pwfx->nSamplesPerSec * 0.03);

                auto nextPink = [&]() -> float {
                    rng = rng * 1664525u + 1013904223u;
                    double white = (static_cast<double>(rng) / 2147483648.0) - 1.0;
                    b0 = 0.99886 * b0 + white * 0.0555179;
                    b1 = 0.99332 * b1 + white * 0.0750759;
                    b2 = 0.96900 * b2 + white * 0.1538520;
                    b3 = 0.86650 * b3 + white * 0.3104856;
                    b4 = 0.55000 * b4 + white * 0.5329522;
                    b5 = -0.7616 * b5 - white * 0.0168980;
                    double pink = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.035;
                    b6 = white * 0.115926;
                    fade = (std::min)(1.0, fade + fadeStep);
                    return static_cast<float>(std::clamp(pink * fade, -0.5, 0.5));
                };

                if (SUCCEEDED(audioClient->Start())) {
                    if (g_app.hostHwnd) {
                        PostMessageW(g_app.hostHwnd, WM_AUDIO_SESSION_CREATED, 0, 0);
                    }

                    while (g_app.testPlaying.load()) {
                        UINT32 padding = 0;
                        if (FAILED(audioClient->GetCurrentPadding(&padding))) break;
                        UINT32 avail = bufferFrames - padding;
                        if (avail > 0) {
                            BYTE* data = nullptr;
                            if (SUCCEEDED(renderClient->GetBuffer(avail, &data)) && data) {
                                UINT32 ch = pwfx->nChannels;
                                if (isFloat) {
                                    auto* fbuf = reinterpret_cast<float*>(data);
                                    for (UINT32 i = 0; i < avail; ++i) {
                                        float s = nextPink();
                                        for (UINT32 c = 0; c < ch; ++c) {
                                            fbuf[i * ch + c] = (c < 2) ? s : 0.0f;
                                        }
                                    }
                                } else if (isPcm16) {
                                    auto* ibuf = reinterpret_cast<int16_t*>(data);
                                    for (UINT32 i = 0; i < avail; ++i) {
                                        int16_t s = static_cast<int16_t>(nextPink() * 32767.0f);
                                        for (UINT32 c = 0; c < ch; ++c) {
                                            ibuf[i * ch + c] = (c < 2) ? s : 0;
                                        }
                                    }
                                }
                                renderClient->ReleaseBuffer(avail, 0);
                            }
                        }
                        Sleep(15);
                    }
                    audioClient->Stop();
                }
            }
        }

        if (pwfx) CoTaskMemFree(pwfx);
        if (renderClient) renderClient->Release();
        if (audioClient) audioClient->Release();
        if (dev) dev->Release();
        if (enumr) enumr->Release();
        CoUninitialize();
    });

    if (g_app.flyoutHwnd && IsWindowVisible(g_app.flyoutHwnd)) {
        InvalidateRect(g_app.flyoutHwnd, nullptr, FALSE);
    }
}

void SyncActiveDeviceAndApplySaved() {
    IMMDevice* device = nullptr;
    if (!GetDefaultEndpoint(&device)) {
        ReleaseSessionManager();
        std::lock_guard<std::mutex> lock(g_app.stateMutex);
        g_app.currentDeviceId.clear();
        g_app.currentDeviceName = L"No audio output";
        g_app.balance = 0;
        g_app.visualBalance = 0.0f;
        return;
    }

    std::wstring id = GetDeviceId(device);
    std::wstring name = GetDeviceFriendlyName(device);
    AttachSessionManager(device);
    device->Release();

    int targetBal = 0;
    bool isBypassed = false;
    {
        std::lock_guard<std::mutex> lock(g_app.stateMutex);
        g_app.currentDeviceId = id;
        g_app.currentDeviceName = name;
        auto it = g_app.deviceBalances.find(id);
        if (it != g_app.deviceBalances.end()) {
            targetBal = it->second;
        } else if (!id.empty()) {
            g_app.deviceBalances[id] = 0;
        }
        g_app.balance = targetBal;
        g_app.visualBalance = static_cast<float>(targetBal);
        isBypassed = g_app.bypassed;
    }

    ApplyBalanceToAllSessions(isBypassed ? 0 : targetBal);
}

class DeviceNotificationClient final : public IMMNotificationClient {
public:
    explicit DeviceNotificationClient(HWND hostHwnd) : m_ref(1), m_hostHwnd(hostHwnd) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_ref); }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = InterlockedDecrement(&m_ref);
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, VOID** ppvInterface) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *ppvInterface = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppvInterface = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole && m_hostHwnd) {
            PostMessageW(m_hostHwnd, WM_AUDIO_DEVICE_CHANGED, 0, 0);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        if (m_hostHwnd) PostMessageW(m_hostHwnd, WM_AUDIO_DEVICE_CHANGED, 0, 0);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    LONG m_ref;
    HWND m_hostHwnd;
};

// -----------------------------------------------------------------------------
// DPI, Theme, Color Lerp, Hit-Testing & GDI+ Drawing Helpers
// -----------------------------------------------------------------------------
float GetScaleForWindow(HWND hwnd) {
    UINT dpi = 96;
    if (hwnd) {
        dpi = GetDpiForWindow(hwnd);
    }
    return static_cast<float>(dpi) / 96.0f;
}

bool IsLightTheme() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = 0;
    DWORD size = sizeof(val);
    bool light = false;
    if (RegQueryValueExW(hKey, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&val), &size) == ERROR_SUCCESS) {
        light = (val != 0);
    } else if (RegQueryValueExW(hKey, L"SystemUsesLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&val), &size) == ERROR_SUCCESS) {
        light = (val != 0);
    }
    RegCloseKey(hKey);
    return light;
}

void ApplyDwmThemeToWindow(HWND hwnd) {
    if (!hwnd) return;
    BOOL darkMode = IsLightTheme() ? FALSE : TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));
}

Gdiplus::Color LerpColor(const Gdiplus::Color& a, const Gdiplus::Color& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    BYTE al = static_cast<BYTE>(std::lround(a.GetA() + (b.GetA() - a.GetA()) * t));
    BYTE r  = static_cast<BYTE>(std::lround(a.GetR() + (b.GetR() - a.GetR()) * t));
    BYTE g  = static_cast<BYTE>(std::lround(a.GetG() + (b.GetG() - a.GetG()) * t));
    BYTE bl = static_cast<BYTE>(std::lround(a.GetB() + (b.GetB() - a.GetB()) * t));
    return Gdiplus::Color(al, r, g, bl);
}

RECT GetHeadphoneHitRect(HWND hwnd) {
    float s = GetScaleForWindow(hwnd);
    return {
        static_cast<LONG>(std::lround(HP_X * s)),
        static_cast<LONG>(std::lround(HP_Y * s)),
        static_cast<LONG>(std::lround((HP_X + HP_SIZE) * s)),
        static_cast<LONG>(std::lround((HP_Y + HP_SIZE) * s))
    };
}

bool IsPointInHeadphoneIcon(HWND hwnd, int x, int y) {
    RECT r = GetHeadphoneHitRect(hwnd);
    POINT pt{ x, y };
    return PtInRect(&r, pt) != FALSE;
}

bool IsPointInTestButton(HWND hwnd, int x, int y) {
    float s = GetScaleForWindow(hwnd);
    float bx = BTN_X * s;
    float by = BTN_Y * s;
    float bw = BTN_W * s;
    float bh = BTN_H * s;
    return (x >= bx - 2 * s && x <= bx + bw + 2 * s && y >= by - 2 * s && y <= by + bh + 2 * s);
}


bool IsPointInLeftLabel(HWND hwnd, int x, int y) {
    float s = GetScaleForWindow(hwnd);
    return (x >= PAD_X * s && x <= (PAD_X + 54) * s && y >= 42 * s && y <= 66 * s);
}

bool IsPointInRightLabel(HWND hwnd, int x, int y) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    float s = GetScaleForWindow(hwnd);
    float w = static_cast<float>(rc.right - rc.left);
    return (x >= w - (PAD_X + 54) * s && x <= w - PAD_X * s && y >= 42 * s && y <= 66 * s);
}

bool IsPointInSliderTrack(HWND hwnd, int x, int y) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    float s = GetScaleForWindow(hwnd);
    float left = (PAD_X - THUMB_R) * s;
    float right = static_cast<float>(rc.right - rc.left) - (PAD_X - THUMB_R) * s;
    float top = (TRACK_Y - 10) * s;
    float bottom = (TRACK_Y + TRACK_H + 10) * s;
    return (x >= left && x <= right && y >= top && y <= bottom);
}

void ShowHoverTip() {
    if (!g_app.tipHwnd || !g_app.flyoutHwnd || !IsWindowVisible(g_app.flyoutHwnd)) return;
    float s = GetScaleForWindow(g_app.flyoutHwnd);
    int tipW = static_cast<int>(std::lround(58 * s));
    int tipH = static_cast<int>(std::lround(24 * s));

    RECT hp = GetHeadphoneHitRect(g_app.flyoutHwnd);
    POINT pt{ (hp.left + hp.right) / 2, hp.top };
    ClientToScreen(g_app.flyoutHwnd, &pt);

    int x = pt.x - tipW / 2;
    int y = pt.y - tipH - static_cast<int>(std::lround(4 * s));
    SetWindowPos(g_app.tipHwnd, HWND_TOPMOST, x, y, tipW, tipH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_app.tipHwnd, nullptr, FALSE);
}

void HideHoverTip() {
    if (g_app.flyoutHwnd) KillTimer(g_app.flyoutHwnd, TIMER_HOVER_TIP);
    if (g_app.tipHwnd && IsWindowVisible(g_app.tipHwnd)) {
        ShowWindow(g_app.tipHwnd, SW_HIDE);
    }
}


HICON CreateBypassedTrayIcon(HICON baseIcon) {
    const int sz = GetSystemMetrics(SM_CXSMICON);
    Gdiplus::Bitmap bmp(sz, sz, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        if (baseIcon) {
            HDC hdc = g.GetHDC();
            DrawIconEx(hdc, 0, 0, baseIcon, sz, sz, 0, nullptr, DI_NORMAL);
            g.ReleaseHDC(hdc);
        }

        // Subtle dark dim + crisp amber '/' slash to indicate Original (Bypassed)
        Gdiplus::SolidBrush dim(Gdiplus::Color(90, 20, 20, 20));
        g.FillEllipse(&dim, 1.0f, 1.0f, static_cast<float>(sz - 2), static_cast<float>(sz - 2));

        float pad = sz * 0.18f;
        Gdiplus::Pen halo(Gdiplus::Color(230, 24, 23, 21), (std::max)(2.4f, sz * 0.16f));
        halo.SetStartCap(Gdiplus::LineCapRound);
        halo.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLine(&halo, static_cast<float>(sz) - pad, pad, pad, static_cast<float>(sz) - pad);

        Gdiplus::Pen slash(Gdiplus::Color(255, 230, 171, 36), (std::max)(1.4f, sz * 0.09f));
        slash.SetStartCap(Gdiplus::LineCapRound);
        slash.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLine(&slash, static_cast<float>(sz) - pad, pad, pad, static_cast<float>(sz) - pad);
    }
    HICON out = nullptr;
    bmp.GetHICON(&out);
    return out;
}

void UpdateTrayIcon() {
    if (!g_app.hostHwnd) return;
    bool byp = false;
    bool hasUpd = false;
    std::wstring updVer;
    {
        std::lock_guard<std::mutex> lock(g_app.stateMutex);
        byp = g_app.bypassed;
        hasUpd = g_app.updateAvailable;
        updVer = g_app.latestVersion;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_app.hostHwnd;
    nid.uID = TRAY_ICON_ID;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.hIcon = (byp && g_app.trayIconBypassed) ? g_app.trayIconBypassed : g_app.trayIcon;
    std::wstring tip = byp ? L"Sound Balance (Off)" : L"Sound Balance";
    if (hasUpd && !updVer.empty()) {
        tip += L" - Update " + updVer + L" available";
    }
    wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

// -----------------------------------------------------------------------------
// GitHub Releases Update Checker (read-only public API, no keys required)
// -----------------------------------------------------------------------------
struct UpdateCheckResult {
    bool manual = false;
    bool success = false;
    bool hasUpdate = false;
    std::wstring latestTag;
    std::wstring releaseUrl;
    std::wstring downloadUrl;
};

struct UpdateDownloadResult {
    bool success = false;
    std::wstring tempExePath;
    std::wstring targetTag;
};

std::array<int, 3> ParseVersionParts(const std::wstring& raw) {
    std::array<int, 3> parts{ 0, 0, 0 };
    size_t i = 0;
    while (i < raw.size() && (raw[i] == L' ' || raw[i] == L'\t')) ++i;
    if (i < raw.size() && (raw[i] == L'v' || raw[i] == L'V')) ++i;

    for (int idx = 0; idx < 3 && i < raw.size(); ++idx) {
        int val = 0;
        bool hasDigit = false;
        while (i < raw.size() && raw[i] >= L'0' && raw[i] <= L'9') {
            val = val * 10 + (raw[i] - L'0');
            hasDigit = true;
            ++i;
        }
        if (!hasDigit) break;
        parts[idx] = val;
        if (i < raw.size() && raw[i] == L'.') {
            ++i;
        } else {
            break;
        }
    }
    return parts;
}

bool IsNewerVersion(const std::wstring& remoteTag, const std::wstring& currentVer) {
    auto remote = ParseVersionParts(remoteTag);
    auto current = ParseVersionParts(currentVer);
    for (size_t i = 0; i < 3; ++i) {
        if (remote[i] != current[i]) return remote[i] > current[i];
    }
    return false;
}

std::string ExtractJsonStringField(const std::string& json, const std::string& fieldName) {
    std::string key = "\"" + fieldName + "\"";
    size_t pos = json.find(key);
    if (pos == std::string::npos) return {};
    pos = json.find(':', pos + key.size());
    if (pos == std::string::npos) return {};
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
    if (pos >= json.size() || json[pos] != '"') return {};
    ++pos;

    std::string out;
    while (pos < json.size() && json[pos] != '"') {
        if (json[pos] == '\\' && pos + 1 < json.size()) {
            ++pos;
            char esc = json[pos];
            if (esc == '"' || esc == '\\' || esc == '/') out += esc;
            else if (esc == 'n') out += '\n';
            else if (esc == 'r') out += '\r';
            else if (esc == 't') out += '\t';
            else out += esc;
            ++pos;
        } else {
            out += json[pos++];
        }
    }
    return out;
}

void ShowTrayBalloon(const std::wstring& title, const std::wstring& body) {
    if (!g_app.hostHwnd) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_app.hostHwnd;
    nid.uID = TRAY_ICON_ID;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, body.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void OpenReleasesPage() {
    std::wstring url;
    {
        std::lock_guard<std::mutex> lock(g_app.stateMutex);
        url = g_app.latestReleaseUrl.empty() ? std::wstring(kReleasesFallbackUrl) : g_app.latestReleaseUrl;
    }
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void StartUpdateCheck(bool manual) {
    if (!g_app.hostHwnd) return;
    bool expected = false;
    if (!g_app.updateCheckInFlight.compare_exchange_strong(expected, true)) {
        return;
    }

    HWND hostHwnd = g_app.hostHwnd;
    std::wstring owner = kGithubOwner;
    std::wstring repo = kGithubRepo;
    std::wstring currentVer = kAppVersion;
    std::wstring fallbackUrl = kReleasesFallbackUrl;

    std::thread([hostHwnd, manual, owner, repo, currentVer, fallbackUrl]() {
        if (!manual) {
            Sleep(3500);
            if (!IsWindow(hostHwnd)) return;
        }

        auto* result = new UpdateCheckResult();
        result->manual = manual;
        result->releaseUrl = fallbackUrl;

        HINTERNET hSession = WinHttpOpen(
            L"SoundBalance-Updater/1.1",
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);
        if (!hSession) {
            hSession = WinHttpOpen(
                L"SoundBalance-Updater/1.1",
                WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS,
                0);
        }

        if (hSession) {
            WinHttpSetTimeouts(hSession, 5000, 5000, 5000, 5000);
            HINTERNET hConnect = WinHttpConnect(hSession, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
            if (hConnect) {
                std::wstring path = L"/repos/" + owner + L"/" + repo + L"/releases/latest";
                HINTERNET hRequest = WinHttpOpenRequest(
                    hConnect,
                    L"GET",
                    path.c_str(),
                    nullptr,
                    WINHTTP_NO_REFERER,
                    WINHTTP_DEFAULT_ACCEPT_TYPES,
                    WINHTTP_FLAG_SECURE);
                if (hRequest) {
                    const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
                    if (WinHttpSendRequest(hRequest, headers, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                        WinHttpReceiveResponse(hRequest, nullptr)) {

                        DWORD statusCode = 0;
                        DWORD statusSize = sizeof(statusCode);
                        if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                                WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
                            if (statusCode == 200) {
                                std::string body;
                                constexpr size_t kMaxBodyBytes = 262144;
                                DWORD avail = 0;
                                while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0 && body.size() < kMaxBodyBytes) {
                                    DWORD toRead = (std::min)(avail, static_cast<DWORD>(kMaxBodyBytes - body.size()));
                                    size_t oldSize = body.size();
                                    body.resize(oldSize + toRead);
                                    DWORD bytesRead = 0;
                                    if (!WinHttpReadData(hRequest, body.data() + oldSize, toRead, &bytesRead) || bytesRead == 0) {
                                        body.resize(oldSize);
                                        break;
                                    }
                                    body.resize(oldSize + bytesRead);
                                }

                                std::string tagUtf8 = ExtractJsonStringField(body, "tag_name");
                                if (!tagUtf8.empty()) {
                                    result->success = true;
                                    result->latestTag = Utf8ToWide(tagUtf8);
                                    result->hasUpdate = IsNewerVersion(result->latestTag, currentVer);

                                    std::string htmlUrlUtf8 = ExtractJsonStringField(body, "html_url");
                                    if (htmlUrlUtf8.rfind("https://github.com/", 0) == 0 &&
                                        htmlUrlUtf8.find("/releases/") != std::string::npos) {
                                        result->releaseUrl = Utf8ToWide(htmlUrlUtf8);
                                    }

                                    // Prefer direct SoundBalance.exe release asset URL
                                    std::string dlUrl = ExtractJsonStringField(body, "browser_download_url");
                                    if (dlUrl.rfind("https://github.com/", 0) == 0 &&
                                        dlUrl.find("SoundBalance.exe") != std::string::npos) {
                                        result->downloadUrl = Utf8ToWide(dlUrl);
                                    } else {
                                        result->downloadUrl = L"https://github.com/" + owner + L"/" + repo +
                                                              L"/releases/download/" + result->latestTag + L"/SoundBalance.exe";
                                    }
                                }
                            } else if (statusCode == 404) {
                                result->success = true;
                                result->hasUpdate = false;
                            }
                        }
                    }
                    WinHttpCloseHandle(hRequest);
                }
                WinHttpCloseHandle(hConnect);
            }
            WinHttpCloseHandle(hSession);
        }

        if (!IsWindow(hostHwnd) || !PostMessageW(hostHwnd, WM_UPDATE_CHECK_DONE, 0, reinterpret_cast<LPARAM>(result))) {
            delete result;
        }
    }).detach();
}


std::wstring GetTempUpdateExePath() {
    wchar_t tmpDir[MAX_PATH] = {};
    DWORD n = GetTempPathW(MAX_PATH, tmpDir);
    if (n == 0 || n >= MAX_PATH) return L"SoundBalance_new.exe";
    return std::wstring(tmpDir) + L"SoundBalance_new.exe";
}

bool DownloadFileViaWinHttp(const std::wstring& url, const std::wstring& destPath) {
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256] = {};
    wchar_t pathBuf[2048] = {};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;

    HINTERNET hSession = WinHttpOpen(L"SoundBalance-Updater/1.2", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        hSession = WinHttpOpen(L"SoundBalance-Updater/1.2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!hSession) return false;
    WinHttpSetTimeouts(hSession, 10000, 10000, 15000, 30000);

    bool ok = false;
    HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
    if (hConnect) {
        DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", pathBuf, nullptr,
                                                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (hRequest) {
            if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hRequest, nullptr)) {
                DWORD statusCode = 0;
                DWORD statusSize = sizeof(statusCode);
                if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                        WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) &&
                    statusCode == 200) {
                    std::ofstream ofs(destPath, std::ios::binary | std::ios::trunc);
                    if (ofs.is_open()) {
                        char buf[16384];
                        DWORD avail = 0;
                        size_t totalBytes = 0;
                        bool mzOk = false;
                        while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                            DWORD toRead = (std::min)(avail, static_cast<DWORD>(sizeof(buf)));
                            DWORD bytesRead = 0;
                            if (!WinHttpReadData(hRequest, buf, toRead, &bytesRead) || bytesRead == 0) break;
                            if (totalBytes == 0 && bytesRead >= 2 && buf[0] == 'M' && buf[1] == 'Z') {
                                mzOk = true;
                            }
                            ofs.write(buf, bytesRead);
                            totalBytes += bytesRead;
                        }
                        ofs.flush();
                        ok = ofs.good() && mzOk && totalBytes > 50000;
                    }
                }
            }
            WinHttpCloseHandle(hRequest);
        }
        WinHttpCloseHandle(hConnect);
    }
    WinHttpCloseHandle(hSession);
    if (!ok) DeleteFileW(destPath.c_str());
    return ok;
}

void StartInAppUpdateDownload() {
    if (!g_app.hostHwnd) return;
    bool expected = false;
    if (!g_app.updateDownloadInFlight.compare_exchange_strong(expected, true)) {
        return;
    }

    std::wstring dlUrl;
    std::wstring tag;
    {
        std::lock_guard<std::mutex> lock(g_app.stateMutex);
        dlUrl = g_app.latestDownloadUrl;
        tag = g_app.latestVersion;
    }
    if (dlUrl.empty()) {
        g_app.updateDownloadInFlight.store(false);
        OpenReleasesPage();
        return;
    }

    ShowTrayBalloon(L"Updating Sound Balance", L"Downloading " + tag + L"...");
    HWND hostHwnd = g_app.hostHwnd;
    std::thread([hostHwnd, dlUrl, tag]() {
        auto* res = new UpdateDownloadResult();
        res->targetTag = tag;
        res->tempExePath = GetTempUpdateExePath();
        res->success = DownloadFileViaWinHttp(dlUrl, res->tempExePath);
        if (!IsWindow(hostHwnd) || !PostMessageW(hostHwnd, WM_UPDATE_DOWNLOAD_DONE, 0, reinterpret_cast<LPARAM>(res))) {
            delete res;
        }
    }).detach();
}

HICON CreateAppTrayIcon() {
    const int sz = 32;
    Gdiplus::Bitmap bmp(sz, sz, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));

    Gdiplus::SolidBrush bgBrush(Gdiplus::Color(255, 28, 27, 25));
    g.FillEllipse(&bgBrush, 1.0f, 1.0f, 30.0f, 30.0f);
    Gdiplus::Pen ringPen(Gdiplus::Color(255, 229, 169, 34), 2.0f);
    g.DrawEllipse(&ringPen, 2.0f, 2.0f, 28.0f, 28.0f);

    HICON hIcon = nullptr;
    bmp.GetHICON(&hIcon);
    return hIcon;
}

void DrawHeadphoneGlyph(Gdiplus::Graphics& g, float cx, float cy, float size, const Gdiplus::Color& color, float slashProg, float animT, bool animating, float scale) {
    if (animating && animT > 0.0f && animT < 1.0f) {
        float r1 = (7.0f + 13.0f * animT) * scale;
        int alpha1 = static_cast<int>((1.0f - animT) * 145.0f);
        Gdiplus::Pen rip1(Gdiplus::Color(alpha1, 230, 171, 36), 1.6f * scale);
        g.DrawEllipse(&rip1, cx - r1, cy - r1, r1 * 2.0f, r1 * 2.0f);

        if (animT > 0.18f) {
            float t2 = (animT - 0.18f) / 0.82f;
            float r2 = (6.0f + 11.0f * t2) * scale;
            int alpha2 = static_cast<int>((1.0f - t2) * 90.0f);
            Gdiplus::Pen rip2(Gdiplus::Color(alpha2, 242, 240, 236), 1.1f * scale);
            g.DrawEllipse(&rip2, cx - r2, cy - r2, r2 * 2.0f, r2 * 2.0f);
        }
    }

    float iconScale = 1.0f;
    float yOffset = 0.0f;
    if (animating && animT > 0.0f && animT < 1.0f) {
        float damped = std::exp(-5.0f * animT) * std::sin(animT * 12.566f);
        iconScale = 1.0f - 0.16f * damped;
        yOffset = 1.8f * scale * std::exp(-5.0f * animT) * std::sin(animT * 6.283f);
    }

    float curSize = size * iconScale;
    float x = cx - curSize * 0.5f;
    float y = cy - curSize * 0.5f + yOffset;

    Gdiplus::Pen pen(color, curSize * 0.11f);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);

    g.DrawArc(&pen, x + curSize * 0.12f, y + curSize * 0.10f, curSize * 0.76f, curSize * 0.78f, 180.0f, 180.0f);

    float cupW = curSize * 0.22f;
    float cupH = curSize * 0.36f;
    float cupY = y + curSize * 0.48f;

    Gdiplus::GraphicsPath leftCup;
    float r = cupW * 0.4f;
    float lx = x + curSize * 0.10f;
    leftCup.AddArc(lx, cupY, r * 2, r * 2, 180, 90);
    leftCup.AddArc(lx + cupW - r * 2, cupY, r * 2, r * 2, 270, 90);
    leftCup.AddArc(lx + cupW - r * 2, cupY + cupH - r * 2, r * 2, r * 2, 0, 90);
    leftCup.AddArc(lx, cupY + cupH - r * 2, r * 2, r * 2, 90, 90);
    leftCup.CloseFigure();
    g.DrawPath(&pen, &leftCup);

    Gdiplus::GraphicsPath rightCup;
    float rx = x + curSize * 0.68f;
    rightCup.AddArc(rx, cupY, r * 2, r * 2, 180, 90);
    rightCup.AddArc(rx + cupW - r * 2, cupY, r * 2, r * 2, 270, 90);
    rightCup.AddArc(rx + cupW - r * 2, cupY + cupH - r * 2, r * 2, r * 2, 0, 90);
    rightCup.AddArc(rx, cupY + cupH - r * 2, r * 2, r * 2, 90, 90);
    rightCup.CloseFigure();
    g.DrawPath(&pen, &rightCup);

    if (slashProg > 0.01f) {
        float halfLen = (size * 0.58f) * slashProg;
        float x1 = cx + halfLen;
        float y1 = cy + yOffset - halfLen;
        float x2 = cx - halfLen;
        float y2 = cy + yOffset + halfLen;
        int alpha = static_cast<int>(std::clamp(slashProg, 0.0f, 1.0f) * 255.0f);

        Gdiplus::Pen haloPen(Gdiplus::Color(alpha, 28, 27, 25), 3.6f * scale);
        haloPen.SetStartCap(Gdiplus::LineCapRound);
        haloPen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLine(&haloPen, x1, y1, x2, y2);

        Gdiplus::Pen slashPen(Gdiplus::Color(alpha, 230, 171, 36), 2.0f * scale);
        slashPen.SetStartCap(Gdiplus::LineCapRound);
        slashPen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLine(&slashPen, x1, y1, x2, y2);
    }
}

void AddRoundedRect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

void PaintFlyout(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        float s = GetScaleForWindow(hwnd);
        bool light = IsLightTheme();

        Gdiplus::Color cBg          = light ? Gdiplus::Color(255, 246, 244, 240) : Gdiplus::Color(255, 28, 27, 25);
        Gdiplus::Color cBorder      = light ? Gdiplus::Color(255, 221, 216, 206) : Gdiplus::Color(255, 48, 45, 40);
        Gdiplus::Color cTitle       = light ? Gdiplus::Color(255, 28, 27, 25)    : Gdiplus::Color(255, 242, 240, 236);
        Gdiplus::Color cLabel       = light ? Gdiplus::Color(255, 92, 88, 82)    : Gdiplus::Color(255, 198, 194, 186);
        Gdiplus::Color cHpActive    = light ? Gdiplus::Color(255, 44, 42, 38)    : Gdiplus::Color(255, 232, 229, 224);
        Gdiplus::Color cHpBypassed  = light ? Gdiplus::Color(255, 156, 150, 140) : Gdiplus::Color(255, 145, 140, 134);
        Gdiplus::Color cTrackAct    = light ? Gdiplus::Color(255, 234, 217, 183) : Gdiplus::Color(255, 102, 74, 23);
        Gdiplus::Color cTrackByp    = light ? Gdiplus::Color(255, 224, 220, 212) : Gdiplus::Color(255, 64, 56, 42);
        Gdiplus::Color cDotAct      = light ? Gdiplus::Color(255, 181, 132, 32)  : Gdiplus::Color(255, 158, 114, 34);
        Gdiplus::Color cDotByp      = light ? Gdiplus::Color(255, 178, 173, 165) : Gdiplus::Color(255, 102, 92, 74);
        Gdiplus::Color cRingAct     = light ? Gdiplus::Color(255, 200, 138, 11)  : Gdiplus::Color(255, 230, 171, 36);
        Gdiplus::Color cRingByp     = light ? Gdiplus::Color(255, 168, 162, 152) : Gdiplus::Color(255, 130, 118, 94);
        Gdiplus::Color cReadAct     = light ? Gdiplus::Color(255, 163, 111, 8)   : Gdiplus::Color(255, 214, 173, 84);
        Gdiplus::Color cReadMuted   = light ? Gdiplus::Color(255, 120, 115, 106) : Gdiplus::Color(255, 148, 144, 136);

        Gdiplus::SolidBrush bgBrush(cBg);
        g.FillRectangle(&bgBrush, 0, 0, w, h);

        std::wstring devName;
        int bal = 0;
        int vizMode = VIZ_OFF;
        float visBal = 0.0f;
        float thumbSwell = 0.0f;
        float testHover = 0.0f;
        float bypassT = 0.0f;
        bool isBypassed = false;
        float slashProg = 0.0f;
        bool animating = false;
        ULONGLONG animStart = 0;
        float vLeft = 0.0f, vRight = 0.0f, vOverall = 0.0f;
        std::array<float, VIZ_BANDS> vBands{};
        {
            std::lock_guard<std::mutex> lock(g_app.stateMutex);
            devName = g_app.currentDeviceName;
            bal = g_app.balance;
            vizMode = g_app.vizMode;
            visBal = g_app.visualBalance;
            thumbSwell = g_app.thumbHoverAnim;
            testHover = g_app.testHoverAnim;
            bypassT = g_app.bypassVisual;
            isBypassed = g_app.bypassed;
            slashProg = g_app.slashProgress;
            animating = g_app.hpAnimating;
            animStart = g_app.hpAnimStartTick;
            vLeft = g_app.vizLeft;
            vRight = g_app.vizRight;
            vOverall = g_app.vizOverall;
            vBands = g_app.vizBands;
        }

        float padX = PAD_X * s;

        // Viz Mode 1: Subtle Background Horizon behind the lower card
        if (vizMode == VIZ_HORIZON) {
            float areaW = static_cast<float>(w) - padX * 2.0f;
            float step = areaW / static_cast<float>(VIZ_BANDS);
            float barW = (std::max)(2.0f, step * 0.56f);
            float maxH = 38.0f * s;
            BYTE alpha = light ? 42 : 34;
            Gdiplus::Color barBase = LerpColor(cRingAct, cRingByp, bypassT);
            Gdiplus::SolidBrush barBrush(Gdiplus::Color(alpha, barBase.GetR(), barBase.GetG(), barBase.GetB()));

            for (size_t i = 0; i < VIZ_BANDS; ++i) {
                float bh = (2.0f * s) + vBands[i] * maxH;
                float bx = padX + static_cast<float>(i) * step + (step - barW) * 0.5f;
                float by = static_cast<float>(h) - bh;
                Gdiplus::GraphicsPath bp;
                float br = barW * 0.5f;
                bp.AddArc(bx, by, barW, barW, 180, 180);
                bp.AddLine(bx + barW, by + br, bx + barW, static_cast<float>(h));
                bp.AddLine(bx, static_cast<float>(h), bx, by + br);
                bp.CloseFigure();
                g.FillPath(&barBrush, &bp);
            }
        }

        Gdiplus::Pen borderPen(cBorder, 1.0f);
        g.DrawRectangle(&borderPen, 0.5f, 0.5f, static_cast<float>(w) - 1.0f, static_cast<float>(h) - 1.0f);

        float animT = 0.0f;
        if (animating) {
            animT = std::clamp(static_cast<float>(GetTickCount64() - animStart) / 360.0f, 0.0f, 1.0f);
        }

        float hpCx = padX + 9.0f * s;
        float hpCy = 25.0f * s;
        Gdiplus::Color hpColor = LerpColor(cHpActive, cHpBypassed, bypassT);
        DrawHeadphoneGlyph(g, hpCx, hpCy, 18.0f * s, hpColor, slashProg, animT, animating, s);

        Gdiplus::FontFamily fontFam(L"Segoe UI");
        Gdiplus::Font titleFont(&fontFam, 14.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush titleBrush(cTitle);
        Gdiplus::StringFormat titleFmt;
        titleFmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        titleFmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        float btnX = BTN_X * s;
        float btnY = BTN_Y * s;
        float btnW = BTN_W * s;
        float btnH = BTN_H * s;

        Gdiplus::RectF titleRect(padX + 28.0f * s, 15.0f * s, btnX - (padX + 36.0f * s), 22.0f * s);
        g.DrawString(devName.c_str(), -1, &titleFont, titleRect, &titleFmt, &titleBrush);

        bool playing = g_app.testPlaying.load();
        Gdiplus::GraphicsPath btnPath;
        AddRoundedRect(btnPath, btnX, btnY, btnW, btnH, btnH * 0.5f);

        Gdiplus::Color idleFill = light
            ? LerpColor(Gdiplus::Color(255, 234, 230, 222), Gdiplus::Color(255, 223, 218, 208), testHover)
            : LerpColor(Gdiplus::Color(255, 42, 40, 36), Gdiplus::Color(255, 58, 54, 48), testHover);
        Gdiplus::Color idleBorder = light
            ? LerpColor(Gdiplus::Color(255, 204, 198, 186), Gdiplus::Color(255, 160, 142, 104), testHover)
            : LerpColor(Gdiplus::Color(255, 72, 68, 60), Gdiplus::Color(255, 122, 108, 76), testHover);
        Gdiplus::Color activeBorder = cRingAct;
        if (playing) {
            float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(GetTickCount64()) * 0.005f);
            activeBorder = light
                ? LerpColor(Gdiplus::Color(255, 180, 124, 12), Gdiplus::Color(255, 224, 156, 18), pulse)
                : LerpColor(Gdiplus::Color(255, 185, 134, 30), Gdiplus::Color(255, 248, 205, 92), pulse);
        }

        Gdiplus::Color activeFill = light ? Gdiplus::Color(255, 245, 230, 196) : Gdiplus::Color(255, 102, 74, 23);
        Gdiplus::Color activeTxt  = light ? Gdiplus::Color(255, 138, 92, 0)    : Gdiplus::Color(255, 245, 200, 82);
        Gdiplus::Color idleTxt    = light ? Gdiplus::Color(255, 43, 41, 38)    : Gdiplus::Color(255, 214, 210, 202);

        Gdiplus::SolidBrush btnFill(playing ? activeFill : idleFill);
        g.FillPath(&btnFill, &btnPath);
        Gdiplus::Pen btnBorder(playing ? activeBorder : idleBorder, playing ? 1.4f : 1.0f);
        g.DrawPath(&btnBorder, &btnPath);

        Gdiplus::Font btnFont(&fontFam, 11.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush btnTextBrush(playing ? activeTxt : idleTxt);
        Gdiplus::StringFormat btnFmt;
        btnFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        btnFmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(playing ? L"Stop" : L"Test", -1, &btnFont, Gdiplus::RectF(btnX, btnY - 0.5f * s, btnW, btnH), &btnFmt, &btnTextBrush);

        Gdiplus::Font labelFont(&fontFam, 12.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush labelBrush(cLabel);

        Gdiplus::SolidBrush soloBrush(cRingAct);
        Gdiplus::StringFormat leftFmt;
        leftFmt.SetAlignment(Gdiplus::StringAlignmentNear);
        g.DrawString(L"Left", -1, &labelFont, Gdiplus::RectF(padX, 46.0f * s, 60.0f * s, 18.0f * s), &leftFmt, (g_app.soloSide == -1) ? &soloBrush : &labelBrush);

        int leftPct = (bal > 0) ? (100 - bal) : 100;
        int rightPct = (bal < 0) ? (100 + bal) : 100;
        std::wstring readout;
        if (g_app.soloSide == -1) {
            readout = L"Solo Left";
        } else if (g_app.soloSide == 1) {
            readout = L"Solo Right";
        } else if (isBypassed) {
            readout = L"Off";
        } else if (bal == 0) {
            readout = L"Center";
        } else {
            readout = L"L " + std::to_wstring(leftPct) + L"% \u00B7 R " + std::to_wstring(rightPct) + L"%";
        }

        Gdiplus::Color readoutClr = (g_app.soloSide != 0) ? cReadAct : ((bal == 0) ? cReadMuted : LerpColor(cReadAct, cReadMuted, bypassT));

        Gdiplus::Font readoutFont(&fontFam, 11.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush readoutBrush(readoutClr);
        Gdiplus::StringFormat centerFmt;
        centerFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(readout.c_str(), -1, &readoutFont, Gdiplus::RectF(padX + 60.0f * s, 46.0f * s, static_cast<float>(w) - (padX + 60.0f * s) * 2.0f, 18.0f * s), &centerFmt, &readoutBrush);

        Gdiplus::StringFormat rightFmt;
        rightFmt.SetAlignment(Gdiplus::StringAlignmentFar);
        g.DrawString(L"Right", -1, &labelFont, Gdiplus::RectF(static_cast<float>(w) - padX - 60.0f * s, 46.0f * s, 60.0f * s, 18.0f * s), &rightFmt, (g_app.soloSide == 1) ? &soloBrush : &labelBrush);

        float trackY = TRACK_Y * s;
        float trackH = TRACK_H * s;
        float trackLeft = padX;
        float trackRight = static_cast<float>(w) - padX;
        float capR = trackH * 0.5f;

        Gdiplus::GraphicsPath trackPath;
        trackPath.AddArc(trackLeft, trackY, trackH, trackH, 90, 180);
        trackPath.AddArc(trackRight - trackH, trackY, trackH, trackH, 270, 180);
        trackPath.CloseFigure();

        Gdiplus::SolidBrush trackBrush(LerpColor(cTrackAct, cTrackByp, bypassT));
        g.FillPath(&trackBrush, &trackPath);

        float centerY = trackY + trackH * 0.5f;
        float usableLeft = trackLeft + capR;
        float usableRight = trackRight - capR;
        float usableMid = (usableLeft + usableRight) * 0.5f;

        // Viz Mode 2: Inside-the-track L/R Glow radiating from center
        if (vizMode == VIZ_TRACK_GLOW && (vLeft > 0.01f || vRight > 0.01f)) {
            g.SetClip(&trackPath);
            Gdiplus::Color glowClr = LerpColor(cRingAct, cRingByp, bypassT);
            BYTE glowAlpha = light ? 110 : 120;
            Gdiplus::Color cStrong(glowAlpha, glowClr.GetR(), glowClr.GetG(), glowClr.GetB());
            Gdiplus::Color cFade(0, glowClr.GetR(), glowClr.GetG(), glowClr.GetB());

            float halfSpan = usableMid - trackLeft;
            if (vLeft > 0.01f) {
                float lx = usableMid - halfSpan * vLeft;
                Gdiplus::LinearGradientBrush lGrad(Gdiplus::PointF(usableMid, centerY), Gdiplus::PointF(lx, centerY), cStrong, cFade);
                g.FillRectangle(&lGrad, lx, trackY, usableMid - lx, trackH);
            }
            if (vRight > 0.01f) {
                float rx = usableMid + halfSpan * vRight;
                Gdiplus::LinearGradientBrush rGrad(Gdiplus::PointF(usableMid, centerY), Gdiplus::PointF(rx, centerY), cStrong, cFade);
                g.FillRectangle(&rGrad, usableMid, trackY, rx - usableMid, trackH);
            }
            g.ResetClip();
        }

        Gdiplus::SolidBrush dotBrush(LerpColor(cDotAct, cDotByp, bypassT));
        float dotR = 2.6f * s;
        g.FillEllipse(&dotBrush, usableLeft - dotR, centerY - dotR, dotR * 2.0f, dotR * 2.0f);
        g.FillEllipse(&dotBrush, usableMid - dotR, centerY - dotR, dotR * 2.0f, dotR * 2.0f);
        g.FillEllipse(&dotBrush, usableRight - dotR, centerY - dotR, dotR * 2.0f, dotR * 2.0f);

        float norm = (visBal + 100.0f) / 200.0f;
        float thumbX = usableLeft + norm * (usableRight - usableLeft);
        float thumbR = (THUMB_R + 1.8f * thumbSwell) * s;

        // Viz Mode 3: Subtle Thumb Beat Halo
        if (vizMode == VIZ_THUMB_HALO && vOverall > 0.02f) {
            Gdiplus::Color haloClr = LerpColor(cRingAct, cRingByp, bypassT);
            float haloR = thumbR + (3.0f + 9.0f * vOverall) * s;
            int haloAlpha = static_cast<int>(std::clamp(vOverall * 85.0f, 0.0f, 85.0f));
            Gdiplus::Pen haloPen(Gdiplus::Color(haloAlpha, haloClr.GetR(), haloClr.GetG(), haloClr.GetB()), 2.0f * s);
            g.DrawEllipse(&haloPen, thumbX - haloR, centerY - haloR, haloR * 2.0f, haloR * 2.0f);
        }

        Gdiplus::SolidBrush thumbFill(cBg);
        g.FillEllipse(&thumbFill, thumbX - thumbR, centerY - thumbR, thumbR * 2.0f, thumbR * 2.0f);

        Gdiplus::Pen thumbRing(LerpColor(cRingAct, cRingByp, bypassT), (2.4f + 0.3f * thumbSwell) * s);
        g.DrawEllipse(&thumbRing, thumbX - thumbR, centerY - thumbR, thumbR * 2.0f, thumbR * 2.0f);
    }

    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
    EndPaint(hwnd, &ps);
}

void PaintTipWindow(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        float s = GetScaleForWindow(hwnd);
        bool light = IsLightTheme();

        Gdiplus::SolidBrush bg(light ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(255, 36, 34, 31));
        g.FillRectangle(&bg, 0, 0, w, h);

        Gdiplus::Pen border(light ? Gdiplus::Color(255, 212, 207, 197) : Gdiplus::Color(255, 70, 66, 58), 1.0f);
        g.DrawRectangle(&border, 0.5f, 0.5f, static_cast<float>(w) - 1.0f, static_cast<float>(h) - 1.0f);

        bool isBypassed = false;
        {
            std::lock_guard<std::mutex> lock(g_app.stateMutex);
            isBypassed = g_app.bypassed;
        }

        Gdiplus::FontFamily fam(L"Segoe UI");
        Gdiplus::Font font(&fam, 11.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush txt(light ? Gdiplus::Color(255, 28, 27, 25) : Gdiplus::Color(255, 236, 233, 228));
        Gdiplus::StringFormat fmt;
        fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(isBypassed ? L"Start" : L"Stop", -1, &font, Gdiplus::RectF(0, -0.5f * s, static_cast<float>(w), static_cast<float>(h)), &fmt, &txt);
    }

    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
    EndPaint(hwnd, &ps);
}

bool IsPointInOkButton(HWND hwnd, int x, int y) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    float s = GetScaleForWindow(hwnd);
    float bx = static_cast<float>(rc.right - rc.left) - PAD_X * s - OK_BTN_W * s;
    float by = static_cast<float>(rc.bottom - rc.top) - 16.0f * s - OK_BTN_H * s;
    return (x >= bx && x <= bx + OK_BTN_W * s && y >= by && y <= by + OK_BTN_H * s);
}

void PaintNoticeWindow(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        float s = GetScaleForWindow(hwnd);
        bool light = IsLightTheme();

        Gdiplus::SolidBrush bg(light ? Gdiplus::Color(255, 246, 244, 240) : Gdiplus::Color(255, 28, 27, 25));
        g.FillRectangle(&bg, 0, 0, w, h);
        Gdiplus::Pen border(light ? Gdiplus::Color(255, 221, 216, 206) : Gdiplus::Color(255, 56, 52, 46), 1.0f);
        g.DrawRectangle(&border, 0.5f, 0.5f, static_cast<float>(w) - 1.0f, static_cast<float>(h) - 1.0f);

        float padX = PAD_X * s;
        Gdiplus::Color hpClr = light ? Gdiplus::Color(255, 200, 138, 11) : Gdiplus::Color(255, 230, 171, 36);
        DrawHeadphoneGlyph(g, padX + 9.0f * s, 26.0f * s, 18.0f * s, hpClr, 0.0f, 0.0f, false, s);

        Gdiplus::FontFamily fam(L"Segoe UI");
        Gdiplus::Font titleFont(&fam, 14.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush titleBrush(light ? Gdiplus::Color(255, 28, 27, 25) : Gdiplus::Color(255, 242, 240, 236));
        g.DrawString(L"Sound Balance is active", -1, &titleFont,
                     Gdiplus::RectF(padX + 28.0f * s, 16.0f * s, static_cast<float>(w) - padX * 2.0f - 28.0f * s, 22.0f * s),
                     nullptr, &titleBrush);

        Gdiplus::Font bodyFont(&fam, 12.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush bodyBrush(light ? Gdiplus::Color(255, 92, 88, 82) : Gdiplus::Color(255, 198, 194, 186));
        g.DrawString(L"Click the icon in your system tray to open the slider.", -1, &bodyFont,
                     Gdiplus::RectF(padX, 46.0f * s, static_cast<float>(w) - padX * 2.0f, 38.0f * s),
                     nullptr, &bodyBrush);

        float bx = static_cast<float>(w) - padX - OK_BTN_W * s;
        float by = static_cast<float>(h) - 16.0f * s - OK_BTN_H * s;
        float bw = OK_BTN_W * s;
        float bh = OK_BTN_H * s;

        Gdiplus::GraphicsPath btnPath;
        AddRoundedRect(btnPath, bx, by, bw, bh, bh * 0.5f);
        Gdiplus::SolidBrush btnFill(light ? Gdiplus::Color(255, 245, 230, 196) : Gdiplus::Color(255, 102, 74, 23));
        g.FillPath(&btnFill, &btnPath);
        Gdiplus::Pen btnBorder(hpClr, 1.0f);
        g.DrawPath(&btnBorder, &btnPath);

        Gdiplus::Font btnFont(&fam, 12.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush btnTxt(light ? Gdiplus::Color(255, 138, 92, 0) : Gdiplus::Color(255, 245, 200, 82));
        Gdiplus::StringFormat fmt;
        fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(L"OK", -1, &btnFont, Gdiplus::RectF(bx, by - 0.5f * s, bw, bh), &fmt, &btnTxt);
    }

    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
    EndPaint(hwnd, &ps);
}

// -----------------------------------------------------------------------------
// Slider Interaction, Bypass Toggle & Flyout Positioning
// -----------------------------------------------------------------------------
void ToggleBypass(HWND hwnd) {
    bool nowBypassed = false;
    int savedBal = 0;
    {
        std::lock_guard<std::mutex> lock(g_app.stateMutex);
        g_app.bypassed = !g_app.bypassed;
        nowBypassed = g_app.bypassed;
        savedBal = g_app.balance;
        g_app.hpAnimating = true;
        g_app.hpAnimStartTick = GetTickCount64();
    }

    ApplyBalanceToAllSessions(nowBypassed ? 0 : savedBal);
    UpdateTrayIcon();
    if (g_app.tipHwnd && IsWindowVisible(g_app.tipHwnd)) {
        InvalidateRect(g_app.tipHwnd, nullptr, FALSE);
    }
    if (hwnd) {
        EnsureUiAnimTimer();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

void SetBalanceValue(HWND hwnd, int newBal, bool save, bool immediateVisual) {
    newBal = std::clamp(newBal, -100, 100);
    bool wasBypassed = false;
    {
        std::lock_guard<std::mutex> lock(g_app.stateMutex);
        if (g_app.bypassed) {
            g_app.bypassed = false;
            wasBypassed = true;
            g_app.hpAnimating = true;
            g_app.hpAnimStartTick = GetTickCount64();
        }
        g_app.balance = newBal;
        if (immediateVisual) {
            g_app.visualBalance = static_cast<float>(newBal);
        }
        if (!g_app.currentDeviceId.empty()) {
            g_app.deviceBalances[g_app.currentDeviceId] = newBal;
        }
    }
    if (wasBypassed) UpdateTrayIcon();
    ApplyBalanceToAllSessions(newBal);
    if (save) SaveSettings();
    if (hwnd && IsWindowVisible(hwnd)) {
        if (wasBypassed || !immediateVisual) {
            EnsureUiAnimTimer();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

void UpdateBalanceFromMouseX(HWND hwnd, int mouseX) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    float s = GetScaleForWindow(hwnd);
    float padX = PAD_X * s;
    float capR = (TRACK_H * s) * 0.5f;
    float usableLeft = padX + capR;
    float usableRight = static_cast<float>(rc.right - rc.left) - padX - capR;

    float norm = (static_cast<float>(mouseX) - usableLeft) / (std::max)(1.0f, usableRight - usableLeft);
    norm = std::clamp(norm, 0.0f, 1.0f);
    int newBal = static_cast<int>(std::lround(norm * 200.0f - 100.0f));

    bool snapped = false;
    if (std::abs(newBal) <= SNAP_THRESHOLD) {
        newBal = 0;
        snapped = true;
    }

    SetBalanceValue(hwnd, newBal, false, !snapped);
}

void ResetBalanceToCenter() {
    SetBalanceValue(g_app.flyoutHwnd, 0, true, false);
}

void ShowFlyoutAtTray() {
    if (!g_app.flyoutHwnd) return;

    SyncActiveDeviceAndApplySaved();

    NOTIFYICONIDENTIFIER nii{};
    nii.cbSize = sizeof(nii);
    nii.hWnd = g_app.hostHwnd;
    nii.uID = TRAY_ICON_ID;

    RECT iconRect{};
    POINT anchor{};
    if (SUCCEEDED(Shell_NotifyIconGetRect(&nii, &iconRect))) {
        anchor.x = (iconRect.left + iconRect.right) / 2;
        anchor.y = iconRect.top;
    } else {
        GetCursorPos(&anchor);
    }

    HMONITOR hMon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(hMon, &mi);

    SetWindowPos(g_app.flyoutHwnd, nullptr, anchor.x, mi.rcWork.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    float s = GetScaleForWindow(g_app.flyoutHwnd);
    int winW = static_cast<int>(std::lround(FLYOUT_W * s));
    int winH = static_cast<int>(std::lround(FLYOUT_H * s));
    int margin = static_cast<int>(std::lround(12 * s));

    LONG safeBottom = mi.rcWork.bottom;
    HWND trayWnd = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (trayWnd) {
        RECT trayRect{};
        if (GetWindowRect(trayWnd, &trayRect) && MonitorFromWindow(trayWnd, MONITOR_DEFAULTTONEAREST) == hMon) {
            LONG monMidY = (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2;
            if (trayRect.top > monMidY) {
                safeBottom = (std::min)(safeBottom, trayRect.top);
            }
        }
    }

    const wchar_t* overflowClasses[] = {
        L"TopLevelWindowForOverflowXamlIsland",
        L"NotifyIconOverflowWindow"
    };
    for (const wchar_t* cls : overflowClasses) {
        HWND ovWnd = FindWindowW(cls, nullptr);
        if (ovWnd && IsWindowVisible(ovWnd)) {
            RECT ovRect{};
            if (GetWindowRect(ovWnd, &ovRect) && MonitorFromWindow(ovWnd, MONITOR_DEFAULTTONEAREST) == hMon) {
                safeBottom = (std::min)(safeBottom, ovRect.top);
            }
        }
    }
    if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
        POINT iconMid{ (iconRect.left + iconRect.right) / 2, (iconRect.top + iconRect.bottom) / 2 };
        HWND hostRoot = GetAncestor(WindowFromPoint(iconMid), GA_ROOT);
        if (hostRoot && hostRoot != g_app.flyoutHwnd && IsWindowVisible(hostRoot)) {
            RECT hr{};
            if (GetWindowRect(hostRoot, &hr) && MonitorFromWindow(hostRoot, MONITOR_DEFAULTTONEAREST) == hMon) {
                safeBottom = (std::min)(safeBottom, hr.top);
            }
        }
    }

    int x = anchor.x - winW / 2;
    int y = safeBottom - winH - margin;

    if (x + winW > mi.rcWork.right - margin) x = mi.rcWork.right - winW - margin;
    if (x < mi.rcWork.left + margin) x = mi.rcWork.left + margin;
    if (y < mi.rcWork.top + margin) y = mi.rcWork.top + margin;

    g_app.flyClosing = false;
    g_app.flyTargetX = x;
    g_app.flyTargetY = y;
    g_app.flyTargetW = winW;
    g_app.flyTargetH = winH;
    g_app.flyGlideOffset = static_cast<int>(std::lround(10 * s));
    g_app.flyAlpha = 0;
    g_app.flyWinAnimStart = GetTickCount64();

    ApplyDwmThemeToWindow(g_app.flyoutHwnd);
    ApplyDwmThemeToWindow(g_app.tipHwnd);
    SetLayeredWindowAttributes(g_app.flyoutHwnd, 0, 0, LWA_ALPHA);
    SetWindowPos(g_app.flyoutHwnd, HWND_TOPMOST, x, y + g_app.flyGlideOffset, winW, winH, SWP_SHOWWINDOW);
    SetForegroundWindow(g_app.flyoutHwnd);
    SetTimer(g_app.flyoutHwnd, TIMER_FLY_WIN, 16, nullptr);
    StartVizCapture();
    InvalidateRect(g_app.flyoutHwnd, nullptr, FALSE);
}

void HideFlyout() {
    StopTestTone();
    StopVizCapture();
    HideHoverTip();
    g_app.hpHovered = false;
    g_app.sliderHovered = false;
    g_app.testHovered = false;
    if (g_app.soloSide != 0) {
        g_app.soloSide = 0;
        ApplyBalanceToAllSessions(GetEffectiveBalance());
    }
    g_app.isDraggingSlider = false;
    g_app.isMovingWindow = false;
    if (g_app.flyoutHwnd && IsWindowVisible(g_app.flyoutHwnd) && !g_app.flyClosing) {
        RECT wr{};
        GetWindowRect(g_app.flyoutHwnd, &wr);
        g_app.flyTargetX = wr.left;
        g_app.flyTargetY = wr.top;
        g_app.flyClosing = true;
        g_app.flyWinAnimStart = GetTickCount64();
        g_app.lastHideTick = GetTickCount64();
        SaveSettings();
        SetTimer(g_app.flyoutHwnd, TIMER_FLY_WIN, 16, nullptr);
    }
}

void ShowNoticePopup() {
    if (!g_app.noticeHwnd) return;
    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(hMon, &mi);

    SetWindowPos(g_app.noticeHwnd, nullptr, mi.rcWork.left, mi.rcWork.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    float s = GetScaleForWindow(g_app.noticeHwnd);
    int w = static_cast<int>(std::lround(NOTICE_W * s));
    int h = static_cast<int>(std::lround(NOTICE_H * s));
    int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2;
    int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - h) / 2;

    g_app.noticeClosing = false;
    g_app.noticeTargetX = x;
    g_app.noticeTargetY = y;
    g_app.noticeTargetW = w;
    g_app.noticeTargetH = h;
    g_app.noticeGlideOffset = static_cast<int>(std::lround(8 * s));
    g_app.noticeAnimStart = GetTickCount64();

    ApplyDwmThemeToWindow(g_app.noticeHwnd);
    SetLayeredWindowAttributes(g_app.noticeHwnd, 0, 0, LWA_ALPHA);
    SetWindowPos(g_app.noticeHwnd, HWND_TOPMOST, x, y + g_app.noticeGlideOffset, w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(g_app.noticeHwnd);
    SetTimer(g_app.noticeHwnd, TIMER_NOTICE_WIN, 16, nullptr);
    InvalidateRect(g_app.noticeHwnd, nullptr, FALSE);
}

void CloseNoticePopup() {
    if (g_app.noticeHwnd && IsWindowVisible(g_app.noticeHwnd) && !g_app.noticeClosing) {
        g_app.noticeClosing = true;
        g_app.noticeAnimStart = GetTickCount64();
        SetTimer(g_app.noticeHwnd, TIMER_NOTICE_WIN, 16, nullptr);
    }
}

void ShowTrayContextMenu() {
    POINT pt{};
    GetCursorPos(&pt);

    int curViz = VIZ_OFF;
    bool hasUpd = false;
    std::wstring latestVer;
    {
        std::lock_guard<std::mutex> lock(g_app.stateMutex);
        curViz = g_app.vizMode;
        hasUpd = g_app.updateAvailable;
        latestVer = g_app.latestVersion;
    }

    HMENU vizMenu = CreatePopupMenu();
    AppendMenuW(vizMenu, MF_STRING | ((curViz == VIZ_OFF) ? MF_CHECKED : MF_UNCHECKED), ID_MENU_VIZ_OFF, L"Off");
    AppendMenuW(vizMenu, MF_STRING | ((curViz == VIZ_HORIZON) ? MF_CHECKED : MF_UNCHECKED), ID_MENU_VIZ_HORIZON, L"Background Horizon");
    AppendMenuW(vizMenu, MF_STRING | ((curViz == VIZ_TRACK_GLOW) ? MF_CHECKED : MF_UNCHECKED), ID_MENU_VIZ_TRACK, L"Track L/R Glow");
    AppendMenuW(vizMenu, MF_STRING | ((curViz == VIZ_THUMB_HALO) ? MF_CHECKED : MF_UNCHECKED), ID_MENU_VIZ_HALO, L"Thumb Beat Halo");

    HMENU menu = CreatePopupMenu();
    if (hasUpd) {
        std::wstring updLabel = L"Update available (" + latestVer + L")...";
        AppendMenuW(menu, MF_STRING, ID_MENU_UPDATE, updLabel.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(vizMenu), L"Audio Graph");
    AppendMenuW(menu, MF_STRING | (IsStartupEnabled() ? MF_CHECKED : MF_UNCHECKED), ID_MENU_STARTUP, L"Start with Windows");
    if (!hasUpd) {
        AppendMenuW(menu, MF_STRING, ID_MENU_UPDATE, L"Check for Updates");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_MENU_EXIT, L"Exit");

    SetForegroundWindow(g_app.hostHwnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_app.hostHwnd, nullptr);
    PostMessageW(g_app.hostHwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (cmd >= ID_MENU_VIZ_OFF && cmd <= ID_MENU_VIZ_HALO) {
        int newMode = static_cast<int>(cmd - ID_MENU_VIZ_OFF);
        {
            std::lock_guard<std::mutex> lock(g_app.stateMutex);
            g_app.vizMode = newMode;
        }
        SaveSettings();
        if (g_app.flyoutHwnd && IsWindowVisible(g_app.flyoutHwnd)) {
            if (newMode == VIZ_OFF) StopVizCapture();
            else StartVizCapture();
            InvalidateRect(g_app.flyoutHwnd, nullptr, FALSE);
        }
    } else if (cmd == ID_MENU_STARTUP) {
        SetStartupEnabled(!IsStartupEnabled());
    } else if (cmd == ID_MENU_UPDATE) {
        if (hasUpd) {
            StartInAppUpdateDownload();
        } else {
            StartUpdateCheck(true);
        }
    } else if (cmd == ID_MENU_EXIT) {
        g_app.shuttingDown.store(true);
        StopTestTone();
        StopVizCapture();
        SaveSettings();
        ResetAllActiveEndpointsToCenter();
        PostQuitMessage(0);
    }
}

// -----------------------------------------------------------------------------
// Window Procedures
// -----------------------------------------------------------------------------
LRESULT CALLBACK TipWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_PAINT) {
        PaintTipWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK NoticeWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT:
            PaintNoticeWindow(hwnd);
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_NOTICE_WIN) {
                ULONGLONG elapsed = GetTickCount64() - g_app.noticeAnimStart;
                if (!g_app.noticeClosing) {
                    float t = std::clamp(static_cast<float>(elapsed) / 160.0f, 0.0f, 1.0f);
                    float ease = 1.0f - std::pow(1.0f - t, 3.0f);
                    BYTE alpha = static_cast<BYTE>(std::lround(ease * 255.0f));
                    int curY = g_app.noticeTargetY + static_cast<int>(std::lround(g_app.noticeGlideOffset * (1.0f - ease)));
                    SetLayeredWindowAttributes(hwnd, 0, alpha, LWA_ALPHA);
                    SetWindowPos(hwnd, nullptr, g_app.noticeTargetX, curY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                    if (t >= 1.0f) KillTimer(hwnd, TIMER_NOTICE_WIN);
                } else {
                    float t = std::clamp(static_cast<float>(elapsed) / 110.0f, 0.0f, 1.0f);
                    BYTE alpha = static_cast<BYTE>(std::lround((1.0f - t) * 255.0f));
                    SetLayeredWindowAttributes(hwnd, 0, alpha, LWA_ALPHA);
                    if (t >= 1.0f) {
                        KillTimer(hwnd, TIMER_NOTICE_WIN);
                        ShowWindow(hwnd, SW_HIDE);
                    }
                }
                return 0;
            }
            break;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                SetCursor(LoadCursorW(nullptr, IsPointInOkButton(hwnd, pt.x, pt.y) ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN:
            if (IsPointInOkButton(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))) {
                CloseNoticePopup();
            }
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_RETURN || wParam == VK_SPACE || wParam == VK_ESCAPE) {
                CloseNoticePopup();
                return 0;
            }
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK FlyoutWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT:
            PaintFlyout(hwnd);
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_FLY_WIN) {
                ULONGLONG elapsed = GetTickCount64() - g_app.flyWinAnimStart;
                if (!g_app.flyClosing) {
                    float t = std::clamp(static_cast<float>(elapsed) / 160.0f, 0.0f, 1.0f);
                    float ease = 1.0f - std::pow(1.0f - t, 3.0f);
                    g_app.flyAlpha = static_cast<BYTE>(std::lround(ease * static_cast<float>(FLYOUT_MAX_ALPHA)));
                    int curY = g_app.flyTargetY + static_cast<int>(std::lround(g_app.flyGlideOffset * (1.0f - ease)));
                    SetLayeredWindowAttributes(hwnd, 0, g_app.flyAlpha, LWA_ALPHA);
                    SetWindowPos(hwnd, nullptr, g_app.flyTargetX, curY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                    if (t >= 1.0f) KillTimer(hwnd, TIMER_FLY_WIN);
                } else {
                    float t = std::clamp(static_cast<float>(elapsed) / 110.0f, 0.0f, 1.0f);
                    BYTE alpha = static_cast<BYTE>(std::lround((1.0f - t) * static_cast<float>(g_app.flyAlpha)));
                    int curY = g_app.flyTargetY + static_cast<int>(std::lround(6.0f * t));
                    SetLayeredWindowAttributes(hwnd, 0, alpha, LWA_ALPHA);
                    SetWindowPos(hwnd, nullptr, g_app.flyTargetX, curY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                    if (t >= 1.0f) {
                        KillTimer(hwnd, TIMER_FLY_WIN);
                        g_app.flyClosing = false;
                        ShowWindow(hwnd, SW_HIDE);
                    }
                }
                return 0;
            }

            if (wParam == TIMER_UI_ANIM) {
                bool keepRunning = false;
                {
                    std::lock_guard<std::mutex> lock(g_app.stateMutex);

                    float balTarget = static_cast<float>(g_app.balance);
                    if (std::abs(balTarget - g_app.visualBalance) > 0.05f) {
                        g_app.visualBalance += (balTarget - g_app.visualBalance) * 0.34f;
                        keepRunning = true;
                    } else {
                        g_app.visualBalance = balTarget;
                    }

                    float thumbTarget = (g_app.isDraggingSlider || g_app.sliderHovered) ? 1.0f : 0.0f;
                    if (std::abs(thumbTarget - g_app.thumbHoverAnim) > 0.01f) {
                        g_app.thumbHoverAnim += (thumbTarget - g_app.thumbHoverAnim) * 0.28f;
                        keepRunning = true;
                    } else {
                        g_app.thumbHoverAnim = thumbTarget;
                    }

                    float testTarget = g_app.testHovered ? 1.0f : 0.0f;
                    if (std::abs(testTarget - g_app.testHoverAnim) > 0.01f) {
                        g_app.testHoverAnim += (testTarget - g_app.testHoverAnim) * 0.28f;
                        keepRunning = true;
                    } else {
                        g_app.testHoverAnim = testTarget;
                    }

                    float bypassTarget = g_app.bypassed ? 1.0f : 0.0f;
                    if (std::abs(bypassTarget - g_app.bypassVisual) > 0.01f) {
                        g_app.bypassVisual += (bypassTarget - g_app.bypassVisual) * 0.22f;
                        keepRunning = true;
                    } else {
                        g_app.bypassVisual = bypassTarget;
                    }

                    if (g_app.hpAnimating) {
                        float t = std::clamp(static_cast<float>(GetTickCount64() - g_app.hpAnimStartTick) / 360.0f, 0.0f, 1.0f);
                        float u = 1.0f - t;
                        float easeOut = 1.0f - u * u * u;
                        g_app.slashProgress = g_app.bypassed ? easeOut : (1.0f - easeOut);
                        if (t >= 1.0f) {
                            g_app.slashProgress = g_app.bypassed ? 1.0f : 0.0f;
                            g_app.hpAnimating = false;
                        } else {
                            keepRunning = true;
                        }
                    }

                    // Smooth audio visualizer attack/decay
                    if (g_app.vizMode != VIZ_OFF && g_app.vizRunning.load()) {
                        auto smoothStep = [](float cur, float tgt) {
                            float k = (tgt > cur) ? 0.45f : 0.14f;
                            return cur + (tgt - cur) * k;
                        };
                        g_app.vizLeft = smoothStep(g_app.vizLeft, g_app.vizTargetLeft);
                        g_app.vizRight = smoothStep(g_app.vizRight, g_app.vizTargetRight);
                        g_app.vizOverall = smoothStep(g_app.vizOverall, g_app.vizTargetOverall);
                        for (size_t b = 0; b < VIZ_BANDS; ++b) {
                            g_app.vizBands[b] = smoothStep(g_app.vizBands[b], g_app.vizTargetBands[b]);
                        }
                        keepRunning = true;
                    }
                }

                if (g_app.testPlaying.load() && IsWindowVisible(hwnd)) {
                    keepRunning = true;
                }

                if (!keepRunning) {
                    KillTimer(hwnd, TIMER_UI_ANIM);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            if (wParam == TIMER_HOVER_TIP) {
                KillTimer(hwnd, TIMER_HOVER_TIP);
                if (g_app.hpHovered) {
                    ShowHoverTip();
                }
                return 0;
            }
            break;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                if (IsPointInHeadphoneIcon(hwnd, pt.x, pt.y) ||
                    IsPointInTestButton(hwnd, pt.x, pt.y) ||
                    IsPointInLeftLabel(hwnd, pt.x, pt.y) ||
                    IsPointInRightLabel(hwnd, pt.x, pt.y) ||
                    IsPointInSliderTrack(hwnd, pt.x, pt.y)) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                } else {
                    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                }
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            HideHoverTip();
            int mx = GET_X_LPARAM(lParam);
            int my = GET_Y_LPARAM(lParam);

            if (IsPointInHeadphoneIcon(hwnd, mx, my)) {
                ToggleBypass(hwnd);
                return 0;
            }
            if (IsPointInTestButton(hwnd, mx, my)) {
                if (g_app.testPlaying.load()) StopTestTone();
                else StartTestTone();
                return 0;
            }
            if (IsPointInLeftLabel(hwnd, mx, my)) {
                g_app.soloSide = -1;
                SetCapture(hwnd);
                ApplyBalanceToAllSessions(-100);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (IsPointInRightLabel(hwnd, mx, my)) {
                g_app.soloSide = 1;
                SetCapture(hwnd);
                ApplyBalanceToAllSessions(100);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (IsPointInSliderTrack(hwnd, mx, my)) {
                g_app.isDraggingSlider = true;
                SetCapture(hwnd);
                EnsureUiAnimTimer();
                UpdateBalanceFromMouseX(hwnd, mx);
                return 0;
            }

            float s = GetScaleForWindow(hwnd);
            if (my < static_cast<int>(std::lround((TRACK_Y - 12) * s))) {
                g_app.isMovingWindow = true;
                GetCursorPos(&g_app.moveStartCursor);
                RECT wr{};
                GetWindowRect(hwnd, &wr);
                g_app.moveStartWinPos = { wr.left, wr.top };
                SetCapture(hwnd);
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            int mx = GET_X_LPARAM(lParam);
            int my = GET_Y_LPARAM(lParam);

            if (!g_app.trackingMouseLeave) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                g_app.trackingMouseLeave = true;
            }

            if (g_app.isDraggingSlider) {
                UpdateBalanceFromMouseX(hwnd, mx);
            } else if (g_app.isMovingWindow) {
                HideHoverTip();
                POINT cur{};
                GetCursorPos(&cur);
                int nx = g_app.moveStartWinPos.x + (cur.x - g_app.moveStartCursor.x);
                int ny = g_app.moveStartWinPos.y + (cur.y - g_app.moveStartCursor.y);
                SetWindowPos(hwnd, nullptr, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            } else {
                bool overHp = IsPointInHeadphoneIcon(hwnd, mx, my);
                if (overHp && !g_app.hpHovered) {
                    g_app.hpHovered = true;
                    SetTimer(hwnd, TIMER_HOVER_TIP, 350, nullptr);
                } else if (!overHp && g_app.hpHovered) {
                    g_app.hpHovered = false;
                    HideHoverTip();
                }

                bool overSlider = IsPointInSliderTrack(hwnd, mx, my);
                bool overTest = IsPointInTestButton(hwnd, mx, my);
                if (overSlider != g_app.sliderHovered || overTest != g_app.testHovered) {
                    g_app.sliderHovered = overSlider;
                    g_app.testHovered = overTest;
                    EnsureUiAnimTimer();
                }
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            g_app.trackingMouseLeave = false;
            g_app.hpHovered = false;
            if (g_app.sliderHovered || g_app.testHovered) {
                g_app.sliderHovered = false;
                g_app.testHovered = false;
                EnsureUiAnimTimer();
            }
            HideHoverTip();
            return 0;

        case WM_LBUTTONUP:
            if (g_app.soloSide != 0) {
                g_app.soloSide = 0;
                ReleaseCapture();
                ApplyBalanceToAllSessions(GetEffectiveBalance());
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (g_app.isDraggingSlider) {
                g_app.isDraggingSlider = false;
                ReleaseCapture();
                UpdateBalanceFromMouseX(hwnd, GET_X_LPARAM(lParam));
                SaveSettings();
                EnsureUiAnimTimer();
            } else if (g_app.isMovingWindow) {
                g_app.isMovingWindow = false;
                ReleaseCapture();
            }
            return 0;

        case WM_LBUTTONDBLCLK: {
            int mx = GET_X_LPARAM(lParam);
            int my = GET_Y_LPARAM(lParam);
            if (IsPointInLeftLabel(hwnd, mx, my)) {
                g_app.soloSide = -1;
                SetCapture(hwnd);
                ApplyBalanceToAllSessions(-100);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (IsPointInRightLabel(hwnd, mx, my)) {
                g_app.soloSide = 1;
                SetCapture(hwnd);
                ApplyBalanceToAllSessions(100);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (IsPointInSliderTrack(hwnd, mx, my)) {
                ResetBalanceToCenter();
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            int step = (delta > 0) ? 1 : -1;
            int cur = 0;
            {
                std::lock_guard<std::mutex> lock(g_app.stateMutex);
                cur = g_app.balance;
            }
            SetBalanceValue(hwnd, cur + step, true, false);
            return 0;
        }

        case WM_KEYDOWN: {
            if (wParam == VK_ESCAPE) {
                HideFlyout();
                return 0;
            }
            if (wParam == VK_LEFT || wParam == VK_RIGHT) {
                int cur = 0;
                {
                    std::lock_guard<std::mutex> lock(g_app.stateMutex);
                    cur = g_app.balance;
                }
                int step = (wParam == VK_RIGHT) ? 1 : -1;
                SetBalanceValue(hwnd, cur + step, true, false);
                return 0;
            }
            if (wParam == VK_HOME || wParam == '0') {
                ResetBalanceToCenter();
                return 0;
            }
            break;
        }

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && !g_app.isDraggingSlider && !g_app.isMovingWindow && g_app.soloSide == 0) {
                HideFlyout();
                return 0;
            }
            break;

        case WM_DPICHANGED:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// -----------------------------------------------------------------------------
// Smart Self-Relocation, Registry Install Record & In-App Update Applier
// -----------------------------------------------------------------------------
std::wstring ToLowerBackslash(std::wstring s) {
    for (auto& ch : s) {
        if (ch == L'/') ch = L'\\';
        else ch = static_cast<wchar_t>(towlower(ch));
    }
    while (s.size() > 3 && s.back() == L'\\') s.pop_back();
    return s;
}

std::wstring GetParentDir(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return {};
    return path.substr(0, pos);
}

std::wstring GetSelfExePath() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

std::wstring GetDefaultInstallDir(bool allUsers) {
    wchar_t* folder = nullptr;
    std::wstring res;
    KNOWNFOLDERID fid = allUsers ? FOLDERID_ProgramFiles : FOLDERID_LocalAppData;
    if (SUCCEEDED(SHGetKnownFolderPath(fid, 0, nullptr, &folder)) && folder) {
        res = std::wstring(folder) + (allUsers ? L"\\SoundBalance" : L"\\Programs\\SoundBalance");
        CoTaskMemFree(folder);
    } else {
        res = allUsers ? L"C:\\Program Files\\SoundBalance" : L"C:\\SoundBalance";
    }
    return res;
}

std::wstring GetStartMenuShortcutPath(bool allUsers) {
    wchar_t* folder = nullptr;
    std::wstring res;
    KNOWNFOLDERID fid = allUsers ? FOLDERID_CommonPrograms : FOLDERID_Programs;
    if (SUCCEEDED(SHGetKnownFolderPath(fid, 0, nullptr, &folder)) && folder) {
        res = std::wstring(folder) + L"\\SoundBalance.lnk";
        CoTaskMemFree(folder);
    }
    return res;
}

bool FileExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));
}

bool CanWriteToDir(const std::wstring& dir) {
    std::wstring testFile = dir + L"\\.__sb_write_test.tmp";
    HANDLE h = CreateFileW(testFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return true;
    }
    return false;
}

bool IsProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elev{};
    DWORD sz = sizeof(elev);
    bool isElev = (GetTokenInformation(token, TokenElevation, &elev, sz, &sz) && elev.TokenIsElevated != 0);
    CloseHandle(token);
    return isElev;
}

bool ReadRegString(HKEY root, const wchar_t* subKey, const wchar_t* valName, std::wstring& out) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
    DWORD type = 0, size = 0;
    bool ok = false;
    if (RegQueryValueExW(hKey, valName, nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && size >= sizeof(wchar_t)) {
        std::wstring buf(size / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(hKey, valName, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &size) == ERROR_SUCCESS) {
            while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
            out = buf;
            ok = !out.empty();
        }
    }
    RegCloseKey(hKey);
    return ok;
}

void WriteInstallRecord(const std::wstring& exePath, bool allUsers) {
    HKEY root = allUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, kAppRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        if (allUsers) {
            if (RegCreateKeyExW(HKEY_CURRENT_USER, kAppRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) return;
        } else {
            return;
        }
    }
    auto setStr = [&](const wchar_t* name, const std::wstring& val) {
        RegSetValueExW(hKey, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    };
    setStr(L"InstallPath", exePath);
    setStr(L"InstallScope", allUsers ? L"all" : L"user");
    setStr(L"Version", kAppVersion);
    RegCloseKey(hKey);
}

bool ReadInstallRecord(std::wstring& outExePath, bool& outAllUsers, std::wstring& outVersion) {
    std::wstring path, scope, ver;
    if (ReadRegString(HKEY_LOCAL_MACHINE, kAppRegPath, L"InstallPath", path) && FileExists(path)) {
        ReadRegString(HKEY_LOCAL_MACHINE, kAppRegPath, L"Version", ver);
        outExePath = path;
        outAllUsers = true;
        outVersion = ver;
        return true;
    }
    if (ReadRegString(HKEY_CURRENT_USER, kAppRegPath, L"InstallPath", path) && FileExists(path)) {
        ReadRegString(HKEY_CURRENT_USER, kAppRegPath, L"InstallScope", scope);
        ReadRegString(HKEY_CURRENT_USER, kAppRegPath, L"Version", ver);
        outExePath = path;
        outAllUsers = (scope == L"all");
        outVersion = ver;
        return true;
    }
    std::wstring pfExe = GetDefaultInstallDir(true) + L"\\SoundBalance.exe";
    if (FileExists(pfExe)) {
        outExePath = pfExe;
        outAllUsers = true;
        outVersion.clear();
        return true;
    }
    std::wstring usrExe = GetDefaultInstallDir(false) + L"\\SoundBalance.exe";
    if (FileExists(usrExe)) {
        outExePath = usrExe;
        outAllUsers = false;
        outVersion.clear();
        return true;
    }
    return false;
}

bool IsRunningFromInstalledLocation(bool& outAllUsers) {
    std::wstring selfLow = ToLowerBackslash(GetSelfExePath());
    std::wstring pfLow = ToLowerBackslash(GetDefaultInstallDir(true) + L"\\SoundBalance.exe");
    if (selfLow == pfLow) {
        outAllUsers = true;
        return true;
    }
    std::wstring usrLow = ToLowerBackslash(GetDefaultInstallDir(false) + L"\\SoundBalance.exe");
    if (selfLow == usrLow) {
        outAllUsers = false;
        return true;
    }
    std::wstring recPath, recVer;
    bool recAll = false;
    if (ReadInstallRecord(recPath, recAll, recVer) && selfLow == ToLowerBackslash(recPath)) {
        outAllUsers = recAll;
        return true;
    }
    return false;
}

bool IsUserProfilePath(const std::wstring& path) {
    std::wstring low = ToLowerBackslash(path);
    wchar_t* usersDir = nullptr;
    std::wstring usersPrefix = L"c:\\users\\";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_UserProfiles, 0, nullptr, &usersDir)) && usersDir) {
        usersPrefix = ToLowerBackslash(usersDir);
        CoTaskMemFree(usersDir);
        if (!usersPrefix.empty() && usersPrefix.back() != L'\\') usersPrefix += L'\\';
    }
    if (low.rfind(usersPrefix, 0) == 0) {
        std::wstring rest = low.substr(usersPrefix.size());
        if (rest.rfind(L"public\\", 0) == 0 || rest == L"public") return false;
        return true;
    }
    return false;
}

void CloseOtherSoundBalanceProcesses() {
    HWND existing = FindWindowW(kHostClass, kAppName);
    if (existing) {
        PostMessageW(existing, WM_CLOSE, 0, 0);
        Sleep(400);
    }
    DWORD myPid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{ sizeof(pe) };
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID != myPid && _wcsicmp(pe.szExeFile, L"SoundBalance.exe") == 0) {
                HANDLE hProc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
                if (hProc) {
                    TerminateProcess(hProc, 0);
                    WaitForSingleObject(hProc, 2500);
                    CloseHandle(hProc);
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

bool CreateShortcutFile(const std::wstring& lnkPath, const std::wstring& targetExe, const std::wstring& workDir) {
    if (lnkPath.empty()) return false;
    IShellLinkW* psl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&psl))) || !psl) {
        return false;
    }
    psl->SetPath(targetExe.c_str());
    psl->SetWorkingDirectory(workDir.c_str());
    psl->SetIconLocation(targetExe.c_str(), 0);
    psl->SetDescription(L"Sound Balance");
    IPersistFile* ppf = nullptr;
    bool ok = false;
    if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&ppf))) && ppf) {
        ok = SUCCEEDED(ppf->Save(lnkPath.c_str(), TRUE));
        ppf->Release();
    }
    psl->Release();
    return ok;
}

bool CopySelfToTarget(const std::wstring& targetExe, std::wstring& outErr) {
    std::wstring targetDir = GetParentDir(targetExe);
    int mkRes = SHCreateDirectoryExW(nullptr, targetDir.c_str(), nullptr);
    if (mkRes != ERROR_SUCCESS && mkRes != ERROR_ALREADY_EXISTS && mkRes != ERROR_FILE_EXISTS) {
        outErr = L"Could not create install folder.";
        return false;
    }
    CloseOtherSoundBalanceProcesses();
    std::wstring selfExe = GetSelfExePath();
    if (_wcsicmp(selfExe.c_str(), targetExe.c_str()) != 0) {
        bool copied = false;
        for (int attempt = 0; attempt < 8; ++attempt) {
            if (CopyFileW(selfExe.c_str(), targetExe.c_str(), FALSE)) {
                copied = true;
                break;
            }
            Sleep(250);
        }
        if (!copied) {
            outErr = L"Could not overwrite SoundBalance.exe (file may be locked or require Admin).";
            return false;
        }
    }
    return true;
}

std::wstring BrowseForFolder(HWND owner, const std::wstring& initial) {
    std::wstring result;
    IFileDialog* pfd = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd))) && pfd) {
        DWORD opts = 0;
        pfd->GetOptions(&opts);
        pfd->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        pfd->SetTitle(L"Choose Sound Balance Install Folder");
        if (!initial.empty()) {
            IShellItem* psi = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_PPV_ARGS(&psi))) && psi) {
                pfd->SetFolder(psi);
                psi->Release();
            }
        }
        if (SUCCEEDED(pfd->Show(owner))) {
            IShellItem* psi = nullptr;
            if (SUCCEEDED(pfd->GetResult(&psi)) && psi) {
                PWSTR path = nullptr;
                if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                    result = path;
                    CoTaskMemFree(path);
                }
                psi->Release();
            }
        }
        pfd->Release();
    }
    return result;
}

// -----------------------------------------------------------------------------
// First-Run Setup / Manual Update Dialog (Windows 11 Theme-Aware)
// -----------------------------------------------------------------------------
constexpr int SETUP_W = 440;
constexpr int SETUP_H = 310;
constexpr int UPDATE_DLG_H = 216;
constexpr int ID_SETUP_EDIT = 3101;

enum class SetupOutcome { Cancel, RunPortable, InstalledAndLaunched };

struct SetupUiState {
    HWND hwnd = nullptr;
    HWND editHwnd = nullptr;
    HFONT editFont = nullptr;
    HBRUSH editBrush = nullptr;

    bool updateExistingMode = false;
    std::wstring existingExePath;
    std::wstring existingVersion;
    bool existingAllUsers = false;

    bool allUsers = false;
    bool createShortcut = true;
    bool enableStartup = false;
    bool pathInvalid = false;
    std::wstring errorMsg;
    SetupOutcome outcome = SetupOutcome::Cancel;
};

SetupUiState g_setup;

struct SetupRects {
    Gdiplus::RectF radioUser;
    Gdiplus::RectF radioAll;
    Gdiplus::RectF editBox;
    Gdiplus::RectF browseBtn;
    Gdiplus::RectF chkShortcut;
    Gdiplus::RectF chkStartup;
    Gdiplus::RectF portableBtn;
    Gdiplus::RectF primaryBtn;
};

SetupRects GetSetupRects(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    float s = GetScaleForWindow(hwnd);
    float w = static_cast<float>(rc.right - rc.left);
    float h = static_cast<float>(rc.bottom - rc.top);
    float pad = 20.0f * s;

    SetupRects r;
    r.radioUser   = { pad, 56.0f * s, (w - pad * 2.0f) * 0.48f, 26.0f * s };
    r.radioAll    = { pad + (w - pad * 2.0f) * 0.50f, 56.0f * s, (w - pad * 2.0f) * 0.50f, 26.0f * s };
    r.browseBtn   = { w - pad - 76.0f * s, 112.0f * s, 76.0f * s, 32.0f * s };
    r.editBox     = { pad, 112.0f * s, w - pad * 2.0f - 84.0f * s, 32.0f * s };
    r.chkShortcut = { pad, 174.0f * s, w - pad * 2.0f, 24.0f * s };
    r.chkStartup  = { pad, 204.0f * s, w - pad * 2.0f, 24.0f * s };
    r.primaryBtn  = { w - pad - 104.0f * s, h - 18.0f * s - 32.0f * s, 104.0f * s, 32.0f * s };
    r.portableBtn = { r.primaryBtn.X - 114.0f * s, r.primaryBtn.Y, 106.0f * s, 32.0f * s };
    return r;
}

bool PtInGdiRect(const Gdiplus::RectF& r, int x, int y) {
    return (x >= r.X && x <= r.X + r.Width && y >= r.Y && y <= r.Y + r.Height);
}

std::wstring GetSetupEditText() {
    if (!g_setup.editHwnd) return {};
    int len = GetWindowTextLengthW(g_setup.editHwnd);
    std::wstring s(len, L'\0');
    if (len > 0) GetWindowTextW(g_setup.editHwnd, s.data(), len + 1);
    while (s.size() > 3 && (s.back() == L' ' || s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return s;
}

void ValidateSetupPath() {
    g_setup.pathInvalid = false;
    g_setup.errorMsg.clear();
    if (g_setup.updateExistingMode) return;
    std::wstring p = GetSetupEditText();
    if (p.empty()) {
        g_setup.pathInvalid = true;
        g_setup.errorMsg = L"Please choose an install folder.";
        return;
    }
    if (g_setup.allUsers && IsUserProfilePath(p)) {
        g_setup.pathInvalid = true;
        g_setup.errorMsg = L"For All Users, pick a folder outside C:\\Users\\<Username>\\";
    }
}

void DrawCheckbox(Gdiplus::Graphics& g, const Gdiplus::RectF& r, bool checked, const wchar_t* label,
                  float s, const Gdiplus::Color& cCard, const Gdiplus::Color& cBorder,
                  const Gdiplus::Color& cActFill, const Gdiplus::Color& cAmber, const Gdiplus::Color& cText) {
    float boxSz = 16.0f * s;
    float boxY = r.Y + (r.Height - boxSz) * 0.5f;
    Gdiplus::GraphicsPath p;
    AddRoundedRect(p, r.X, boxY, boxSz, boxSz, 4.0f * s);
    Gdiplus::SolidBrush fill(checked ? cActFill : cCard);
    g.FillPath(&fill, &p);
    Gdiplus::Pen border(checked ? cAmber : cBorder, 1.2f);
    g.DrawPath(&border, &p);
    if (checked) {
        Gdiplus::Pen tick(cAmber, 1.8f * s);
        tick.SetStartCap(Gdiplus::LineCapRound);
        tick.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLine(&tick, r.X + 3.8f * s, boxY + 8.5f * s, r.X + 6.8f * s, boxY + 11.5f * s);
        g.DrawLine(&tick, r.X + 6.8f * s, boxY + 11.5f * s, r.X + 12.2f * s, boxY + 4.8f * s);
    }
    Gdiplus::FontFamily fam(L"Segoe UI");
    Gdiplus::Font f(&fam, 12.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush tb(cText);
    Gdiplus::StringFormat fmt;
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    g.DrawString(label, -1, &f, Gdiplus::RectF(r.X + 24.0f * s, r.Y, r.Width - 24.0f * s, r.Height), &fmt, &tb);
}

void DrawRadio(Gdiplus::Graphics& g, const Gdiplus::RectF& r, bool selected, const wchar_t* label,
               float s, const Gdiplus::Color& cCard, const Gdiplus::Color& cBorder,
               const Gdiplus::Color& cAmber, const Gdiplus::Color& cText) {
    float sz = 16.0f * s;
    float y = r.Y + (r.Height - sz) * 0.5f;
    Gdiplus::SolidBrush fill(cCard);
    g.FillEllipse(&fill, r.X, y, sz, sz);
    Gdiplus::Pen border(selected ? cAmber : cBorder, 1.5f);
    g.DrawEllipse(&border, r.X, y, sz, sz);
    if (selected) {
        float dot = 7.0f * s;
        Gdiplus::SolidBrush dotBr(cAmber);
        g.FillEllipse(&dotBr, r.X + (sz - dot) * 0.5f, y + (sz - dot) * 0.5f, dot, dot);
    }
    Gdiplus::FontFamily fam(L"Segoe UI");
    Gdiplus::Font f(&fam, 12.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush tb(cText);
    Gdiplus::StringFormat fmt;
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    g.DrawString(label, -1, &f, Gdiplus::RectF(r.X + 23.0f * s, r.Y, r.Width - 23.0f * s, r.Height), &fmt, &tb);
}

void PaintSetupWindow(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        float s = GetScaleForWindow(hwnd);
        bool light = IsLightTheme();

        Gdiplus::Color cBg      = light ? Gdiplus::Color(255, 246, 244, 240) : Gdiplus::Color(255, 28, 27, 25);
        Gdiplus::Color cCard    = light ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(255, 38, 36, 33);
        Gdiplus::Color cBorder  = light ? Gdiplus::Color(255, 212, 207, 197) : Gdiplus::Color(255, 62, 58, 52);
        Gdiplus::Color cTitle   = light ? Gdiplus::Color(255, 28, 27, 25)    : Gdiplus::Color(255, 242, 240, 236);
        Gdiplus::Color cSub     = light ? Gdiplus::Color(255, 92, 88, 82)    : Gdiplus::Color(255, 180, 176, 168);
        Gdiplus::Color cAmber   = light ? Gdiplus::Color(255, 200, 138, 11)  : Gdiplus::Color(255, 230, 171, 36);
        Gdiplus::Color cActFill = light ? Gdiplus::Color(255, 245, 230, 196) : Gdiplus::Color(255, 102, 74, 23);
        Gdiplus::Color cActTxt  = light ? Gdiplus::Color(255, 138, 92, 0)    : Gdiplus::Color(255, 245, 200, 82);

        Gdiplus::SolidBrush bg(cBg);
        g.FillRectangle(&bg, 0, 0, w, h);
        Gdiplus::Pen border(cBorder, 1.0f);
        g.DrawRectangle(&border, 0.5f, 0.5f, static_cast<float>(w) - 1.0f, static_cast<float>(h) - 1.0f);

        float pad = 20.0f * s;
        DrawHeadphoneGlyph(g, pad + 9.0f * s, 26.0f * s, 18.0f * s, cAmber, 0.0f, 0.0f, false, s);

        Gdiplus::FontFamily fam(L"Segoe UI");
        Gdiplus::Font titleFont(&fam, 15.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font lblFont(&fam, 11.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush titleBr(cTitle);
        Gdiplus::SolidBrush subBr(cSub);
        Gdiplus::SolidBrush cardBr(cCard);
        Gdiplus::StringFormat cfmt;
        cfmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        cfmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        SetupRects r = GetSetupRects(hwnd);

        if (g_setup.updateExistingMode) {
            std::wstring title = L"Update Sound Balance";
            if (!g_setup.existingVersion.empty()) {
                title += L" (v" + g_setup.existingVersion + L" \u2192 v" + kAppVersion + L")";
            }
            g.DrawString(title.c_str(), -1, &titleFont,
                         Gdiplus::RectF(pad + 28.0f * s, 16.0f * s, static_cast<float>(w) - pad * 2.0f - 28.0f * s, 24.0f * s),
                         nullptr, &titleBr);

            Gdiplus::Font bodyFont(&fam, 12.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            std::wstring body = L"An existing installation was found at:\n" + g_setup.existingExePath +
                                L"\n\nReplace it with this version? (Your Downloads file won't be deleted.)";
            g.DrawString(body.c_str(), -1, &bodyFont,
                         Gdiplus::RectF(pad, 54.0f * s, static_cast<float>(w) - pad * 2.0f, 88.0f * s), nullptr, &subBr);

            if (!g_setup.errorMsg.empty()) {
                Gdiplus::SolidBrush errBr(Gdiplus::Color(255, 228, 108, 96));
                g.DrawString(g_setup.errorMsg.c_str(), -1, &lblFont,
                             Gdiplus::RectF(pad, 134.0f * s, static_cast<float>(w) - pad * 2.0f, 22.0f * s), nullptr, &errBr);
            }
        } else {
            std::wstring title = std::wstring(L"Set up Sound Balance v") + kAppVersion;
            g.DrawString(title.c_str(), -1, &titleFont,
                         Gdiplus::RectF(pad + 28.0f * s, 16.0f * s, static_cast<float>(w) - pad * 2.0f - 28.0f * s, 24.0f * s),
                         nullptr, &titleBr);

            DrawRadio(g, r.radioUser, !g_setup.allUsers, L"Current user only", s, cCard, cBorder, cAmber, cTitle);
            DrawRadio(g, r.radioAll, g_setup.allUsers, L"All users on this PC", s, cCard, cBorder, cAmber, cTitle);

            g.DrawString(L"Install folder", -1, &lblFont, Gdiplus::RectF(pad, 92.0f * s, 200.0f * s, 16.0f * s), nullptr, &subBr);

            Gdiplus::GraphicsPath editPath;
            AddRoundedRect(editPath, r.editBox.X, r.editBox.Y, r.editBox.Width, r.editBox.Height, 6.0f * s);
            g.FillPath(&cardBr, &editPath);
            Gdiplus::Pen editBorder(g_setup.pathInvalid ? Gdiplus::Color(255, 224, 92, 82) : cBorder, 1.0f);
            g.DrawPath(&editBorder, &editPath);

            Gdiplus::GraphicsPath brwPath;
            AddRoundedRect(brwPath, r.browseBtn.X, r.browseBtn.Y, r.browseBtn.Width, r.browseBtn.Height, 6.0f * s);
            g.FillPath(&cardBr, &brwPath);
            g.DrawPath(&border, &brwPath);
            g.DrawString(L"Browse...", -1, &lblFont, r.browseBtn, &cfmt, &titleBr);

            if (g_setup.pathInvalid && !g_setup.errorMsg.empty()) {
                Gdiplus::SolidBrush errBr(Gdiplus::Color(255, 228, 108, 96));
                g.DrawString(g_setup.errorMsg.c_str(), -1, &lblFont,
                             Gdiplus::RectF(pad, 149.0f * s, static_cast<float>(w) - pad * 2.0f, 20.0f * s), nullptr, &errBr);
            }

            DrawCheckbox(g, r.chkShortcut, g_setup.createShortcut, L"Create Start Menu shortcut", s, cCard, cBorder, cActFill, cAmber, cTitle);
            DrawCheckbox(g, r.chkStartup, g_setup.enableStartup, L"Start with Windows (my account)", s, cCard, cBorder, cActFill, cAmber, cTitle);
        }

        // Buttons: Run Portable + Install / Update
        Gdiplus::GraphicsPath portPath;
        AddRoundedRect(portPath, r.portableBtn.X, r.portableBtn.Y, r.portableBtn.Width, r.portableBtn.Height, r.portableBtn.Height * 0.5f);
        g.FillPath(&cardBr, &portPath);
        g.DrawPath(&border, &portPath);
        g.DrawString(L"Run Portable", -1, &lblFont, r.portableBtn, &cfmt, &subBr);

        Gdiplus::GraphicsPath primPath;
        AddRoundedRect(primPath, r.primaryBtn.X, r.primaryBtn.Y, r.primaryBtn.Width, r.primaryBtn.Height, r.primaryBtn.Height * 0.5f);
        Gdiplus::SolidBrush primFill(g_setup.pathInvalid ? cCard : cActFill);
        g.FillPath(&primFill, &primPath);
        Gdiplus::Pen primBorder(g_setup.pathInvalid ? cBorder : cAmber, 1.0f);
        g.DrawPath(&primBorder, &primPath);
        Gdiplus::Font btnFont(&fam, 12.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush primTxt(g_setup.pathInvalid ? cSub : cActTxt);
        g.DrawString(g_setup.updateExistingMode ? L"Update" : L"Install", -1, &btnFont, r.primaryBtn, &cfmt, &primTxt);
    }

    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
    EndPaint(hwnd, &ps);
}

void FinishInstallAndLaunch(const std::wstring& targetExe, bool allUsers, bool createShortcut, bool enableStartup, bool isUpdate) {
    WriteInstallRecord(targetExe, allUsers);
    if (createShortcut) {
        CreateShortcutFile(GetStartMenuShortcutPath(allUsers), targetExe, GetParentDir(targetExe));
    }
    if (enableStartup || IsStartupEnabled()) {
        SetStartupEnabled(true, targetExe);
    }
    ShellExecuteW(nullptr, L"open", targetExe.c_str(), isUpdate ? L"--updated" : nullptr, GetParentDir(targetExe).c_str(), SW_SHOWNORMAL);
}

LRESULT CALLBACK SetupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            if (!g_setup.updateExistingMode) {
                float s = GetScaleForWindow(hwnd);
                g_setup.editFont = CreateFontW(-static_cast<int>(std::lround(13 * s)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
                g_setup.editHwnd = CreateWindowExW(0, L"EDIT", GetDefaultInstallDir(false).c_str(),
                                                   WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_READONLY,
                                                   0, 0, 100, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_SETUP_EDIT)),
                                                   g_app.hInst, nullptr);
                SendMessageW(g_setup.editHwnd, WM_SETFONT, reinterpret_cast<WPARAM>(g_setup.editFont), TRUE);
            }
            return 0;

        case WM_SIZE:
            if (g_setup.editHwnd) {
                float s = GetScaleForWindow(hwnd);
                SetupRects r = GetSetupRects(hwnd);
                int px = static_cast<int>(std::lround(8 * s));
                int py = static_cast<int>(std::lround(7 * s));
                SetWindowPos(g_setup.editHwnd, nullptr,
                             static_cast<int>(std::lround(r.editBox.X)) + px,
                             static_cast<int>(std::lround(r.editBox.Y)) + py,
                             static_cast<int>(std::lround(r.editBox.Width)) - px * 2,
                             static_cast<int>(std::lround(r.editBox.Height)) - py * 2,
                             SWP_NOZORDER | SWP_SHOWWINDOW);
            }
            return 0;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            bool light = IsLightTheme();
            SetTextColor(hdc, light ? RGB(28, 27, 25) : RGB(242, 240, 236));
            SetBkColor(hdc, light ? RGB(255, 255, 255) : RGB(38, 36, 33));
            if (g_setup.editBrush) DeleteObject(g_setup.editBrush);
            g_setup.editBrush = CreateSolidBrush(light ? RGB(255, 255, 255) : RGB(38, 36, 33));
            return reinterpret_cast<LRESULT>(g_setup.editBrush);
        }

        case WM_PAINT:
            PaintSetupWindow(hwnd);
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                SetupRects r = GetSetupRects(hwnd);
                bool hand = PtInGdiRect(r.portableBtn, pt.x, pt.y) || PtInGdiRect(r.primaryBtn, pt.x, pt.y);
                if (!g_setup.updateExistingMode) {
                    hand = hand || PtInGdiRect(r.radioUser, pt.x, pt.y) || PtInGdiRect(r.radioAll, pt.x, pt.y) ||
                           PtInGdiRect(r.browseBtn, pt.x, pt.y) || PtInGdiRect(r.chkShortcut, pt.x, pt.y) ||
                           PtInGdiRect(r.chkStartup, pt.x, pt.y);
                }
                SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            int mx = GET_X_LPARAM(lParam);
            int my = GET_Y_LPARAM(lParam);
            SetupRects r = GetSetupRects(hwnd);

            if (PtInGdiRect(r.portableBtn, mx, my)) {
                g_setup.outcome = SetupOutcome::RunPortable;
                DestroyWindow(hwnd);
                return 0;
            }

            if (!g_setup.updateExistingMode) {
                if (PtInGdiRect(r.radioUser, mx, my) && g_setup.allUsers) {
                    g_setup.allUsers = false;
                    SetWindowTextW(g_setup.editHwnd, GetDefaultInstallDir(false).c_str());
                    ValidateSetupPath();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PtInGdiRect(r.radioAll, mx, my) && !g_setup.allUsers) {
                    g_setup.allUsers = true;
                    SetWindowTextW(g_setup.editHwnd, GetDefaultInstallDir(true).c_str());
                    ValidateSetupPath();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PtInGdiRect(r.browseBtn, mx, my)) {
                    std::wstring chosen = BrowseForFolder(hwnd, GetSetupEditText());
                    if (!chosen.empty()) {
                        SetWindowTextW(g_setup.editHwnd, chosen.c_str());
                        ValidateSetupPath();
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    return 0;
                }
                if (PtInGdiRect(r.chkShortcut, mx, my)) {
                    g_setup.createShortcut = !g_setup.createShortcut;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PtInGdiRect(r.chkStartup, mx, my)) {
                    g_setup.enableStartup = !g_setup.enableStartup;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }

            if (PtInGdiRect(r.primaryBtn, mx, my) && !g_setup.pathInvalid) {
                std::wstring targetExe = g_setup.updateExistingMode
                    ? g_setup.existingExePath
                    : (GetSetupEditText() + L"\\SoundBalance.exe");
                bool allUsers = g_setup.updateExistingMode ? g_setup.existingAllUsers : g_setup.allUsers;
                bool mkShortcut = g_setup.updateExistingMode ? false : g_setup.createShortcut;
                bool mkStartup = g_setup.updateExistingMode ? false : g_setup.enableStartup;

                if ((allUsers || !CanWriteToDir(GetParentDir(targetExe))) && !IsProcessElevated()) {
                    std::wstring selfExe = GetSelfExePath();
                    std::wstring args = g_setup.updateExistingMode
                        ? (L"--apply-update \"" + targetExe + L"\"")
                        : (L"--install-elevated \"" + targetExe + L"\" " +
                           (mkShortcut ? L"1 " : L"0 ") + (mkStartup ? L"1" : L"0"));
                    HINSTANCE res = ShellExecuteW(hwnd, L"runas", selfExe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
                    if (reinterpret_cast<INT_PTR>(res) > 32) {
                        g_setup.outcome = SetupOutcome::InstalledAndLaunched;
                        DestroyWindow(hwnd);
                    }
                    return 0;
                }

                std::wstring err;
                if (CopySelfToTarget(targetExe, err)) {
                    FinishInstallAndLaunch(targetExe, allUsers, mkShortcut, mkStartup, g_setup.updateExistingMode);
                    g_setup.outcome = SetupOutcome::InstalledAndLaunched;
                    DestroyWindow(hwnd);
                } else {
                    g_setup.errorMsg = err;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }

            float s = GetScaleForWindow(hwnd);
            if (my < static_cast<int>(std::lround(46 * s))) {
                ReleaseCapture();
                SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                g_setup.outcome = SetupOutcome::Cancel;
                DestroyWindow(hwnd);
                return 0;
            }
            break;

        case WM_DESTROY:
            if (g_setup.editFont) { DeleteObject(g_setup.editFont); g_setup.editFont = nullptr; }
            if (g_setup.editBrush) { DeleteObject(g_setup.editBrush); g_setup.editBrush = nullptr; }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

SetupOutcome RunSetupOrUpdateDialog(HINSTANCE hInstance, bool updateExisting, const std::wstring& existingExe, bool existingAll, const std::wstring& existingVer) {
    g_setup = SetupUiState{};
    g_setup.updateExistingMode = updateExisting;
    g_setup.existingExePath = existingExe;
    g_setup.existingAllUsers = existingAll;
    g_setup.existingVersion = existingVer;

    WNDCLASSEXW swc{};
    swc.cbSize = sizeof(swc);
    swc.lpfnWndProc = SetupWndProc;
    swc.hInstance = hInstance;
    swc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    swc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    swc.lpszClassName = kSetupClass;
    RegisterClassExW(&swc);

    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(hMon, &mi);

    int baseH = updateExisting ? UPDATE_DLG_H : SETUP_H;
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kSetupClass, L"Sound Balance Setup", WS_POPUP,
                                mi.rcWork.left, mi.rcWork.top, SETUP_W, baseH, nullptr, nullptr, hInstance, nullptr);
    float s = GetScaleForWindow(hwnd);
    int w = static_cast<int>(std::lround(SETUP_W * s));
    int h = static_cast<int>(std::lround(baseH * s));
    int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2;
    int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - h) / 2;

    DWORD cornerPref = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    ApplyDwmThemeToWindow(hwnd);
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return g_setup.outcome;
}


LRESULT CALLBACK HostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_TRAYICON: {
            UINT ev = LOWORD(lParam);
            if (ev == NIN_SELECT || ev == NIN_KEYSELECT) {
                if (IsWindowVisible(g_app.flyoutHwnd) && !g_app.flyClosing) {
                    HideFlyout();
                } else if (GetTickCount64() - g_app.lastHideTick > ACTIVATE_GUARD_MS) {
                    ShowFlyoutAtTray();
                }
                return 0;
            }
            if (ev == WM_CONTEXTMENU) {
                ShowTrayContextMenu();
                return 0;
            }
            if (ev == NIN_BALLOONUSERCLICK) {
                bool hasUpd = false;
                {
                    std::lock_guard<std::mutex> lock(g_app.stateMutex);
                    hasUpd = g_app.updateAvailable;
                }
                if (hasUpd) {
                    StartInAppUpdateDownload();
                }
                return 0;
            }
            break;
        }

        case WM_AUDIO_DEVICE_CHANGED:
            StopTestTone();
            StopVizCapture();
            SyncActiveDeviceAndApplySaved();
            if (g_app.flyoutHwnd && IsWindowVisible(g_app.flyoutHwnd)) {
                StartVizCapture();
                InvalidateRect(g_app.flyoutHwnd, nullptr, FALSE);
            }
            return 0;

        case WM_AUDIO_SESSION_CREATED:
            ApplyBalanceToAllSessions(GetEffectiveBalance());
            return 0;

        case WM_SETTINGCHANGE:
            ApplyDwmThemeToWindow(g_app.flyoutHwnd);
            ApplyDwmThemeToWindow(g_app.tipHwnd);
            ApplyDwmThemeToWindow(g_app.noticeHwnd);
            if (g_app.flyoutHwnd && IsWindowVisible(g_app.flyoutHwnd)) InvalidateRect(g_app.flyoutHwnd, nullptr, FALSE);
            if (g_app.noticeHwnd && IsWindowVisible(g_app.noticeHwnd)) InvalidateRect(g_app.noticeHwnd, nullptr, FALSE);
            return 0;

        case WM_SHOW_EXISTING_FLYOUT:
            ShowFlyoutAtTray();
            return 0;

        case WM_UPDATE_CHECK_DONE: {
            std::unique_ptr<UpdateCheckResult> res(reinterpret_cast<UpdateCheckResult*>(lParam));
            g_app.updateCheckInFlight.store(false);
            if (!res) return 0;

            if (res->success && res->hasUpdate) {
                {
                    std::lock_guard<std::mutex> lock(g_app.stateMutex);
                    g_app.updateAvailable = true;
                    g_app.latestVersion = res->latestTag;
                    if (!res->releaseUrl.empty()) {
                        g_app.latestReleaseUrl = res->releaseUrl;
                    }
                    if (!res->downloadUrl.empty()) {
                        g_app.latestDownloadUrl = res->downloadUrl;
                    }
                }
                UpdateTrayIcon();
                std::wstring body = L"Version " + res->latestTag + L" is ready. Click here to update.";
                ShowTrayBalloon(L"Sound Balance update available", body);
            } else if (res->manual) {
                if (res->success) {
                    std::wstring body = std::wstring(L"You're running the latest version (v") + kAppVersion + L").";
                    ShowTrayBalloon(L"Sound Balance is up to date", body);
                } else {
                    ShowTrayBalloon(L"Update check failed", L"Couldn't reach GitHub right now. Try again later.");
                }
            }
            return 0;
        }

        case WM_UPDATE_DOWNLOAD_DONE: {
            std::unique_ptr<UpdateDownloadResult> res(reinterpret_cast<UpdateDownloadResult*>(lParam));
            g_app.updateDownloadInFlight.store(false);
            if (!res || !res->success) {
                ShowTrayBalloon(L"Update download failed", L"Opening GitHub Releases page instead.");
                OpenReleasesPage();
                return 0;
            }

            std::wstring curExe = GetSelfExePath();
            std::wstring curDir = GetParentDir(curExe);
            bool needAdmin = !CanWriteToDir(curDir) && !IsProcessElevated();
            std::wstring args = L"--apply-update \"" + curExe + L"\"";
            HINSTANCE launched = ShellExecuteW(nullptr, needAdmin ? L"runas" : L"open",
                                               res->tempExePath.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(launched) > 32) {
                StopTestTone();
                StopVizCapture();
                SaveSettings();
                PostQuitMessage(0);
            } else {
                DeleteFileW(res->tempExePath.c_str());
                ShowTrayBalloon(L"Update canceled", L"Administrator permission is needed to update in Program Files.");
            }
            return 0;
        }

        case WM_QUERYENDSESSION:
        case WM_ENDSESSION:
            g_app.shuttingDown.store(true);
            StopTestTone();
            StopVizCapture();
            SaveSettings();
            ResetAllActiveEndpointsToCenter();
            return TRUE;

        case WM_CLOSE:
        case WM_DESTROY:
            g_app.shuttingDown.store(true);
            StopTestTone();
            StopVizCapture();
            SaveSettings();
            ResetAllActiveEndpointsToCenter();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace


int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    Gdiplus::GdiplusStartupInput gdiInput;
    Gdiplus::GdiplusStartup(&g_app.gdiplusToken, &gdiInput, nullptr);
    g_app.hInst = hInstance;

    std::wstring cmdLine = lpCmdLine ? std::wstring(lpCmdLine) : std::wstring();
    bool isAutoStart = (cmdLine.find(L"--startup") != std::wstring::npos);
    bool isUpdatedLaunch = (cmdLine.find(L"--updated") != std::wstring::npos);
    bool isPortableFlag = (cmdLine.find(L"--portable") != std::wstring::npos);

    // 1. Handle --apply-update "<targetExe>" (in-app updater or elevated manual update)
    if (cmdLine.find(L"--apply-update") != std::wstring::npos) {
        size_t q1 = cmdLine.find(L'"');
        size_t q2 = (q1 != std::wstring::npos) ? cmdLine.find(L'"', q1 + 1) : std::wstring::npos;
        if (q1 != std::wstring::npos && q2 != std::wstring::npos) {
            std::wstring targetExe = cmdLine.substr(q1 + 1, q2 - q1 - 1);
            std::wstring err;
            if (CopySelfToTarget(targetExe, err)) {
                bool isAll = (ToLowerBackslash(targetExe).find(L"\\program files") != std::wstring::npos);
                WriteInstallRecord(targetExe, isAll);
                if (IsStartupEnabled()) SetStartupEnabled(true, targetExe);
                ShellExecuteW(nullptr, L"open", targetExe.c_str(), L"--updated", GetParentDir(targetExe).c_str(), SW_SHOWNORMAL);
            }
        }
        Gdiplus::GdiplusShutdown(g_app.gdiplusToken);
        CoUninitialize();
        return 0;
    }

    // 2. Handle --install-elevated "<targetExe>" <shortcut01> <startup01>
    if (cmdLine.find(L"--install-elevated") != std::wstring::npos) {
        size_t q1 = cmdLine.find(L'"');
        size_t q2 = (q1 != std::wstring::npos) ? cmdLine.find(L'"', q1 + 1) : std::wstring::npos;
        if (q1 != std::wstring::npos && q2 != std::wstring::npos) {
            std::wstring targetExe = cmdLine.substr(q1 + 1, q2 - q1 - 1);
            std::wstring rest = cmdLine.substr(q2 + 1);
            bool mkShortcut = (rest.find(L"1") != std::wstring::npos);
            size_t firstFlag = rest.find_first_of(L"01");
            size_t secondFlag = (firstFlag != std::wstring::npos) ? rest.find_first_of(L"01", firstFlag + 1) : std::wstring::npos;
            if (firstFlag != std::wstring::npos) mkShortcut = (rest[firstFlag] == L'1');
            bool mkStartup = (secondFlag != std::wstring::npos && rest[secondFlag] == L'1');
            std::wstring err;
            if (CopySelfToTarget(targetExe, err)) {
                FinishInstallAndLaunch(targetExe, true, mkShortcut, mkStartup, false);
            }
        }
        Gdiplus::GdiplusShutdown(g_app.gdiplusToken);
        CoUninitialize();
        return 0;
    }

    // 3. Smart Self-Relocation: if launched manually outside an install folder (e.g. Downloads),
    //    offer 1-click Update (if already installed) or First-Run Setup (or Run Portable).
    bool runningAllUsers = false;
    bool alreadyInstalled = IsRunningFromInstalledLocation(runningAllUsers);
    if (!alreadyInstalled && !isAutoStart && !isUpdatedLaunch && !isPortableFlag) {
        std::wstring exExe, exVer;
        bool exAll = false;
        bool hasExisting = ReadInstallRecord(exExe, exAll, exVer);
        SetupOutcome out = RunSetupOrUpdateDialog(hInstance, hasExisting, exExe, exAll, exVer);
        if (out != SetupOutcome::RunPortable) {
            Gdiplus::GdiplusShutdown(g_app.gdiplusToken);
            CoUninitialize();
            return 0;
        }
    } else if (alreadyInstalled) {
        // Ensure Registry InstallPath & Version stay up to date
        WriteInstallRecord(GetSelfExePath(), runningAllUsers);
    }

    // 4. Clean up temp update file after relaunching with --updated
    if (isUpdatedLaunch) {
        std::wstring tmpUpd = GetTempUpdateExePath();
        if (_wcsicmp(tmpUpd.c_str(), GetSelfExePath().c_str()) != 0) {
            DeleteFileW(tmpUpd.c_str());
        }
    }

    HANDLE singleMutex = CreateMutexW(nullptr, TRUE, L"Local\\SoundBalance_SingleInstance_Mutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(kHostClass, kAppName);
        if (existing) {
            PostMessageW(existing, WM_SHOW_EXISTING_FLYOUT, 0, 0);
        }
        if (singleMutex) CloseHandle(singleMutex);
        return 0;
    }

    SelfHealStartupPath();
    LoadSettings();

    HICON appIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));

    WNDCLASSEXW hostWc{};
    hostWc.cbSize = sizeof(hostWc);
    hostWc.lpfnWndProc = HostWndProc;
    hostWc.hInstance = hInstance;
    hostWc.hIcon = appIcon;
    hostWc.lpszClassName = kHostClass;
    RegisterClassExW(&hostWc);

    WNDCLASSEXW flyWc{};
    flyWc.cbSize = sizeof(flyWc);
    flyWc.style = CS_DBLCLKS;
    flyWc.lpfnWndProc = FlyoutWndProc;
    flyWc.hInstance = hInstance;
    flyWc.hIcon = appIcon;
    flyWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    flyWc.lpszClassName = kFlyoutClass;
    RegisterClassExW(&flyWc);

    WNDCLASSEXW tipWc{};
    tipWc.cbSize = sizeof(tipWc);
    tipWc.lpfnWndProc = TipWndProc;
    tipWc.hInstance = hInstance;
    tipWc.lpszClassName = kTipClass;
    RegisterClassExW(&tipWc);

    WNDCLASSEXW noticeWc{};
    noticeWc.cbSize = sizeof(noticeWc);
    noticeWc.lpfnWndProc = NoticeWndProc;
    noticeWc.hInstance = hInstance;
    noticeWc.hIcon = appIcon;
    noticeWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    noticeWc.lpszClassName = kNoticeClass;
    RegisterClassExW(&noticeWc);

    g_app.hostHwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, kAppName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, hInstance, nullptr);
    g_app.flyoutHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
        kFlyoutClass, L"", WS_POPUP,
        0, 0, FLYOUT_W, FLYOUT_H,
        nullptr, nullptr, hInstance, nullptr);
    g_app.tipHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kTipClass, L"", WS_POPUP,
        0, 0, 58, 24,
        nullptr, nullptr, hInstance, nullptr);
    g_app.noticeHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
        kNoticeClass, L"Sound Balance", WS_POPUP,
        0, 0, NOTICE_W, NOTICE_H,
        nullptr, nullptr, hInstance, nullptr);

    DWORD cornerPref = DWMWCP_ROUND;
    DwmSetWindowAttribute(g_app.flyoutHwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    DwmSetWindowAttribute(g_app.tipHwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    DwmSetWindowAttribute(g_app.noticeHwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    ApplyDwmThemeToWindow(g_app.flyoutHwnd);
    ApplyDwmThemeToWindow(g_app.tipHwnd);
    ApplyDwmThemeToWindow(g_app.noticeHwnd);

    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&g_app.enumerator)))) {
        g_app.notifyClient = new DeviceNotificationClient(g_app.hostHwnd);
        g_app.enumerator->RegisterEndpointNotificationCallback(g_app.notifyClient);
        SyncActiveDeviceAndApplySaved();
    }

    g_app.trayIcon = reinterpret_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (!g_app.trayIcon) {
        g_app.trayIcon = CreateAppTrayIcon();
    }
    g_app.trayIconBypassed = CreateBypassedTrayIcon(g_app.trayIcon);

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_app.hostHwnd;
    nid.uID = TRAY_ICON_ID;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = g_app.trayIcon;
    wcscpy_s(nid.szTip, L"Sound Balance");
    Shell_NotifyIconW(NIM_ADD, &nid);

    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);

    StartUpdateCheck(false);

    if (isUpdatedLaunch) {
        ShowTrayBalloon(L"Sound Balance updated", std::wstring(L"Now running v") + kAppVersion + L".");
    } else if (!isAutoStart) {
        ShowNoticePopup();
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_app.shuttingDown.store(true);
    StopTestTone();
    StopVizCapture();
    ResetAllActiveEndpointsToCenter();
    Shell_NotifyIconW(NIM_DELETE, &nid);
    if (g_app.trayIcon) DestroyIcon(g_app.trayIcon);
    if (g_app.trayIconBypassed) DestroyIcon(g_app.trayIconBypassed);
    ReleaseSessionManager();
    if (g_app.enumerator) {
        if (g_app.notifyClient) {
            g_app.enumerator->UnregisterEndpointNotificationCallback(g_app.notifyClient);
            g_app.notifyClient->Release();
        }
        g_app.enumerator->Release();
    }
    Gdiplus::GdiplusShutdown(g_app.gdiplusToken);
    CoUninitialize();
    if (singleMutex) CloseHandle(singleMutex);
    return 0;
}