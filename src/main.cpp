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
#include <vector>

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
constexpr UINT ID_MENU_VERSION_HDR = 2001;
constexpr UINT ID_MENU_UPDATE = 2004;
constexpr UINT ID_MENU_ABOUT = 2005;
constexpr UINT ID_MENU_FEEDBACK = 2006;
constexpr UINT ID_MENU_VIZ_OFF = 2100;
constexpr UINT ID_MENU_VIZ_HORIZON = 2101;
constexpr UINT ID_MENU_VIZ_TRACK = 2102;
constexpr UINT ID_MENU_VIZ_HALO = 2103;
constexpr UINT ID_MENU_VIZ_WAVE = 2104;
constexpr UINT ID_MENU_VIZ_MIRROR = 2105;
constexpr UINT ID_MENU_VIZ_EDGE = 2106;
constexpr UINT ID_MENU_VIZ_SPARKS = 2107;
constexpr UINT ID_MENU_VIZ_SCOPE = 2108;
constexpr UINT ID_MENU_VIZ_AURA = 2109;

enum VizMode : int {
    VIZ_OFF = 0,
    VIZ_HORIZON = 1,
    VIZ_TRACK_GLOW = 2,
    VIZ_THUMB_HALO = 3,
    VIZ_LIQUID_WAVE = 4,
    VIZ_MIRROR_WAVE = 5,
    VIZ_EDGE_GLOW = 6,
    VIZ_SPARKS = 7,
    VIZ_WAVEFORM = 8,
    VIZ_AURA = 9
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
const wchar_t* kAppVersion = L"1.3.0";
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
const wchar_t* kUninstallRegPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\SoundBalance";
const wchar_t* kUninstallClass = L"SoundBalanceUninstallWnd";

constexpr GUID kSubFormatFloat = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
constexpr GUID kSubFormatPcm   = { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

// -----------------------------------------------------------------------------
// Audio Graph data model
//   VizInput : produced by the WASAPI capture thread (real FFT / envelope analysis)
//   VizState : advanced on the UI timer with dt-based physics (springs, gravity, waves)
// All values are display-scaled to 0..1 unless noted otherwise.
// -----------------------------------------------------------------------------
constexpr size_t VIZ_SCOPE_N = 96;
constexpr size_t VIZ_WAVE_N = 48;
constexpr size_t VIZ_PARTICLES = 56;
constexpr size_t VIZ_RIPPLES = 4;

struct VizInput {
    std::array<float, VIZ_BANDS> mono{};   // log-spaced spectrum of the L+R mix (bass -> treble)
    std::array<float, VIZ_BANDS> left{};   // same, left channel only
    std::array<float, VIZ_BANDS> right{};  // same, right channel only
    std::array<float, VIZ_SCOPE_N> scope{}; // trigger-aligned waveform, -1..1
    float peakL = 0.0f;                    // channel peak since last analysis
    float peakR = 0.0f;
    float rmsL = 0.0f;                     // channel RMS since last analysis (VU-like body of the meter)
    float rmsR = 0.0f;
    float level = 0.0f;                    // overall loudness (RMS based)
    float bass = 0.0f;                     // low-latency bass envelope (time domain)
    float centroid = 0.5f;                 // spectral centroid, 0 = bass .. 1 = treble
    float beatStrength = 0.0f;             // strength of the most recent kick
    uint32_t beatSeq = 0;                  // increments on every detected kick
};

struct VizState {
    struct Bars {
        std::array<float, VIZ_BANDS> h{};     // bar height
        std::array<float, VIZ_BANDS> v{};     // fall velocity (gravity)
        std::array<float, VIZ_BANDS> cap{};   // peak-hold cap height
        std::array<float, VIZ_BANDS> capV{};  // cap fall velocity
        std::array<float, VIZ_BANDS> capT{};  // cap hold timer
    };
    struct Ripple { float age = 0.0f; float life = 1.0f; float str = 0.0f; bool on = false; };
    struct Particle { float x = 0.0f; float y = 0.0f; float vx = 0.0f; float vy = 0.0f; float age = 0.0f; float life = 1.0f; float r = 1.0f; bool on = false; };

    double lastTime = 0.0;
    bool primed = false;
    float time = 0.0f;

    Bars mono;
    Bars left;
    Bars right;

    float lvlL = 0.0f, lvlR = 0.0f;           // stereo meter ballistics (RMS body)
    float pkL = 0.0f, pkR = 0.0f;             // fast peak followers feeding the hold markers
    float holdL = 0.0f, holdR = 0.0f;         // peak-hold markers
    float holdVL = 0.0f, holdVR = 0.0f;
    float holdTL = 0.0f, holdTR = 0.0f;
    float level = 0.0f;
    float bass = 0.0f;
    float centroid = 0.5f;

    float kick = 0.0f, kickV = 0.0f;          // thumb halo spring
    std::array<Ripple, VIZ_RIPPLES> ripples{};
    uint32_t lastBeat = 0;

    std::array<float, VIZ_WAVE_N> waveH{}, waveV{};   // liquid surface (front)
    std::array<float, VIZ_WAVE_N> backH{}, backV{};   // liquid surface (back)

    std::array<Particle, VIZ_PARTICLES> parts{};
    std::array<float, VIZ_BANDS> prevTarget{};
    float emitAcc = 0.0f;
    uint32_t rng = 0x9E3779B9u;

    std::array<float, VIZ_SCOPE_N> scope{};   // phosphor-smoothed waveform
    std::array<float, VIZ_SCOPE_N> trail1{};  // afterglow traces
    std::array<float, VIZ_SCOPE_N> trail2{};
    float trailT = 0.0f;

    std::array<float, 3> auraE{}, auraEV{};   // bass / mid / treble blob energy springs
    std::array<float, 3> auraX{}, auraXV{};   // blob horizontal positions (0..1)
};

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
    VizInput vizIn;   // latest analysis from the capture thread (guarded by stateMutex)
    VizState vizSt;   // physics state advanced by the UI animation timer (guarded by stateMutex)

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
            if (p < content.size() && content[p] >= '0' && content[p] <= static_cast<char>('0' + VIZ_AURA)) {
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
// Audio Graph DSP
//   * multi-resolution FFT -> log-spaced bands (long windows for bass, short for treble)
//   * stereo spectra from a single complex FFT (L on the real part, R on the imaginary part)
//   * time-domain peak / RMS metering, low-latency bass envelope and kick detection
//   * trigger-aligned oscilloscope snapshot
// -----------------------------------------------------------------------------
constexpr double kVizPi = 3.14159265358979323846;

struct VizFftPlan {
    int n = 0;
    float winSum = 1.0f;
    std::vector<float> win;
    std::vector<float> cosT;
    std::vector<float> sinT;
    std::vector<float> re;
    std::vector<float> im;
    std::vector<uint32_t> rev;

    void Init(int size) {
        n = size;
        win.assign(static_cast<size_t>(n), 0.0f);
        cosT.assign(static_cast<size_t>(n / 2), 0.0f);
        sinT.assign(static_cast<size_t>(n / 2), 0.0f);
        re.assign(static_cast<size_t>(n), 0.0f);
        im.assign(static_cast<size_t>(n), 0.0f);
        rev.assign(static_cast<size_t>(n), 0u);

        double sum = 0.0;
        for (int i = 0; i < n; ++i) {
            double w = 0.5 - 0.5 * std::cos(2.0 * kVizPi * static_cast<double>(i) / static_cast<double>(n));
            win[static_cast<size_t>(i)] = static_cast<float>(w);
            sum += w;
        }
        winSum = static_cast<float>(sum);
        for (int k = 0; k < n / 2; ++k) {
            double a = 2.0 * kVizPi * static_cast<double>(k) / static_cast<double>(n);
            cosT[static_cast<size_t>(k)] = static_cast<float>(std::cos(a));
            sinT[static_cast<size_t>(k)] = static_cast<float>(std::sin(a));
        }
        int bits = 0;
        while ((1 << bits) < n) ++bits;
        for (int i = 0; i < n; ++i) {
            uint32_t r = 0;
            uint32_t x = static_cast<uint32_t>(i);
            for (int b = 0; b < bits; ++b) {
                r = (r << 1) | (x & 1u);
                x >>= 1;
            }
            rev[static_cast<size_t>(i)] = r;
        }
    }

    // In-place forward complex FFT of (re, im).
    void Forward() {
        for (int i = 0; i < n; ++i) {
            int j = static_cast<int>(rev[static_cast<size_t>(i)]);
            if (j > i) {
                std::swap(re[static_cast<size_t>(i)], re[static_cast<size_t>(j)]);
                std::swap(im[static_cast<size_t>(i)], im[static_cast<size_t>(j)]);
            }
        }
        for (int len = 2; len <= n; len <<= 1) {
            int half = len >> 1;
            int step = n / len;
            for (int i = 0; i < n; i += len) {
                for (int k = 0; k < half; ++k) {
                    float wr = cosT[static_cast<size_t>(k * step)];
                    float wi = -sinT[static_cast<size_t>(k * step)];
                    size_t a = static_cast<size_t>(i + k);
                    size_t b = a + static_cast<size_t>(half);
                    float tr = re[b] * wr - im[b] * wi;
                    float ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr;
                    im[b] = im[a] - ti;
                    re[a] += tr;
                    im[a] += ti;
                }
            }
        }
    }
};

struct VizBiquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;

    void SetLowPass(double fs, double fc, double q) {
        double w0 = 2.0 * kVizPi * fc / fs;
        double alpha = std::sin(w0) / (2.0 * q);
        double cw = std::cos(w0);
        double a0 = 1.0 + alpha;
        b0 = ((1.0 - cw) * 0.5) / a0;
        b1 = (1.0 - cw) / a0;
        b2 = b0;
        a1 = (-2.0 * cw) / a0;
        a2 = (1.0 - alpha) / a0;
        z1 = z2 = 0.0;
    }
    float Process(float xf) {
        double x = static_cast<double>(xf);
        double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return static_cast<float>(y);
    }
};

class VizAnalyzer {
public:
    void Init(double sampleRate) {
        rate_ = (std::max)(8000.0, sampleRate);

        int nl = 512;
        while (static_cast<double>(nl) < rate_ * 0.075 && nl < 32768) nl <<= 1;
        for (int p = 0; p < kPlans; ++p) {
            plans_[p].Init((std::max)(256, nl >> p));
        }
        ringSize_ = static_cast<size_t>(nl);
        ringMask_ = ringSize_ - 1u;
        ringL_.assign(ringSize_, 0.0f);
        ringR_.assign(ringSize_, 0.0f);
        for (int p = 0; p < kPlans; ++p) {
            size_t half = static_cast<size_t>(plans_[p].n / 2);
            pm_[p].assign(half, 0.0f);
            pl_[p].assign(half, 0.0f);
            pr_[p].assign(half, 0.0f);
        }

        // Log-spaced band centres with overlapping triangular responses (partition of unity).
        const double lo = 40.0;
        const double hi = (std::min)(16000.0, rate_ * 0.45);
        const double r = std::pow(hi / lo, 1.0 / static_cast<double>(VIZ_BANDS));
        const double lnr = std::log(r);
        for (size_t b = 0; b < VIZ_BANDS; ++b) {
            double fc = lo * std::pow(r, static_cast<double>(b) + 0.5);
            tilt_[b] = static_cast<float>(1.5 * std::log2(fc / 1000.0));

            // pick the shortest window that still resolves this band (>= ~1.5 bins per half width)
            double halfHz = fc * (r - 1.0);
            int plan = 0;
            for (int p = kPlans - 1; p >= 0; --p) {
                double df = rate_ / static_cast<double>(plans_[p].n);
                if (halfHz >= 1.5 * df) { plan = p; break; }
            }
            Tap& tap = taps_[b];
            tap.plan = plan;
            tap.k0 = 0;
            tap.w.clear();
            planUsed_[plan] = true;

            const int n = plans_[plan].n;
            const double df = rate_ / static_cast<double>(n);
            int first = -1;
            std::vector<float> ws;
            for (int k = 1; k < n / 2; ++k) {
                double acc = 0.0;
                for (int sub = 0; sub < 8; ++sub) {
                    double f = (static_cast<double>(k) - 0.5 + (static_cast<double>(sub) + 0.5) / 8.0) * df;
                    double tri = 1.0 - std::fabs(std::log(f / fc)) / lnr;
                    if (tri > 0.0) acc += tri;
                }
                float wgt = static_cast<float>(acc / 8.0);
                if (wgt > 1e-4f) {
                    if (first < 0) first = k;
                    ws.push_back(wgt);
                } else if (first >= 0) {
                    break;
                }
            }
            tap.k0 = (first < 0) ? 1 : first;
            tap.w = ws;
        }

        // Bass envelope: 4th-order Butterworth low-pass (Linkwitz-ish) at 140 Hz
        bassLp0_.SetLowPass(rate_, 140.0, 0.5412);
        bassLp1_.SetLowPass(rate_, 140.0, 1.3066);
        bassAtk_ = 1.0 - std::exp(-1.0 / (rate_ * 0.008));
        bassRel_ = 1.0 - std::exp(-1.0 / (rate_ * 0.045));

        scopeWin_ = static_cast<size_t>(std::lround(rate_ * 0.024));
        scopeWin_ = (std::max)(scopeWin_, VIZ_SCOPE_N);
        scopeSearch_ = static_cast<size_t>(std::lround(rate_ * 0.025));
        if (scopeWin_ + scopeSearch_ + 4u > ringSize_) {
            scopeSearch_ = (ringSize_ > scopeWin_ + 4u) ? (ringSize_ - scopeWin_ - 4u) : 0u;
        }
        Reset();
    }

    void Reset() {
        std::fill(ringL_.begin(), ringL_.end(), 0.0f);
        std::fill(ringR_.begin(), ringR_.end(), 0.0f);
        pos_ = 0;
        zeroRun_ = ringSize_;
        peakL_ = peakR_ = 0.0f;
        sumL_ = sumR_ = 0.0;
        count_ = 0;
        bassMs_ = 0.0;
        agcBand_ = -54.0f;
        agcLvl_ = -40.0f;
        agcBass_ = -46.0f;
        scopeRef_ = 0.05f;
        troughBass_ = 0.0f;
        peakBass_ = 0.02f;
        prevBass_ = 0.0f;
        clock_ = 0.0;
        lastBeat_ = -10.0;
        beatSeq_ = 0;
        beatStrength_ = 0.0f;
        bassLp0_.z1 = bassLp0_.z2 = bassLp1_.z1 = bassLp1_.z2 = 0.0;
    }

    // Append n stereo frames (floats in -1..1).
    void Push(const float* l, const float* r, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            float a = l[i];
            float b = r[i];
            ringL_[pos_] = a;
            ringR_[pos_] = b;
            pos_ = (pos_ + 1u) & ringMask_;

            float aa = std::fabs(a);
            float bb = std::fabs(b);
            if (aa > peakL_) peakL_ = aa;
            if (bb > peakR_) peakR_ = bb;
            sumL_ += static_cast<double>(a) * a;
            sumR_ += static_cast<double>(b) * b;
            ++count_;

            float m = 0.5f * (a + b);
            float y = bassLp1_.Process(bassLp0_.Process(m));
            double y2 = static_cast<double>(y) * y;
            bassMs_ += (y2 - bassMs_) * ((y2 > bassMs_) ? bassAtk_ : bassRel_);

            if (aa + bb > 1e-7f) zeroRun_ = 0;
            else if (zeroRun_ < ringSize_) ++zeroRun_;
        }
    }

    void PushSilence(size_t n) {
        n = (std::min)(n, ringSize_);
        for (size_t i = 0; i < n; ++i) {
            ringL_[pos_] = 0.0f;
            ringR_[pos_] = 0.0f;
            pos_ = (pos_ + 1u) & ringMask_;
            double y2 = 0.0;
            bassLp1_.Process(bassLp0_.Process(0.0f));
            bassMs_ += (y2 - bassMs_) * bassRel_;
            ++count_;
        }
        zeroRun_ = (std::min)(zeroRun_ + n, ringSize_);
    }

    void Process(float dt, VizInput& o) {
        dt = std::clamp(dt, 0.001f, 0.1f);
        clock_ += static_cast<double>(dt);

        const bool silent = (zeroRun_ >= ringSize_);
        std::array<float, VIZ_BANDS> dbM{}, dbL{}, dbR{};
        dbM.fill(-120.0f);
        dbL.fill(-120.0f);
        dbR.fill(-120.0f);

        if (!silent) {
            for (int p = 0; p < kPlans; ++p) {
                if (!planUsed_[p]) continue;
                RunPlan(p);
                const float norm = 4.0f / (plans_[p].winSum * plans_[p].winSum) / 1.5f;
                for (size_t b = 0; b < VIZ_BANDS; ++b) {
                    const Tap& tap = taps_[b];
                    if (tap.plan != p) continue;
                    float em = 0.0f, el = 0.0f, er = 0.0f;
                    const size_t half = pm_[p].size();
                    for (size_t j = 0; j < tap.w.size(); ++j) {
                        size_t k = static_cast<size_t>(tap.k0) + j;
                        if (k >= half) break;
                        float wgt = tap.w[j];
                        em += wgt * pm_[p][k];
                        el += wgt * pl_[p][k];
                        er += wgt * pr_[p][k];
                    }
                    dbM[b] = 10.0f * std::log10((std::max)(em * norm, 1e-14f)) + tilt_[b];
                    dbL[b] = 10.0f * std::log10((std::max)(el * norm, 1e-14f)) + tilt_[b];
                    dbR[b] = 10.0f * std::log10((std::max)(er * norm, 1e-14f)) + tilt_[b];
                }
            }
        }

        // ---- spectrum -> 0..1 with a slow automatic reference so quiet playback stays lively ----
        float maxDb = -120.0f;
        for (size_t b = 0; b < VIZ_BANDS; ++b) maxDb = (std::max)(maxDb, dbM[b]);
        if (maxDb > agcBand_) agcBand_ += (maxDb - agcBand_) * (1.0f - std::exp(-dt / 0.045f));
        else agcBand_ -= 4.0f * dt;
        agcBand_ = (std::max)(agcBand_, -54.0f);

        constexpr float kRange = 46.0f;
        auto mapBand = [&](float db) {
            float x = std::clamp((db - (agcBand_ - kRange)) / kRange, 0.0f, 1.0f);
            float gate = std::clamp((db + 86.0f) / 14.0f, 0.0f, 1.0f);
            return std::pow(x, 1.3f) * gate;   // mild expansion: loud bands stand out from the floor
        };
        float sumW = 0.0f, sumWX = 0.0f;
        for (size_t b = 0; b < VIZ_BANDS; ++b) {
            o.mono[b] = mapBand(dbM[b]);
            o.left[b] = mapBand(dbL[b]);
            o.right[b] = mapBand(dbR[b]);
            float w2 = o.mono[b] * o.mono[b];
            sumW += w2;
            sumWX += w2 * (static_cast<float>(b) / static_cast<float>(VIZ_BANDS - 1));
        }
        o.centroid = (sumW > 1e-4f) ? (sumWX / sumW) : 0.5f;

        // ---- time-domain metering ----
        float pkL = peakL_, pkR = peakR_;
        float rms = 0.0f, rmsL = 0.0f, rmsR = 0.0f;
        if (count_ > 0) {
            rms = static_cast<float>(std::sqrt(0.5 * (sumL_ + sumR_) / static_cast<double>(count_)));
            rmsL = static_cast<float>(std::sqrt(sumL_ / static_cast<double>(count_)));
            rmsR = static_cast<float>(std::sqrt(sumR_ / static_cast<double>(count_)));
        }
        peakL_ = peakR_ = 0.0f;
        sumL_ = sumR_ = 0.0;
        count_ = 0;

        auto toDb = [](float a) { return 20.0f * std::log10((std::max)(a, 1e-7f)); };
        float pkDb = toDb((std::max)(pkL, pkR));
        if (pkDb > agcLvl_) agcLvl_ += (pkDb - agcLvl_) * (1.0f - std::exp(-dt / 0.04f));
        else agcLvl_ -= 2.5f * dt;
        agcLvl_ = (std::max)(agcLvl_, -40.0f);

        auto mapLvl = [&](float db, float ref, float range) {
            float x = std::clamp((db - (ref - range)) / range, 0.0f, 1.0f);
            float gate = std::clamp((db + 80.0f) / 12.0f, 0.0f, 1.0f);
            return x * gate;
        };
        o.peakL = mapLvl(toDb(pkL), agcLvl_, 40.0f);
        o.peakR = mapLvl(toDb(pkR), agcLvl_, 40.0f);
        o.rmsL = mapLvl(toDb(rmsL), agcLvl_ - 3.0f, 26.0f);
        o.rmsR = mapLvl(toDb(rmsR), agcLvl_ - 3.0f, 26.0f);
        o.level = mapLvl(toDb(rms), agcLvl_ - 12.0f, 30.0f);

        // ---- bass envelope + kick detection (low latency, independent of FFT size) ----
        float env = static_cast<float>(std::sqrt((std::max)(bassMs_, 0.0)));
        float bDb = toDb(env);
        if (bDb > agcBass_) agcBass_ += (bDb - agcBass_) * (1.0f - std::exp(-dt / 0.05f));
        else agcBass_ -= 2.5f * dt;
        agcBass_ = (std::max)(agcBass_, -46.0f);
        o.bass = mapLvl(bDb, agcBass_, 24.0f);

        // A kick is a fast rise out of a recent trough that is also strong relative to recent kicks.
        // Sustained bass, steady tones and noise do not satisfy that, so they do not retrigger.
        if (env < troughBass_) troughBass_ = env;
        else troughBass_ += (env - troughBass_) * (1.0f - std::exp(-dt / 0.12f));
        peakBass_ = (std::max)(env, (std::max)(0.01f, peakBass_ * std::exp(-dt / 2.5f)));
        bool rising = env > prevBass_ * 1.02f + 1e-5f;
        if (env > 1.9f * troughBass_ + 0.003f && env > 0.30f * peakBass_ && env > 0.004f &&
            rising && (clock_ - lastBeat_) > 0.14) {
            ++beatSeq_;
            lastBeat_ = clock_;
            beatStrength_ = std::clamp(0.35f + 0.65f * (env / peakBass_), 0.35f, 1.0f);
        }
        prevBass_ = env;
        o.beatSeq = beatSeq_;
        o.beatStrength = beatStrength_;

        // ---- oscilloscope snapshot ----
        BuildScope(dt, silent, o);
    }

private:
    static constexpr int kPlans = 4;
    struct Tap { int plan = 0; int k0 = 1; std::vector<float> w; };

    void RunPlan(int p) {
        VizFftPlan& pl = plans_[p];
        const int n = pl.n;
        const size_t base = pos_ + ringSize_ - static_cast<size_t>(n);
        for (int i = 0; i < n; ++i) {
            size_t idx = (base + static_cast<size_t>(i)) & ringMask_;
            float w = pl.win[static_cast<size_t>(i)];
            pl.re[static_cast<size_t>(i)] = ringL_[idx] * w;
            pl.im[static_cast<size_t>(i)] = ringR_[idx] * w;
        }
        pl.Forward();

        const int half = n / 2;
        for (int k = 1; k < half; ++k) {
            size_t a = static_cast<size_t>(k);
            size_t m = static_cast<size_t>(n - k);
            float lr = 0.5f * (pl.re[a] + pl.re[m]);
            float li = 0.5f * (pl.im[a] - pl.im[m]);
            float rr = 0.5f * (pl.im[a] + pl.im[m]);
            float ri = -0.5f * (pl.re[a] - pl.re[m]);
            float mr = 0.5f * (lr + rr);
            float mi = 0.5f * (li + ri);
            pl_[p][a] = lr * lr + li * li;
            pr_[p][a] = rr * rr + ri * ri;
            pm_[p][a] = mr * mr + mi * mi;
        }
    }

    float MonoBack(size_t back) const {
        size_t idx = (pos_ + ringSize_ - 1u - back) & ringMask_;
        return 0.5f * (ringL_[idx] + ringR_[idx]);
    }

    void BuildScope(float dt, bool silent, VizInput& o) {
        if (silent) {
            o.scope.fill(0.0f);
            scopeRef_ = (std::max)(0.05f, scopeRef_ * std::exp(-dt / 0.8f));
            return;
        }
        // newest-first indexing: sample(back) with back = 0 being the newest sample
        // choose the most recent rising zero crossing so periodic signals hold still
        size_t off = 0;
        for (size_t cand = 0; cand <= scopeSearch_; ++cand) {
            size_t bs = scopeWin_ + cand;
            float older = 0.25f * (MonoBack(bs + 1) + 2.0f * MonoBack(bs) + MonoBack(bs - 1));
            float newer = 0.25f * (MonoBack(bs) + 2.0f * MonoBack(bs - 1) + MonoBack(bs - 2));
            if (older <= 0.0f && newer > 0.0f) { off = cand; break; }
        }
        const size_t start = scopeWin_ + off;
        const size_t block = (std::max)(static_cast<size_t>(1), scopeWin_ / VIZ_SCOPE_N);
        float peak = 0.0f;
        std::array<float, VIZ_SCOPE_N> raw{};
        for (size_t j = 0; j < VIZ_SCOPE_N; ++j) {
            float acc = 0.0f;
            for (size_t t = 0; t < block; ++t) {
                size_t back = start - (std::min)(start, j * block + t);
                acc += MonoBack(back);
            }
            raw[j] = acc / static_cast<float>(block);
            peak = (std::max)(peak, std::fabs(raw[j]));
        }
        if (peak > scopeRef_) scopeRef_ = peak;
        else scopeRef_ = (std::max)(0.05f, scopeRef_ * std::exp(-dt / 1.1f));
        const float inv = 1.0f / (std::max)(0.05f, scopeRef_ * 0.8f);
        for (size_t j = 0; j < VIZ_SCOPE_N; ++j) {
            float v = raw[j] * inv;
            float lifted = std::copysign(std::pow(std::fabs(v), 0.72f), v);   // lift quiet detail
            o.scope[j] = std::clamp(lifted, -1.2f, 1.2f);
        }
    }

    double rate_ = 48000.0;
    VizFftPlan plans_[kPlans];
    bool planUsed_[kPlans] = { false, false, false, false };
    std::vector<float> pm_[kPlans], pl_[kPlans], pr_[kPlans];
    std::array<Tap, VIZ_BANDS> taps_{};
    std::array<float, VIZ_BANDS> tilt_{};

    std::vector<float> ringL_, ringR_;
    size_t ringSize_ = 0;
    size_t ringMask_ = 0;
    size_t pos_ = 0;
    size_t zeroRun_ = 0;

    float peakL_ = 0.0f, peakR_ = 0.0f;
    double sumL_ = 0.0, sumR_ = 0.0;
    size_t count_ = 0;

    VizBiquad bassLp0_, bassLp1_;
    double bassAtk_ = 0.01, bassRel_ = 0.001;
    double bassMs_ = 0.0;
    float troughBass_ = 0.0f, peakBass_ = 0.02f, prevBass_ = 0.0f;
    double clock_ = 0.0, lastBeat_ = -10.0;
    uint32_t beatSeq_ = 0;
    float beatStrength_ = 0.0f;

    float agcBand_ = -54.0f, agcLvl_ = -40.0f, agcBass_ = -46.0f;
    float scopeRef_ = 0.05f;
    size_t scopeWin_ = 1024, scopeSearch_ = 1024;
};

// -----------------------------------------------------------------------------
// Audio Graph physics
//   Advanced from the UI timer with the real elapsed time (dt), so motion looks the same
//   at 30, 60 or 144 fps: gravity falloff + peak caps, damped springs, a 1-D wave
//   equation for the liquid, and a small particle system.
// -----------------------------------------------------------------------------
inline float VizRand01(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return static_cast<float>(s & 0xFFFFFFu) / 16777216.0f;
}

inline float VizFollow(float cur, float target, float dt, float tauUp, float tauDown) {
    float tau = (target > cur) ? tauUp : tauDown;
    return cur + (target - cur) * (1.0f - std::exp(-dt / tau));
}

// Bars rise quickly and fall under gravity; caps hold briefly, then fall faster than a bar would.
inline void VizStepBars(VizState::Bars& b, const std::array<float, VIZ_BANDS>& tgt, float dt) {
    const float atk = 1.0f - std::exp(-dt / 0.026f);
    constexpr float kBarGravity = 7.0f;   // a full-height bar drops in ~0.5 s
    constexpr float kCapGravity = 2.8f;
    constexpr float kCapHold = 0.30f;
    for (size_t i = 0; i < VIZ_BANDS; ++i) {
        float t = std::clamp(tgt[i], 0.0f, 1.0f);
        float& h = b.h[i];
        float& v = b.v[i];
        if (t >= h) {
            h += (t - h) * atk;
            v = 0.0f;
        } else {
            v += kBarGravity * dt;
            h -= v * dt;
            if (h <= t) { h = t; v = 0.0f; }
        }
        float& c = b.cap[i];
        if (h >= c) {
            c = h;
            b.capT[i] = 0.0f;
            b.capV[i] = 0.0f;
        } else {
            b.capT[i] += dt;
            if (b.capT[i] > kCapHold) {
                b.capV[i] += kCapGravity * dt;
                c -= b.capV[i] * dt;
                if (c <= h) { c = h; b.capV[i] = 0.0f; }
            }
        }
    }
}

inline void VizStepHold(float level, float& hold, float& holdV, float& holdT, float dt) {
    if (level >= hold) {
        hold = level;
        holdV = 0.0f;
        holdT = 0.0f;
        return;
    }
    holdT += dt;
    if (holdT > 0.55f) {
        holdV += 3.2f * dt;
        hold -= holdV * dt;
        if (hold <= level) { hold = level; holdV = 0.0f; }
    }
}

// Damped spring chain (discretised wave equation): every column is pulled toward its swell target,
// coupled to its neighbours so disturbances travel, and damped. Sub-stepped so it stays stable for any dt.
inline void VizStepWave(std::array<float, VIZ_WAVE_N>& h, std::array<float, VIZ_WAVE_N>& v,
                        const std::array<float, VIZ_WAVE_N>& swell, float dt, float K, float C2, float D) {
    const int sub = (std::max)(1, static_cast<int>(std::ceil(dt / 0.006f)));
    const float d = dt / static_cast<float>(sub);
    for (int s = 0; s < sub; ++s) {
        for (size_t i = 0; i < VIZ_WAVE_N; ++i) {
            float l = h[(i == 0) ? 0 : i - 1];
            float r = h[(i + 1 >= VIZ_WAVE_N) ? VIZ_WAVE_N - 1 : i + 1];
            float a = K * (swell[i] - h[i]) + C2 * (l + r - 2.0f * h[i]) - D * v[i];
            v[i] += a * d;
        }
        for (size_t i = 0; i < VIZ_WAVE_N; ++i) {
            h[i] += v[i] * d;
            h[i] = std::clamp(h[i], -1.0f, 2.0f);
        }
    }
}

inline void VizStepSpring(float& x, float& v, float target, float k, float c, float dt) {
    const int sub = (std::max)(1, static_cast<int>(std::ceil(dt / 0.008f)));
    const float d = dt / static_cast<float>(sub);
    for (int s = 0; s < sub; ++s) {
        float a = k * (target - x) - c * v;
        v += a * d;
        x += v * d;
    }
}

inline void VizStep(VizState& st, const VizInput& in, int mode, float dt) {
    dt = std::clamp(dt, 0.001f, 0.05f);
    st.time += dt;
    if (st.time > 4096.0f) st.time -= 4096.0f;

    // ---- spectrum bars (mono + stereo) ----
    VizStepBars(st.mono, in.mono, dt);
    VizStepBars(st.left, in.left, dt);
    VizStepBars(st.right, in.right, dt);

    // ---- stereo meters ----
    st.lvlL = VizFollow(st.lvlL, in.rmsL, dt, 0.020f, 0.18f);
    st.lvlR = VizFollow(st.lvlR, in.rmsR, dt, 0.020f, 0.18f);
    st.pkL = VizFollow(st.pkL, in.peakL, dt, 0.004f, 0.10f);
    st.pkR = VizFollow(st.pkR, in.peakR, dt, 0.004f, 0.10f);
    VizStepHold((std::max)(st.pkL, st.lvlL), st.holdL, st.holdVL, st.holdTL, dt);
    VizStepHold((std::max)(st.pkR, st.lvlR), st.holdR, st.holdVR, st.holdTR, dt);
    st.level = VizFollow(st.level, in.level, dt, 0.030f, 0.22f);
    st.bass = VizFollow(st.bass, in.bass, dt, 0.008f, 0.14f);
    st.centroid = VizFollow(st.centroid, in.centroid, dt, 0.14f, 0.14f);

    // ---- thumb halo: spring pushed by bass, kicked by detected beats ----
    VizStepSpring(st.kick, st.kickV, 0.85f * st.bass + 0.15f * st.level, 170.0f, 13.0f, dt);
    st.kick = std::clamp(st.kick, -0.3f, 1.6f);
    st.kickV = std::clamp(st.kickV, -14.0f, 14.0f);
    if (in.beatSeq != st.lastBeat) {
        st.lastBeat = in.beatSeq;
        st.kickV += 5.0f * in.beatStrength;
        size_t slot = 0;
        float oldest = -1.0f;
        for (size_t i = 0; i < VIZ_RIPPLES; ++i) {
            if (!st.ripples[i].on) { slot = i; oldest = 1e9f; break; }
            if (st.ripples[i].age > oldest) { oldest = st.ripples[i].age; slot = i; }
        }
        st.ripples[slot].on = true;
        st.ripples[slot].age = 0.0f;
        st.ripples[slot].str = in.beatStrength;
        st.ripples[slot].life = 0.62f + 0.30f * in.beatStrength;
    }
    for (auto& rp : st.ripples) {
        if (!rp.on) continue;
        rp.age += dt;
        if (rp.age >= rp.life) rp.on = false;
    }

    // ---- positive spectral change per band (drives liquid impulses and sparks) ----
    std::array<float, VIZ_BANDS> flux{};
    float fluxSum = 0.0f;
    for (size_t b = 0; b < VIZ_BANDS; ++b) {
        flux[b] = (std::max)(0.0f, in.mono[b] - st.prevTarget[b]);
        fluxSum += flux[b];
        st.prevTarget[b] = in.mono[b];
    }

    // ---- liquid wave ----
    // Layout mirrors the spectrum around the centre: bass in the middle, treble toward the edges,
    // left half driven by the left channel and right half by the right channel.
    if (mode == VIZ_LIQUID_WAVE) {
        auto bandAvg = [&](size_t a0, size_t b0) {
            float acc = 0.0f;
            for (size_t i = a0; i < b0; ++i) acc += st.mono.h[i];
            return acc / static_cast<float>(b0 - a0);
        };
        const float bassE = bandAvg(0, 6), midE = bandAvg(6, 14), hiE = bandAvg(14, VIZ_BANDS);
        const float A1 = 0.05f + 0.22f * bassE, A2 = 0.022f + 0.15f * midE, A3 = 0.010f + 0.12f * hiE;
        const float ph1 = st.time * (1.5f + 2.4f * st.level);
        const float ph2 = st.time * (3.1f + 3.0f * st.level);
        const float ph3 = st.time * (5.8f + 4.0f * st.level);
        constexpr float kTau = 6.2831853f;

        std::array<float, VIZ_WAVE_N> swell{}, kickIn{}, backSwell{};
        for (size_t i = 0; i < VIZ_WAVE_N; ++i) {
            float u = static_cast<float>(i) / static_cast<float>(VIZ_WAVE_N - 1);
            float d = std::fabs(u - 0.5f) * 2.0f;                       // 0 at centre .. 1 at the edges
            float pos = d * static_cast<float>(VIZ_BANDS - 1);
            size_t i0 = static_cast<size_t>(pos);
            size_t i1 = (std::min)(VIZ_BANDS - 1, i0 + 1);
            float f = pos - static_cast<float>(i0);
            const auto& side = (u < 0.5f) ? st.left.h : st.right.h;
            float lvl = side[i0] * (1.0f - f) + side[i1] * f;
            float fl = flux[i0] * (1.0f - f) + flux[i1] * f;
            float swim = A1 * std::sin(kTau * 1.3f * u - ph1) + A2 * std::sin(kTau * 3.1f * u + ph2) + A3 * std::sin(kTau * 6.4f * u - ph3);
            float idle = 0.045f + 0.025f * std::sin(st.time * 0.9f - u * 4.0f);
            swell[i] = lvl * 0.78f + swim + idle;
            kickIn[i] = fl;
            backSwell[i] = (0.14f + 0.50f * st.bass + 0.20f * st.level) * (0.55f + 0.45f * std::sin(st.time * 0.8f + u * 5.0f + 1.3f));
        }
        for (size_t i = 0; i < VIZ_WAVE_N; ++i) st.waveV[i] += 9.0f * kickIn[i];
        VizStepWave(st.waveH, st.waveV, swell, dt, 110.0f, 800.0f, 8.5f);
        VizStepWave(st.backH, st.backV, backSwell, dt, 26.0f, 520.0f, 4.0f);
    }

    // ---- sparks ----
    if (mode == VIZ_SPARKS) {
        float rate = 2.0f + 8.0f * st.level * st.level + 42.0f * fluxSum / (dt * 60.0f);
        st.emitAcc += rate * dt;
        int guard = 0;
        while (st.emitAcc >= 1.0f && guard++ < 6) {
            st.emitAcc -= 1.0f;
            // choose the emitting band: weighted by new energy first, loudness second
            float total = 0.0f;
            std::array<float, VIZ_BANDS> wgt{};
            for (size_t b = 0; b < VIZ_BANDS; ++b) {
                wgt[b] = flux[b] * 6.0f + 0.10f * in.mono[b] * in.mono[b];
                total += wgt[b];
            }
            if (total < 1e-4f) { st.emitAcc = 0.0f; break; }
            float pick = VizRand01(st.rng) * total;
            size_t band = 0;
            for (size_t b = 0; b < VIZ_BANDS; ++b) { pick -= wgt[b]; if (pick <= 0.0f) { band = b; break; } band = b; }
            for (auto& p : st.parts) {
                if (p.on) continue;
                float e = std::clamp(in.mono[band], 0.0f, 1.0f);
                p.on = true;
                p.x = (static_cast<float>(band) + VizRand01(st.rng)) / static_cast<float>(VIZ_BANDS);
                p.y = 1.04f;
                p.vx = (VizRand01(st.rng) - 0.5f) * 0.10f;
                p.vy = -(0.50f + 0.80f * e + 0.25f * VizRand01(st.rng));
                p.age = 0.0f;
                p.life = 0.80f + 0.65f * VizRand01(st.rng);
                p.r = 1.1f + 1.3f * VizRand01(st.rng) + 0.9f * e;
                break;
            }
        }
        const float drag = std::exp(-1.25f * dt);
        for (size_t i = 0; i < st.parts.size(); ++i) {
            auto& p = st.parts[i];
            if (!p.on) continue;
            p.age += dt;
            if (p.age >= p.life || p.y < -0.06f) { p.on = false; continue; }
            float sway = std::sin(st.time * 2.4f + p.y * 6.0f + static_cast<float>(i) * 1.7f);
            p.vx += sway * 0.10f * dt;
            p.vy += 0.22f * dt;               // slight gravity so the climb eases off
            p.vx *= drag;
            p.vy *= drag;
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            if (p.x < 0.01f) { p.x = 0.01f; p.vx = std::fabs(p.vx); }
            if (p.x > 0.99f) { p.x = 0.99f; p.vx = -std::fabs(p.vx); }
        }
    }

    // ---- live waveform ----
    if (mode == VIZ_WAVEFORM) {
        const float k = 1.0f - std::exp(-dt / 0.014f);
        for (size_t i = 0; i < VIZ_SCOPE_N; ++i) st.scope[i] += (in.scope[i] - st.scope[i]) * k;
        st.trailT += dt;
        if (st.trailT >= 0.040f) {
            st.trailT = 0.0f;
            st.trail2 = st.trail1;
            st.trail1 = st.scope;
        }
    }

    // ---- aura: bass / mid / treble blobs on springs that drift toward the spectral centroid ----
    if (mode == VIZ_AURA) {
        auto avg = [&](size_t a, size_t b) {
            float s = 0.0f;
            for (size_t i = a; i < b; ++i) s += st.mono.h[i];
            return s / static_cast<float>(b - a);
        };
        float target[3] = { 0.55f * st.bass + 0.45f * avg(0, 6), avg(6, 14), avg(14, VIZ_BANDS) };
        float home[3] = { 0.14f, 0.50f, 0.86f };
        for (int j = 0; j < 3; ++j) {
            VizStepSpring(st.auraE[j], st.auraEV[j], target[j], 150.0f, 14.0f, dt);
            float xt = home[j] + (st.centroid - 0.5f) * 0.30f;
            VizStepSpring(st.auraX[j], st.auraXV[j], xt, 14.0f, 6.5f, dt);
        }
    }
}

// -----------------------------------------------------------------------------
// WASAPI Loopback Live Audio Capture (runs ONLY while flyout is open & viz != Off)
// -----------------------------------------------------------------------------
double VizClockSeconds() {
    static const double invFreq = []() {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>((f.QuadPart > 0) ? f.QuadPart : 1);
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * invFreq;
}

void StopVizCapture() {
    g_app.vizRunning.store(false);
    if (g_app.vizThread.joinable()) {
        g_app.vizThread.join();
    }
    std::lock_guard<std::mutex> lock(g_app.stateMutex);
    g_app.vizIn = VizInput{};
    g_app.vizSt = VizState{};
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

                // Sample layout of the shared-mode mix (float32 almost always; PCM 16/24/32 handled too)
                bool isFloat = (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
                bool isPcm = (pwfx->wFormatTag == WAVE_FORMAT_PCM);
                if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->cbSize >= 22) {
                    auto* ext = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(pwfx);
                    if (IsEqualGUID(ext->SubFormat, kSubFormatFloat)) isFloat = true;
                    else if (IsEqualGUID(ext->SubFormat, kSubFormatPcm)) isPcm = true;
                }
                const UINT32 bits = pwfx->wBitsPerSample;
                const bool formatOk = pwfx->nChannels >= 1 && pwfx->nBlockAlign >= 1 &&
                                      ((isFloat && bits == 32) || (isPcm && (bits == 16 || bits == 24 || bits == 32)));
                const UINT32 bytesPerSample = bits / 8;
                const size_t stride = pwfx->nBlockAlign;
                const bool stereo = pwfx->nChannels >= 2;

                auto readSample = [&](const BYTE* p) -> float {
                    if (isFloat) return *reinterpret_cast<const float*>(p);
                    if (bits == 16) return static_cast<float>(*reinterpret_cast<const int16_t*>(p)) / 32768.0f;
                    if (bits == 24) {
                        int32_t v = static_cast<int32_t>((static_cast<uint32_t>(p[0]) << 8) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 24)) >> 8;
                        return static_cast<float>(v) / 8388608.0f;
                    }
                    return static_cast<float>(*reinterpret_cast<const int32_t*>(p)) / 2147483648.0f;
                };

                if (formatOk && SUCCEEDED(audioClient->Start())) {
                    const double rate = static_cast<double>(pwfx->nSamplesPerSec);
                    VizAnalyzer analyzer;
                    analyzer.Init(rate);
                    std::vector<float> bufL;
                    std::vector<float> bufR;

                    double lastTick = VizClockSeconds();
                    double lastData = lastTick;
                    while (g_app.vizRunning.load()) {
                        UINT32 packetLen = 0;
                        if (FAILED(captureClient->GetNextPacketSize(&packetLen))) break;

                        size_t framesGot = 0;
                        while (packetLen > 0 && g_app.vizRunning.load()) {
                            BYTE* data = nullptr;
                            UINT32 numFrames = 0;
                            DWORD flags = 0;
                            if (FAILED(captureClient->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr))) break;

                            if (numFrames > 0) {
                                if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                                    analyzer.PushSilence(numFrames);
                                } else {
                                    if (bufL.size() < numFrames) {
                                        bufL.resize(numFrames);
                                        bufR.resize(numFrames);
                                    }
                                    for (UINT32 i = 0; i < numFrames; ++i) {
                                        const BYTE* frame = data + static_cast<size_t>(i) * stride;
                                        float l = readSample(frame);
                                        bufL[i] = l;
                                        bufR[i] = stereo ? readSample(frame + bytesPerSample) : l;
                                    }
                                    analyzer.Push(bufL.data(), bufR.data(), numFrames);
                                }
                                framesGot += numFrames;
                            }
                            captureClient->ReleaseBuffer(numFrames);
                            if (FAILED(captureClient->GetNextPacketSize(&packetLen))) break;
                        }

                        double now = VizClockSeconds();
                        float dt = static_cast<float>(now - lastTick);
                        lastTick = now;
                        if (framesGot > 0) {
                            lastData = now;
                        } else if (now - lastData > 0.06) {
                            // The engine stops delivering packets when nothing is playing:
                            // keep the analysis window moving with silence so the graph settles to zero.
                            analyzer.PushSilence(static_cast<size_t>((std::max)(0.0f, dt) * static_cast<float>(rate)));
                        }

                        VizInput frame;
                        analyzer.Process(dt, frame);
                        {
                            std::lock_guard<std::mutex> lock(g_app.stateMutex);
                            g_app.vizIn = frame;
                        }
                        Sleep(8);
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

// -----------------------------------------------------------------------------
// Audio Graph rendering (GDI+). All shapes are driven by VizState (physics output).
// -----------------------------------------------------------------------------
inline BYTE VizAlpha(float a) {
    return static_cast<BYTE>(std::clamp(a, 0.0f, 255.0f));
}

inline Gdiplus::Color VizColorA(const Gdiplus::Color& c, float a) {
    return Gdiplus::Color(VizAlpha(a), c.GetR(), c.GetG(), c.GetB());
}

// One radial glow: centre colour fades linearly to transparent at the rim of the ellipse.
inline void VizFillGlowLinear(Gdiplus::Graphics& g, float cx, float cy, float rx, float ry, const Gdiplus::Color& c, float centerAlpha) {
    if (centerAlpha < 0.5f || rx < 1.0f || ry < 1.0f) return;
    Gdiplus::GraphicsPath gp;
    gp.AddEllipse(cx - rx, cy - ry, rx * 2.0f, ry * 2.0f);
    Gdiplus::PathGradientBrush pgb(&gp);
    pgb.SetCenterColor(VizColorA(c, centerAlpha));
    Gdiplus::Color rim = VizColorA(c, 0.0f);
    INT count = 1;
    pgb.SetSurroundColors(&rim, &count);
    g.FillPath(&pgb, &gp);
}

// Soft radial glow: four nested linear glows add up to a smooth, bell-like falloff.
inline void VizFillGlow(Gdiplus::Graphics& g, float cx, float cy, float rx, float ry, const Gdiplus::Color& c, float centerAlpha) {
    VizFillGlowLinear(g, cx, cy, rx, ry, c, centerAlpha * 0.30f);
    VizFillGlowLinear(g, cx, cy, rx * 0.74f, ry * 0.74f, c, centerAlpha * 0.32f);
    VizFillGlowLinear(g, cx, cy, rx * 0.50f, ry * 0.50f, c, centerAlpha * 0.34f);
    VizFillGlowLinear(g, cx, cy, rx * 0.27f, ry * 0.27f, c, centerAlpha * 0.36f);
}

// Spectrum bars along the bottom edge, gravity fall + peak caps.
inline void VizDrawHorizon(Gdiplus::Graphics& g, const VizState& vz, float w, float h, float s, bool light, const Gdiplus::Color& base, float padX) {
    const float areaW = w - padX * 2.0f;
    const float step = areaW / static_cast<float>(VIZ_BANDS);
    const float barW = (std::max)(2.0f, step * 0.58f);
    const float maxH = 40.0f * s;
    const float floorH = 2.0f * s;

    // gradient is anchored to the window so taller bars read brighter near their tips
    Gdiplus::LinearGradientBrush grad(Gdiplus::PointF(0.0f, h - maxH - floorH - 4.0f * s), Gdiplus::PointF(0.0f, h),
                                      VizColorA(base, light ? 74.0f : 66.0f), VizColorA(base, light ? 22.0f : 18.0f));
    grad.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
    Gdiplus::SolidBrush capBrush(VizColorA(base, light ? 120.0f : 108.0f));

    for (size_t i = 0; i < VIZ_BANDS; ++i) {
        float bh = floorH + std::clamp(vz.mono.h[i], 0.0f, 1.0f) * maxH;
        float bx = padX + static_cast<float>(i) * step + (step - barW) * 0.5f;
        float by = h - bh;
        float br = barW * 0.5f;
        Gdiplus::GraphicsPath bp;
        bp.AddArc(bx, by, barW, barW, 180.0f, 180.0f);
        bp.AddLine(bx + barW, by + br, bx + barW, h);
        bp.AddLine(bx + barW, h, bx, h);
        bp.AddLine(bx, h, bx, by + br);
        bp.CloseFigure();
        g.FillPath(&grad, &bp);

        float cap = std::clamp(vz.mono.cap[i], 0.0f, 1.0f);
        if (cap > 0.04f) {
            float cy = h - (floorH + cap * maxH) - 3.6f * s;
            Gdiplus::GraphicsPath cp;
            AddRoundedRect(cp, bx, cy, barW, 2.0f * s, s);
            g.FillPath(&capBrush, &cp);
        }
    }
}

// One layer of liquid surface: a smooth curve through the simulated column heights.
inline void VizDrawWaveLayer(Gdiplus::Graphics& g, const std::array<float, VIZ_WAVE_N>& hgt, float w, float h,
                             float baseY, float amp, float s, const Gdiplus::Color& c,
                             float fillTop, float fillBot, float rimA, float rimW) {
    Gdiplus::PointF pts[VIZ_WAVE_N + 2];
    float minY = baseY;
    for (size_t i = 0; i < VIZ_WAVE_N; ++i) {
        float u = static_cast<float>(i) / static_cast<float>(VIZ_WAVE_N - 1);
        float y = baseY - std::clamp(hgt[i], -0.4f, 1.12f) * amp;
        minY = (std::min)(minY, y);
        pts[i] = Gdiplus::PointF(u * w, y);
    }
    pts[VIZ_WAVE_N] = Gdiplus::PointF(w, h + 1.0f);
    pts[VIZ_WAVE_N + 1] = Gdiplus::PointF(0.0f, h + 1.0f);

    Gdiplus::GraphicsPath wp;
    wp.AddCurve(pts, static_cast<INT>(VIZ_WAVE_N), 0.5f);
    wp.AddLine(pts[VIZ_WAVE_N - 1], pts[VIZ_WAVE_N]);
    wp.AddLine(pts[VIZ_WAVE_N], pts[VIZ_WAVE_N + 1]);
    wp.CloseFigure();

    Gdiplus::LinearGradientBrush grad(Gdiplus::PointF(0.0f, minY - 6.0f * s), Gdiplus::PointF(0.0f, h + 1.0f),
                                      VizColorA(c, fillTop), VizColorA(c, fillBot));
    grad.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
    g.FillPath(&grad, &wp);
    Gdiplus::Pen rim(VizColorA(c, rimA), rimW);
    g.DrawCurve(&rim, pts, static_cast<INT>(VIZ_WAVE_N), 0.5f);
}

inline void VizDrawLiquid(Gdiplus::Graphics& g, const VizState& vz, float w, float h, float s, bool light, const Gdiplus::Color& base) {
    const float baseY = h - 5.0f * s;
    VizDrawWaveLayer(g, vz.backH, w, h, baseY - 3.0f * s, 24.0f * s, s, base,
                     light ? 34.0f : 28.0f, light ? 8.0f : 6.0f, light ? 48.0f : 42.0f, 1.0f * s);
    VizDrawWaveLayer(g, vz.waveH, w, h, baseY, 28.0f * s, s, base,
                     light ? 70.0f : 62.0f, light ? 16.0f : 11.0f, light ? 140.0f : 130.0f, 1.7f * s);
}

// Stereo spectrum mirrored around the slider track: bass at the centre, treble toward the edges.
inline void VizDrawMirror(Gdiplus::Graphics& g, const VizState& vz, float w, float s, bool light, const Gdiplus::Color& base, float padX) {
    const float midX = w * 0.5f;
    const float midY = (TRACK_Y + TRACK_H * 0.5f) * s;
    const float gap = 3.0f * s;
    const float usable = (w * 0.5f - padX) - gap;
    const float step = usable / static_cast<float>(VIZ_BANDS);
    const float barW = (std::max)(2.0f, step * 0.54f);
    const float maxHalf = 17.5f * s;
    const float floorH = 1.6f * s;

    const Gdiplus::Color cols[3] = { VizColorA(base, light ? 84.0f : 76.0f), VizColorA(base, light ? 34.0f : 28.0f), VizColorA(base, light ? 84.0f : 76.0f) };
    Gdiplus::REAL pos[3] = { 0.0f, 0.5f, 1.0f };
    Gdiplus::LinearGradientBrush grad(Gdiplus::PointF(0.0f, midY - maxHalf - floorH - 4.0f * s), Gdiplus::PointF(0.0f, midY + maxHalf + floorH + 4.0f * s),
                                      cols[0], cols[2]);
    grad.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
    grad.SetInterpolationColors(cols, pos, 3);
    Gdiplus::SolidBrush capBrush(VizColorA(base, light ? 130.0f : 116.0f));

    for (int side = 0; side < 2; ++side) {
        const auto& bars = (side == 0) ? vz.left : vz.right;
        for (size_t i = 0; i < VIZ_BANDS; ++i) {
            float half = floorH + std::clamp(bars.h[i], 0.0f, 1.0f) * maxHalf;
            float bx = (side == 0)
                ? (midX - gap - static_cast<float>(i + 1) * step + (step - barW) * 0.5f)
                : (midX + gap + static_cast<float>(i) * step + (step - barW) * 0.5f);
            Gdiplus::GraphicsPath mp;
            AddRoundedRect(mp, bx, midY - half, barW, half * 2.0f, (std::min)(barW * 0.5f, half));
            g.FillPath(&grad, &mp);

            float cap = std::clamp(bars.cap[i], 0.0f, 1.0f);
            if (cap > 0.05f) {
                float off = floorH + cap * maxHalf + 2.8f * s;
                Gdiplus::GraphicsPath cu, cd;
                AddRoundedRect(cu, bx, midY - off - 1.8f * s, barW, 1.8f * s, 0.9f * s);
                AddRoundedRect(cd, bx, midY + off, barW, 1.8f * s, 0.9f * s);
                g.FillPath(&capBrush, &cu);
                g.FillPath(&capBrush, &cd);
            }
        }
    }
}

// Smoothly interpolated spectrum lookup (position in band units).
inline float VizSampleBands(const std::array<float, VIZ_BANDS>& a, float pos) {
    pos = std::clamp(pos, 0.0f, static_cast<float>(VIZ_BANDS - 1));
    size_t i0 = static_cast<size_t>(pos);
    size_t i1 = (std::min)(VIZ_BANDS - 1, i0 + 1);
    float f = pos - static_cast<float>(i0);
    f = f * f * (3.0f - 2.0f * f);
    return a[i0] * (1.0f - f) + a[i1] * f;
}

// Left / right edge glow. Each edge shows that channel's spectrum as a soft light curtain
// (bass at the bottom, treble at the top); rows are snapped to whole pixels so they tile without seams.
inline void VizDrawEdgeSide(Gdiplus::Graphics& g, const VizState::Bars& bars, bool leftSide, float w, float h, float gw,
                            const Gdiplus::Color& c, float aMax) {
    constexpr int kRows = 40;
    std::array<float, VIZ_BANDS> sm{};
    for (size_t i = 0; i < VIZ_BANDS; ++i) {
        float a0 = bars.h[(i == 0) ? 0 : i - 1], a1 = bars.h[i], a2 = bars.h[(i + 1 >= VIZ_BANDS) ? VIZ_BANDS - 1 : i + 1];
        sm[i] = 0.25f * a0 + 0.5f * a1 + 0.25f * a2;
    }
    const float edge = leftSide ? 0.0f : w;
    const float dir = leftSide ? 1.0f : -1.0f;
    Gdiplus::REAL pos[3] = { 0.0f, 0.38f, 1.0f };
    for (int r = 0; r < kRows; ++r) {
        float y0 = std::floor(h * static_cast<float>(r) / static_cast<float>(kRows) + 0.5f);
        float y1 = std::floor(h * static_cast<float>(r + 1) / static_cast<float>(kRows) + 0.5f);
        float yc = (static_cast<float>(r) + 0.5f) / static_cast<float>(kRows);
        float v = std::clamp(VizSampleBands(sm, (1.0f - yc) * static_cast<float>(VIZ_BANDS - 1)), 0.0f, 1.0f);
        if (v < 0.03f || y1 <= y0) continue;
        float tip = edge + dir * gw * v;
        float a = aMax * (0.30f + 0.70f * v);
        const Gdiplus::Color cols[3] = { VizColorA(c, a), VizColorA(c, a * 0.5f), VizColorA(c, 0.0f) };
        Gdiplus::LinearGradientBrush br(Gdiplus::PointF(edge, 0.0f), Gdiplus::PointF(tip, 0.0f), cols[0], cols[2]);
        br.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
        br.SetInterpolationColors(cols, pos, 3);
        float x0 = (std::min)(edge, tip);
        float x1 = (std::max)(edge, tip);
        g.FillRectangle(&br, x0, y0, x1 - x0, y1 - y0);
    }
}

inline void VizDrawEdges(Gdiplus::Graphics& g, const VizState& vz, float w, float h, float s, bool light, const Gdiplus::Color& base) {
    const float gw = 32.0f * s;
    const float aMax = light ? 104.0f : 112.0f;
    VizDrawEdgeSide(g, vz.left, true, w, h, gw, base, aMax);
    VizDrawEdgeSide(g, vz.right, false, w, h, gw, base, aMax);
}

// Sparks launched from the frequencies that are actually active.
inline void VizDrawSparks(Gdiplus::Graphics& g, const VizState& vz, float w, float h, float s, bool light, const Gdiplus::Color& base, float padX) {
    const float top = 38.0f * s;
    const float span = h - 44.0f * s;
    const float lv = std::clamp(vz.level, 0.0f, 1.0f);
    for (const auto& p : vz.parts) {
        if (!p.on) continue;
        float t = std::clamp(p.age / p.life, 0.0f, 1.0f);
        float fadeIn = std::clamp(t / 0.12f, 0.0f, 1.0f);
        float fade = fadeIn * fadeIn * (3.0f - 2.0f * fadeIn) * std::pow(1.0f - t, 1.3f);
        float a = fade * ((light ? 100.0f : 92.0f) + 70.0f * lv);
        if (a < 2.0f) continue;
        float px = padX + p.x * (w - padX * 2.0f);
        float py = top + p.y * span;
        float pr = p.r * (0.85f + 0.35f * lv) * s;
        Gdiplus::SolidBrush halo(VizColorA(base, a * 0.17f));
        g.FillEllipse(&halo, px - pr * 2.2f, py - pr * 2.2f, pr * 4.4f, pr * 4.4f);
        Gdiplus::SolidBrush core(VizColorA(base, a));
        g.FillEllipse(&core, px - pr, py - pr, pr * 2.0f, pr * 2.0f);
    }
}

// Oscilloscope: the real waveform with phosphor afterglow.
inline void VizDrawScope(Gdiplus::Graphics& g, const VizState& vz, float w, float h, float s, bool light, const Gdiplus::Color& base) {
    const float y0 = h - 17.0f * s;
    const float amp = 15.0f * s;
    Gdiplus::PointF pts[VIZ_SCOPE_N];
    auto build = [&](const std::array<float, VIZ_SCOPE_N>& sig) {
        for (size_t i = 0; i < VIZ_SCOPE_N; ++i) {
            float u = static_cast<float>(i) / static_cast<float>(VIZ_SCOPE_N - 1);
            float taper = std::pow((std::max)(0.0f, std::sin(3.14159265f * u)), 0.7f);
            pts[i] = Gdiplus::PointF(u * w, y0 - std::clamp(sig[i], -1.2f, 1.2f) * amp * taper);
        }
    };
    auto stroke = [&](float alpha, float width) {
        Gdiplus::Pen pen(VizColorA(base, alpha), width);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        g.DrawCurve(&pen, pts, static_cast<INT>(VIZ_SCOPE_N), 0.5f);
    };

    Gdiplus::Pen centre(VizColorA(base, light ? 30.0f : 22.0f), 1.0f);
    g.DrawLine(&centre, 0.0f, y0, w, y0);

    build(vz.trail2);
    stroke(light ? 30.0f : 24.0f, 1.2f * s);
    build(vz.trail1);
    stroke(light ? 52.0f : 44.0f, 1.3f * s);

    build(vz.scope);
    Gdiplus::GraphicsPath area;
    area.AddCurve(pts, static_cast<INT>(VIZ_SCOPE_N), 0.5f);
    area.CloseFigure();
    Gdiplus::SolidBrush fill(VizColorA(base, light ? 34.0f : 28.0f));
    g.FillPath(&fill, &area);
    stroke(light ? 46.0f : 40.0f, 3.6f * s);
    stroke(light ? 190.0f : 176.0f, 1.4f * s);
}

// Ambient light: bass / mid / treble blobs that swell on springs and lean toward the spectral centroid.
inline void VizDrawAura(Gdiplus::Graphics& g, const VizState& vz, float w, float h, float s, bool light, const Gdiplus::Color& base) {
    const float kickPulse = std::clamp(vz.kick, 0.0f, 1.3f);
    for (int pass = 0; pass < 3; ++pass) {
        int j = 2 - pass;   // treble first, bass last (on top)
        float e = std::clamp(vz.auraE[static_cast<size_t>(j)], 0.0f, 1.2f);
        float cx = std::clamp(vz.auraX[static_cast<size_t>(j)], -0.1f, 1.1f) * w;
        float cy = h - 4.0f * s;
        float swell = e + ((j == 0) ? 0.55f * kickPulse : 0.0f);
        float rx = (92.0f + 84.0f * swell) * s;
        float ry = (56.0f + 48.0f * swell) * s;
        float a = ((light ? 26.0f : 22.0f) + (light ? 120.0f : 112.0f) * std::clamp(swell, 0.0f, 1.1f));
        VizFillGlow(g, cx, cy, rx, ry, base, a);
    }
}

inline void VizDrawBackdrop(Gdiplus::Graphics& g, int mode, const VizState& vz, float w, float h, float s, bool light, const Gdiplus::Color& base, float padX) {
    switch (mode) {
        case VIZ_HORIZON:      VizDrawHorizon(g, vz, w, h, s, light, base, padX); break;
        case VIZ_LIQUID_WAVE:  VizDrawLiquid(g, vz, w, h, s, light, base); break;
        case VIZ_MIRROR_WAVE:  VizDrawMirror(g, vz, w, s, light, base, padX); break;
        case VIZ_EDGE_GLOW:    VizDrawEdges(g, vz, w, h, s, light, base); break;
        case VIZ_SPARKS:       VizDrawSparks(g, vz, w, h, s, light, base, padX); break;
        case VIZ_WAVEFORM:     VizDrawScope(g, vz, w, h, s, light, base); break;
        case VIZ_AURA:         VizDrawAura(g, vz, w, h, s, light, base); break;
        default: break;
    }
}

// Stereo level meter living inside the slider track (grows outward from the centre mark).
inline void VizDrawTrackMeter(Gdiplus::Graphics& g, const VizState& vz, const Gdiplus::GraphicsPath& trackPath,
                              float trackY, float trackH, float usableMid, float halfSpan, float s, bool light, const Gdiplus::Color& base) {
    if (vz.lvlL < 0.01f && vz.lvlR < 0.01f && vz.holdL < 0.03f && vz.holdR < 0.03f) return;
    g.SetClip(&trackPath);
    const float aMax = light ? 118.0f : 128.0f;
    Gdiplus::REAL pos[4] = { 0.0f, 0.60f, 0.90f, 1.0f };
    const Gdiplus::Color cols[4] = { VizColorA(base, aMax * 0.40f), VizColorA(base, aMax * 0.74f), VizColorA(base, aMax), VizColorA(base, 0.0f) };

    for (int side = 0; side < 2; ++side) {
        const float dir = (side == 0) ? -1.0f : 1.0f;
        const float lvl = std::clamp((side == 0) ? vz.lvlL : vz.lvlR, 0.0f, 1.0f);
        const float hold = std::clamp((side == 0) ? vz.holdL : vz.holdR, 0.0f, 1.0f);
        if (lvl > 0.01f) {
            float tip = usableMid + dir * halfSpan * lvl;
            Gdiplus::LinearGradientBrush br(Gdiplus::PointF(usableMid, 0.0f), Gdiplus::PointF(tip, 0.0f), cols[0], cols[3]);
            br.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
            br.SetInterpolationColors(cols, pos, 4);
            float x0 = (std::min)(usableMid, tip);
            float x1 = (std::max)(usableMid, tip);
            g.FillRectangle(&br, x0, trackY, x1 - x0, trackH);
        }
        if (hold > 0.04f) {
            float hx = usableMid + dir * halfSpan * hold;
            Gdiplus::Pen pen(VizColorA(base, light ? 205.0f : 220.0f), 1.7f * s);
            pen.SetStartCap(Gdiplus::LineCapRound);
            pen.SetEndCap(Gdiplus::LineCapRound);
            g.DrawLine(&pen, hx, trackY + 3.2f * s, hx, trackY + trackH - 3.2f * s);
        }
    }
    g.ResetClip();
}

// Thumb halo: bloom + ring on a bass-driven spring, plus ripples that leave on every detected kick.
inline void VizDrawThumbHalo(Gdiplus::Graphics& g, const VizState& vz, float thumbX, float cy, float thumbR, float s, bool light, const Gdiplus::Color& base) {
    const float k = std::clamp(vz.kick, 0.0f, 1.4f);
    const float lv = std::clamp(vz.level, 0.0f, 1.0f);
    bool anyRipple = false;
    for (const auto& rp : vz.ripples) anyRipple = anyRipple || rp.on;
    if (k < 0.02f && lv < 0.02f && !anyRipple) return;

    const float glowR = thumbR + (7.0f + 15.0f * k) * s;
    VizFillGlow(g, thumbX, cy, glowR, glowR, base, (light ? 78.0f : 88.0f) * std::clamp(0.20f + k, 0.0f, 1.2f));

    const float ringR = thumbR + (2.8f + 8.5f * k) * s;
    Gdiplus::Pen ring(VizColorA(base, std::clamp((0.25f + 0.75f * k) * (light ? 125.0f : 135.0f), 0.0f, 160.0f)), (1.6f + 1.1f * k) * s);
    g.DrawEllipse(&ring, thumbX - ringR, cy - ringR, ringR * 2.0f, ringR * 2.0f);

    for (const auto& rp : vz.ripples) {
        if (!rp.on) continue;
        float t = std::clamp(rp.age / rp.life, 0.0f, 1.0f);
        float e = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
        float rr = thumbR + (4.0f + 22.0f * (0.55f + 0.45f * rp.str) * e) * s;
        float a = (light ? 150.0f : 165.0f) * rp.str * (1.0f - t) * (1.0f - t);
        if (a < 2.0f) continue;
        Gdiplus::Pen rpen(VizColorA(base, a), (2.0f - 1.2f * t) * s);
        g.DrawEllipse(&rpen, thumbX - rr, cy - rr, rr * 2.0f, rr * 2.0f);
    }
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
        VizState vz;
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
            vz = g_app.vizSt;
        }

        float padX = PAD_X * s;

        VizDrawBackdrop(g, vizMode, vz, static_cast<float>(w), static_cast<float>(h), s, light,
                        LerpColor(cRingAct, cRingByp, bypassT), padX);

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

        // Viz Mode 2: Inside-the-track L/R meter radiating from center
        if (vizMode == VIZ_TRACK_GLOW) {
            VizDrawTrackMeter(g, vz, trackPath, trackY, trackH, usableMid, usableMid - trackLeft, s, light,
                              LerpColor(cRingAct, cRingByp, bypassT));
        }

        Gdiplus::SolidBrush dotBrush(LerpColor(cDotAct, cDotByp, bypassT));
        float dotR = 2.6f * s;
        g.FillEllipse(&dotBrush, usableLeft - dotR, centerY - dotR, dotR * 2.0f, dotR * 2.0f);
        g.FillEllipse(&dotBrush, usableMid - dotR, centerY - dotR, dotR * 2.0f, dotR * 2.0f);
        g.FillEllipse(&dotBrush, usableRight - dotR, centerY - dotR, dotR * 2.0f, dotR * 2.0f);

        float norm = (visBal + 100.0f) / 200.0f;
        float thumbX = usableLeft + norm * (usableRight - usableLeft);
        float thumbR = (THUMB_R + 1.8f * thumbSwell) * s;

        // Viz Mode 3: Thumb Beat Halo
        if (vizMode == VIZ_THUMB_HALO) {
            VizDrawThumbHalo(g, vz, thumbX, centerY, thumbR, s, light, LerpColor(cRingAct, cRingByp, bypassT));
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
        if (hwnd && IsWindowVisible(hwnd)) {
            g_app.hpAnimating = true;
            g_app.hpAnimStartTick = GetTickCount64();
        } else {
            g_app.hpAnimating = false;
            g_app.slashProgress = nowBypassed ? 1.0f : 0.0f;
            g_app.bypassVisual = nowBypassed ? 1.0f : 0.0f;
        }
    }

    ApplyBalanceToAllSessions(nowBypassed ? 0 : savedBal);
    UpdateTrayIcon();
    if (g_app.tipHwnd && IsWindowVisible(g_app.tipHwnd)) {
        InvalidateRect(g_app.tipHwnd, nullptr, FALSE);
    }
    if (hwnd && IsWindowVisible(hwnd)) {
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

bool ReadRegString(HKEY root, const wchar_t* subKey, const wchar_t* valName, std::wstring& out);
bool IsRunningFromInstalledLocation(bool& outAllUsers);

std::string UrlEncodeUtf8(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else if (c == ' ') {
            out += "%20";
        } else {
            out += '%';
            out += hex[(c >> 4) & 0xF];
            out += hex[c & 0xF];
        }
    }
    return out;
}

std::wstring GetWindowsBuildInfo() {
    std::wstring ver, build;
    ReadRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion", ver);
    ReadRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber", build);
    if (ver.empty() && build.empty()) return L"Windows";
    if (!ver.empty() && !build.empty()) return L"Windows (" + ver + L", build " + build + L")";
    return L"Windows (build " + (build.empty() ? ver : build) + L")";
}

void OpenGitHubRepo() {
    std::wstring url = std::wstring(L"https://github.com/") + kGithubOwner + L"/" + kGithubRepo;
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void OpenFeedbackIssue() {
    std::wstring devName;
    {
        std::lock_guard<std::mutex> lock(g_app.stateMutex);
        devName = g_app.currentDeviceName;
    }
    std::wstring winStr = GetWindowsBuildInfo();

    std::string bodyUtf8 = WideToUtf8(
        std::wstring(L"**Describe the issue or suggestion:**\n\n\n---\n") +
        L"**App Version:** v" + kAppVersion + L"\n" +
        L"**OS:** " + winStr + L"\n" +
        L"**Audio Device:** " + devName + L"\n"
    );
    std::string titleUtf8 = "[Feedback] ";
    std::string fullUrl = "https://github.com/" + WideToUtf8(kGithubOwner) + "/" + WideToUtf8(kGithubRepo) +
                          "/issues/new?title=" + UrlEncodeUtf8(titleUtf8) + "&body=" + UrlEncodeUtf8(bodyUtf8);
    std::wstring wUrl = Utf8ToWide(fullUrl);
    ShellExecuteW(nullptr, L"open", wUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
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
    AppendMenuW(vizMenu, MF_STRING | ((curViz == VIZ_LIQUID_WAVE) ? MF_CHECKED : MF_UNCHECKED), ID_MENU_VIZ_WAVE, L"Liquid Wave");
    AppendMenuW(vizMenu, MF_STRING | ((curViz == VIZ_MIRROR_WAVE) ? MF_CHECKED : MF_UNCHECKED), ID_MENU_VIZ_MIRROR, L"Mirror Spectrum");
    AppendMenuW(vizMenu, MF_STRING | ((curViz == VIZ_EDGE_GLOW) ? MF_CHECKED : MF_UNCHECKED), ID_MENU_VIZ_EDGE, L"Left / Right Edge Glow");
    AppendMenuW(vizMenu, MF_STRING | ((curViz == VIZ_SPARKS) ? MF_CHECKED : MF_UNCHECKED), ID_MENU_VIZ_SPARKS, L"Floating Sparks");
    AppendMenuW(vizMenu, MF_STRING | ((curViz == VIZ_WAVEFORM) ? MF_CHECKED : MF_UNCHECKED), ID_MENU_VIZ_SCOPE, L"Live Waveform");
    AppendMenuW(vizMenu, MF_STRING | ((curViz == VIZ_AURA) ? MF_CHECKED : MF_UNCHECKED), ID_MENU_VIZ_AURA, L"Frequency Aura");

    HMENU menu = CreatePopupMenu();
    std::wstring verHdr = std::wstring(L"Sound Balance v") + kAppVersion;
    AppendMenuW(menu, MF_STRING | MF_GRAYED, ID_MENU_VERSION_HDR, verHdr.c_str());
    if (hasUpd) {
        std::wstring updLabel = L"Update available (" + latestVer + L")...";
        AppendMenuW(menu, MF_STRING, ID_MENU_UPDATE, updLabel.c_str());
    } else {
        AppendMenuW(menu, MF_STRING, ID_MENU_UPDATE, L"Check for Updates");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(vizMenu), L"Audio Graph");
    AppendMenuW(menu, MF_STRING | (IsStartupEnabled() ? MF_CHECKED : MF_UNCHECKED), ID_MENU_STARTUP, L"Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_MENU_FEEDBACK, L"Send Feedback...");
    AppendMenuW(menu, MF_STRING, ID_MENU_ABOUT, L"About (GitHub)");
    AppendMenuW(menu, MF_STRING, ID_MENU_EXIT, L"Exit");

    SetForegroundWindow(g_app.hostHwnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_app.hostHwnd, nullptr);
    PostMessageW(g_app.hostHwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (cmd >= ID_MENU_VIZ_OFF && cmd <= ID_MENU_VIZ_AURA) {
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
    } else if (cmd == ID_MENU_FEEDBACK) {
        OpenFeedbackIssue();
    } else if (cmd == ID_MENU_ABOUT) {
        OpenGitHubRepo();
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

                    // Audio graph physics (advanced with the real elapsed time)
                    if (g_app.vizMode != VIZ_OFF && g_app.vizRunning.load()) {
                        double nowSec = VizClockSeconds();
                        float dt = g_app.vizSt.primed ? static_cast<float>(nowSec - g_app.vizSt.lastTime) : (1.0f / 60.0f);
                        g_app.vizSt.lastTime = nowSec;
                        g_app.vizSt.primed = true;
                        VizStep(g_app.vizSt, g_app.vizIn, g_app.vizMode, dt);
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

void RegisterWindowsUninstaller(const std::wstring& exePath, bool allUsers) {
    HKEY root = allUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, kUninstallRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        if (allUsers) {
            if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstallRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) return;
        } else {
            return;
        }
    }
    auto setStr = [&](const wchar_t* name, const std::wstring& val) {
        RegSetValueExW(hKey, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    };
    auto setDword = [&](const wchar_t* name, DWORD val) {
        RegSetValueExW(hKey, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    };

    DWORD sizeKb = 450;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(exePath.c_str(), GetFileExInfoStandard, &fad)) {
        ULONGLONG bytes = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        sizeKb = static_cast<DWORD>((std::max)(1ULL, bytes / 1024ULL));
    }

    setStr(L"DisplayName", L"Sound Balance");
    setStr(L"DisplayVersion", kAppVersion);
    setStr(L"Publisher", L"SoundBalance");
    setStr(L"DisplayIcon", exePath + L",0");
    setStr(L"InstallLocation", GetParentDir(exePath));
    setStr(L"UninstallString", L"\"" + exePath + L"\" --uninstall");
    setStr(L"URLInfoAbout", L"https://github.com/tyrooooooo/SoundBalance");
    setDword(L"NoModify", 1);
    setDword(L"NoRepair", 1);
    setDword(L"EstimatedSize", sizeKb);
    RegCloseKey(hKey);
}

void WriteInstallRecord(const std::wstring& exePath, bool allUsers) {
    HKEY root = allUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, kAppRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        if (allUsers) {
            if (RegCreateKeyExW(HKEY_CURRENT_USER, kAppRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
                RegisterWindowsUninstaller(exePath, allUsers);
                return;
            }
        } else {
            RegisterWindowsUninstaller(exePath, allUsers);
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

    RegisterWindowsUninstaller(exePath, allUsers);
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
constexpr int SETUP_H = 278;
constexpr int UPDATE_DLG_H = 216;
constexpr int ID_SETUP_EDIT = 3101;

enum class SetupOutcome { Cancel, InstalledAndLaunched };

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
    Gdiplus::RectF chkStartup;
    Gdiplus::RectF cancelBtn;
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
    r.chkStartup  = { pad, 174.0f * s, w - pad * 2.0f, 24.0f * s };
    r.primaryBtn  = { w - pad - 104.0f * s, h - 18.0f * s - 32.0f * s, 104.0f * s, 32.0f * s };
    r.cancelBtn   = { r.primaryBtn.X - 92.0f * s, r.primaryBtn.Y, 84.0f * s, 32.0f * s };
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

            DrawCheckbox(g, r.chkStartup, g_setup.enableStartup, L"Start with Windows (my account)", s, cCard, cBorder, cActFill, cAmber, cTitle);
        }

        // Buttons: Cancel + Install / Update
        Gdiplus::GraphicsPath cancelPath;
        AddRoundedRect(cancelPath, r.cancelBtn.X, r.cancelBtn.Y, r.cancelBtn.Width, r.cancelBtn.Height, r.cancelBtn.Height * 0.5f);
        g.FillPath(&cardBr, &cancelPath);
        g.DrawPath(&border, &cancelPath);
        g.DrawString(L"Cancel", -1, &lblFont, r.cancelBtn, &cfmt, &subBr);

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

void FinishInstallAndLaunch(const std::wstring& targetExe, bool allUsers, bool enableStartup, bool isUpdate) {
    WriteInstallRecord(targetExe, allUsers);
    if (!isUpdate) {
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
                bool hand = PtInGdiRect(r.cancelBtn, pt.x, pt.y) || PtInGdiRect(r.primaryBtn, pt.x, pt.y);
                if (!g_setup.updateExistingMode) {
                    hand = hand || PtInGdiRect(r.radioUser, pt.x, pt.y) || PtInGdiRect(r.radioAll, pt.x, pt.y) ||
                           PtInGdiRect(r.browseBtn, pt.x, pt.y) || PtInGdiRect(r.chkStartup, pt.x, pt.y);
                }
                SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            int mx = GET_X_LPARAM(lParam);
            int my = GET_Y_LPARAM(lParam);
            SetupRects r = GetSetupRects(hwnd);

            if (PtInGdiRect(r.cancelBtn, mx, my)) {
                g_setup.outcome = SetupOutcome::Cancel;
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
                bool mkStartup = g_setup.updateExistingMode ? false : g_setup.enableStartup;

                if ((allUsers || !CanWriteToDir(GetParentDir(targetExe))) && !IsProcessElevated()) {
                    std::wstring selfExe = GetSelfExePath();
                    std::wstring args = g_setup.updateExistingMode
                        ? (L"--apply-update \"" + targetExe + L"\"")
                        : (L"--install-elevated \"" + targetExe + L"\" " + (mkStartup ? L"1" : L"0"));
                    HINSTANCE res = ShellExecuteW(hwnd, L"runas", selfExe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
                    if (reinterpret_cast<INT_PTR>(res) > 32) {
                        g_setup.outcome = SetupOutcome::InstalledAndLaunched;
                        DestroyWindow(hwnd);
                    }
                    return 0;
                }

                std::wstring err;
                if (CopySelfToTarget(targetExe, err)) {
                    FinishInstallAndLaunch(targetExe, allUsers, mkStartup, g_setup.updateExistingMode);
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


// -----------------------------------------------------------------------------
// Built-in Windows Settings Uninstaller Dialog (SoundBalance.exe --uninstall)
// -----------------------------------------------------------------------------
constexpr int UNINST_W = 420;
constexpr int UNINST_H = 224;

struct UninstallUiState {
    std::wstring targetExe;
    std::wstring targetDir;
    bool allUsers = false;
    bool deleteSettings = false;
    bool done = false;
    bool scheduleSelfDelete = false;
};

UninstallUiState g_uninst;

struct UninstRects {
    Gdiplus::RectF chkSettings;
    Gdiplus::RectF cancelBtn;
    Gdiplus::RectF primaryBtn;
};

UninstRects GetUninstRects(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    float s = GetScaleForWindow(hwnd);
    float w = static_cast<float>(rc.right - rc.left);
    float h = static_cast<float>(rc.bottom - rc.top);
    float pad = 20.0f * s;

    UninstRects r;
    r.chkSettings = { pad, 118.0f * s, w - pad * 2.0f, 24.0f * s };
    r.primaryBtn  = { w - pad - 98.0f * s, h - 18.0f * s - 32.0f * s, 98.0f * s, 32.0f * s };
    r.cancelBtn   = { r.primaryBtn.X - 88.0f * s, r.primaryBtn.Y, 80.0f * s, 32.0f * s };
    return r;
}

void PerformBuiltInUninstall(const std::wstring& targetExe, bool allUsers, bool deleteSettings) {
    CloseOtherSoundBalanceProcesses();

    std::wstring targetDir = GetParentDir(targetExe);

    // Remove Start Menu shortcuts
    std::wstring lnk = GetStartMenuShortcutPath(allUsers);
    if (!lnk.empty()) DeleteFileW(lnk.c_str());
    std::wstring otherLnk = GetStartMenuShortcutPath(!allUsers);
    if (!otherLnk.empty()) DeleteFileW(otherLnk.c_str());

    if (allUsers) {
        wchar_t* startupDir = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_CommonStartup, 0, nullptr, &startupDir)) && startupDir) {
            DeleteFileW((std::wstring(startupDir) + L"\\SoundBalance.lnk").c_str());
            CoTaskMemFree(startupDir);
        }
    }

    // Remove Start with Windows entry
    SetStartupEnabled(false);

    // Remove install & Windows Installed Apps registry entries
    RegDeleteTreeW(HKEY_CURRENT_USER, kAppRegPath);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kAppRegPath);
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallRegPath);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstallRegPath);

    if (deleteSettings) {
        wchar_t* appData = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
            std::wstring sdir = std::wstring(appData) + L"\\SoundBalance";
            DeleteFileW((sdir + L"\\settings.json").c_str());
            DeleteFileW((sdir + L"\\settings.json.tmp").c_str());
            RemoveDirectoryW(sdir.c_str());
            CoTaskMemFree(appData);
        }
    }

    std::wstring selfLow = ToLowerBackslash(GetSelfExePath());
    std::wstring targetLow = ToLowerBackslash(targetExe);
    if (selfLow != targetLow) {
        DeleteFileW(targetExe.c_str());
        RemoveDirectoryW(targetDir.c_str());
        g_uninst.scheduleSelfDelete = false;
    } else {
        g_uninst.scheduleSelfDelete = true;
    }
}

void TriggerDeferredSelfDelete(const std::wstring& targetExe, const std::wstring& targetDir) {
    if (targetExe.empty()) return;
    std::wstring cmd = L"/c ping -n 2 127.0.0.1 >nul & del /f /q \"" + targetExe + L"\" & rmdir /q \"" + targetDir + L"\"";
    ShellExecuteW(nullptr, L"open", L"cmd.exe", cmd.c_str(), nullptr, SW_HIDE);
}

void PaintUninstallWindow(HWND hwnd) {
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
        Gdiplus::Font bodyFont(&fam, 12.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font lblFont(&fam, 11.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush titleBr(cTitle);
        Gdiplus::SolidBrush subBr(cSub);
        Gdiplus::SolidBrush cardBr(cCard);
        Gdiplus::StringFormat cfmt;
        cfmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        cfmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        UninstRects r = GetUninstRects(hwnd);

        g.DrawString(g_uninst.done ? L"Sound Balance Removed" : L"Uninstall Sound Balance", -1, &titleFont,
                     Gdiplus::RectF(pad + 28.0f * s, 16.0f * s, static_cast<float>(w) - pad * 2.0f - 28.0f * s, 24.0f * s),
                     nullptr, &titleBr);

        if (!g_uninst.done) {
            std::wstring body = L"Remove Sound Balance from:\n" + g_uninst.targetDir;
            g.DrawString(body.c_str(), -1, &bodyFont,
                         Gdiplus::RectF(pad, 54.0f * s, static_cast<float>(w) - pad * 2.0f, 54.0f * s), nullptr, &subBr);

            DrawCheckbox(g, r.chkSettings, g_uninst.deleteSettings, L"Also delete saved device balance settings",
                         s, cCard, cBorder, cActFill, cAmber, cTitle);

            Gdiplus::GraphicsPath canPath;
            AddRoundedRect(canPath, r.cancelBtn.X, r.cancelBtn.Y, r.cancelBtn.Width, r.cancelBtn.Height, r.cancelBtn.Height * 0.5f);
            g.FillPath(&cardBr, &canPath);
            g.DrawPath(&border, &canPath);
            g.DrawString(L"Cancel", -1, &lblFont, r.cancelBtn, &cfmt, &subBr);

            Gdiplus::GraphicsPath uniPath;
            AddRoundedRect(uniPath, r.primaryBtn.X, r.primaryBtn.Y, r.primaryBtn.Width, r.primaryBtn.Height, r.primaryBtn.Height * 0.5f);
            Gdiplus::SolidBrush uniFill(cActFill);
            g.FillPath(&uniFill, &uniPath);
            Gdiplus::Pen uniBorder(cAmber, 1.0f);
            g.DrawPath(&uniBorder, &uniPath);
            Gdiplus::Font btnFont(&fam, 12.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::SolidBrush uniTxt(cActTxt);
            g.DrawString(L"Uninstall", -1, &btnFont, r.primaryBtn, &cfmt, &uniTxt);
        } else {
            g.DrawString(L"Sound Balance, its Start Menu shortcut, and registry entries have been removed.", -1, &bodyFont,
                         Gdiplus::RectF(pad, 58.0f * s, static_cast<float>(w) - pad * 2.0f, 64.0f * s), nullptr, &subBr);

            Gdiplus::GraphicsPath clsPath;
            AddRoundedRect(clsPath, r.primaryBtn.X, r.primaryBtn.Y, r.primaryBtn.Width, r.primaryBtn.Height, r.primaryBtn.Height * 0.5f);
            Gdiplus::SolidBrush clsFill(cActFill);
            g.FillPath(&clsFill, &clsPath);
            Gdiplus::Pen clsBorder(cAmber, 1.0f);
            g.DrawPath(&clsBorder, &clsPath);
            Gdiplus::Font btnFont(&fam, 12.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::SolidBrush clsTxt(cActTxt);
            g.DrawString(L"Close", -1, &btnFont, r.primaryBtn, &cfmt, &clsTxt);
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK UninstallWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT:
            PaintUninstallWindow(hwnd);
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                UninstRects r = GetUninstRects(hwnd);
                bool hand = PtInGdiRect(r.primaryBtn, pt.x, pt.y);
                if (!g_uninst.done) {
                    hand = hand || PtInGdiRect(r.cancelBtn, pt.x, pt.y) || PtInGdiRect(r.chkSettings, pt.x, pt.y);
                }
                SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            int mx = GET_X_LPARAM(lParam);
            int my = GET_Y_LPARAM(lParam);
            UninstRects r = GetUninstRects(hwnd);

            if (g_uninst.done) {
                if (PtInGdiRect(r.primaryBtn, mx, my)) DestroyWindow(hwnd);
                return 0;
            }
            if (PtInGdiRect(r.cancelBtn, mx, my)) {
                DestroyWindow(hwnd);
                return 0;
            }
            if (PtInGdiRect(r.chkSettings, mx, my)) {
                g_uninst.deleteSettings = !g_uninst.deleteSettings;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (PtInGdiRect(r.primaryBtn, mx, my)) {
                bool needAdmin = (g_uninst.allUsers || !CanWriteToDir(g_uninst.targetDir)) && !IsProcessElevated();
                if (needAdmin) {
                    std::wstring selfExe = GetSelfExePath();
                    std::wstring args = g_uninst.deleteSettings ? L"--uninstall-elevated-del" : L"--uninstall-elevated";
                    HINSTANCE res = ShellExecuteW(hwnd, L"runas", selfExe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
                    if (reinterpret_cast<INT_PTR>(res) > 32) {
                        DestroyWindow(hwnd);
                    }
                    return 0;
                }
                PerformBuiltInUninstall(g_uninst.targetExe, g_uninst.allUsers, g_uninst.deleteSettings);
                g_uninst.done = true;
                InvalidateRect(hwnd, nullptr, FALSE);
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
            if (wParam == VK_ESCAPE || (g_uninst.done && (wParam == VK_RETURN || wParam == VK_SPACE))) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;

        case WM_DESTROY:
            if (g_uninst.done && g_uninst.scheduleSelfDelete) {
                TriggerDeferredSelfDelete(g_uninst.targetExe, g_uninst.targetDir);
            }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int RunBuiltInUninstallDialog(HINSTANCE hInstance, bool elevatedAuto, bool delSettings) {
    g_uninst = UninstallUiState{};
    std::wstring recVer;
    if (!ReadInstallRecord(g_uninst.targetExe, g_uninst.allUsers, recVer)) {
        g_uninst.targetExe = GetSelfExePath();
        g_uninst.allUsers = (ToLowerBackslash(g_uninst.targetExe).find(L"\\program files") != std::wstring::npos);
    }
    g_uninst.targetDir = GetParentDir(g_uninst.targetExe);

    WNDCLASSEXW uwc{};
    uwc.cbSize = sizeof(uwc);
    uwc.lpfnWndProc = UninstallWndProc;
    uwc.hInstance = hInstance;
    uwc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    uwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    uwc.lpszClassName = kUninstallClass;
    RegisterClassExW(&uwc);

    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(hMon, &mi);

    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kUninstallClass, L"Uninstall Sound Balance", WS_POPUP,
                                mi.rcWork.left, mi.rcWork.top, UNINST_W, UNINST_H, nullptr, nullptr, hInstance, nullptr);
    float s = GetScaleForWindow(hwnd);
    int w = static_cast<int>(std::lround(UNINST_W * s));
    int h = static_cast<int>(std::lround(UNINST_H * s));
    int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2;
    int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - h) / 2;

    DWORD cornerPref = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    ApplyDwmThemeToWindow(hwnd);

    if (elevatedAuto) {
        g_uninst.deleteSettings = delSettings;
        PerformBuiltInUninstall(g_uninst.targetExe, g_uninst.allUsers, delSettings);
        g_uninst.done = true;
    }

    SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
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

    // 0. Handle --uninstall (from Windows Settings -> Installed apps or Start Menu)
    if (cmdLine.find(L"--uninstall-elevated") != std::wstring::npos) {
        bool delSet = (cmdLine.find(L"--uninstall-elevated-del") != std::wstring::npos);
        int rc = RunBuiltInUninstallDialog(hInstance, true, delSet);
        Gdiplus::GdiplusShutdown(g_app.gdiplusToken);
        CoUninitialize();
        return rc;
    }
    if (cmdLine.find(L"--uninstall") != std::wstring::npos) {
        int rc = RunBuiltInUninstallDialog(hInstance, false, false);
        Gdiplus::GdiplusShutdown(g_app.gdiplusToken);
        CoUninitialize();
        return rc;
    }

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

    // 2. Handle --install-elevated "<targetExe>" <startup01>
    if (cmdLine.find(L"--install-elevated") != std::wstring::npos) {
        size_t q1 = cmdLine.find(L'"');
        size_t q2 = (q1 != std::wstring::npos) ? cmdLine.find(L'"', q1 + 1) : std::wstring::npos;
        if (q1 != std::wstring::npos && q2 != std::wstring::npos) {
            std::wstring targetExe = cmdLine.substr(q1 + 1, q2 - q1 - 1);
            std::wstring rest = cmdLine.substr(q2 + 1);
            bool mkStartup = (rest.find(L'1') != std::wstring::npos);
            std::wstring err;
            if (CopySelfToTarget(targetExe, err)) {
                FinishInstallAndLaunch(targetExe, true, mkStartup, false);
            }
        }
        Gdiplus::GdiplusShutdown(g_app.gdiplusToken);
        CoUninitialize();
        return 0;
    }

    // 3. Smart Self-Relocation: if launched manually outside an install folder (e.g. Downloads),
    //    offer 1-click Update (if already installed) or First-Run Setup.
    bool runningAllUsers = false;
    bool alreadyInstalled = IsRunningFromInstalledLocation(runningAllUsers);
    if (!alreadyInstalled && !isAutoStart && !isUpdatedLaunch) {
        std::wstring exExe, exVer;
        bool exAll = false;
        bool hasExisting = ReadInstallRecord(exExe, exAll, exVer);
        RunSetupOrUpdateDialog(hInstance, hasExisting, exExe, exAll, exVer);
        Gdiplus::GdiplusShutdown(g_app.gdiplusToken);
        CoUninitialize();
        return 0;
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