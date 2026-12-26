// VMixAudioConsole — общие типы и интерфейсы (C++20 / Win32)
#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <string>
#include <vector>
#include <array>
#include <atomic>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <deque>
#include <map>
#include <set>

#ifdef DEMO_BUILD
#define APP_NAME L"VMixAudioConsole Demo"
#define APP_DATA_PREFIX L"VMixAudioConsole-Demo"
#define APP_WND_CLASS L"VMixAudioConsoleDemoWnd"
#define APP_MUTEX_NAME L"Local\\VMixAudioConsole.Demo.SingleInstance"
#else
#define APP_NAME L"VMixAudioConsole"
#define APP_DATA_PREFIX L"VMixAudioConsole"
#define APP_WND_CLASS L"VMixAudioConsoleWnd"
#define APP_MUTEX_NAME L"Local\\VMixAudioConsole.SingleInstance"
#endif
#define APP_VERSION L"1.0.0"
#define APP_AUTHOR L"Виктор (RVic)"
#define APP_SITE_LABEL L"rvicpro.ru"
#define APP_SITE_URL L"https://rvicpro.ru/"
#define APP_AI_CREDIT L"DeepSeek"
#define APP_LICENSE L"MIT License"
struct Config {
    std::wstring host = L"127.0.0.1";
    int httpPort = 8088;
    int tcpPort = 8099;
    std::wstring login = L"admin";
    std::wstring password;          // пусто = без Basic Auth
    int pollMs = 67;                // ~15 Гц
    bool dev = false;
    std::wstring exeDir;
    std::wstring configPath;
    std::wstring logPath;
};

extern Config g_cfg;

void Log(const wchar_t* fmt, ...);
void LogDev(const wchar_t* fmt, ...);
std::wstring GetExeDir();
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
std::wstring FormatDouble(double v, int decimals);
bool LoadConfig(Config& cfg);
bool SaveConfig(const Config& cfg);

// Состояние одного входа vMix (только входы с аудио-атрибутами).
struct InputState {
    std::wstring key;               // GUID входа (используем для команд)
    std::wstring title;
    std::wstring type;
    int number = 0;
    bool hasAudio = false;
    bool muted = false;
    bool solo = false;
    bool soloPFL = false;
    double volumeXml = 0.0;         // volume из XML (амплитуда*100)
    double uiVolume = 0.0;          // 0..100 (как фейдер vMix)
    double balance = 0.0;           // -1..1
    double gainDb = 0.0;            // 0..24
    double meterL = 0.0;            // 0..1 (pre-fader, если включён Meters Pre-Fader)
    double meterR = 0.0;
    bool bus[8] = { false, false, false, false, false, false, false, false }; // M,A..G
    bool pgm = false;
    bool pvw = false;
};

struct BusState {
    bool available = false;
    std::wstring id;                // "M", "A".."G"
    double volumeXml = 100.0;
    double uiVolume = 100.0;
    bool muted = false;
    bool solo = false;
    bool sendToMaster = false;
    double meterL = 0.0;
    double meterR = 0.0;
};

struct Snapshot {
    bool connected = false;
    std::wstring version;
    std::wstring edition;
    std::wstring error;
    unsigned long long seq = 0;
    size_t lastXmlBytes = 0;
    std::vector<InputState> inputs;
    BusState master;                // id="M"
    BusState buses[7];              // A..G
    double headphonesVolume = 0.0;  // из XML (амплитуда*100)
};

struct InputPref {
    bool visible = true;
    std::wstring label;   // локальная подпись входа; пусто = title из vMix
    bool mono = false;    // ручная пометка «моно»: BAL -> плашка MONO (vMix не отдаёт каналы)
};

// Состояние приложения, сохраняемое рядом с exe (VMixAudioConsole.state), по GUID входа.
struct AppState {
    std::wstring path;
    std::wstring theme = L"dark";   // "dark" | "light"
    std::wstring lang = L"ru";      // "ru", "en" или имя внешнего *.lng
    std::map<std::wstring, InputPref> inputs;
    std::array<std::wstring, 8> busLabels;   // M, A..G (глобальные подписи шин)
    std::array<bool, 8> busLabelSet{};
    bool firstRun = true;   // файла состояния ещё не было — текущие аудиовходы сеем видимыми
    bool dirty = false;
};
bool LoadAppState(AppState& st, const std::wstring& path);
bool SaveAppState(const AppState& st);
// Локализация (loc.cpp): встроенные ru/en + внешние *.lng рядом с exe
struct LangInfo {
    std::wstring id;        // "ru", "en" или имя файла *.lng
    std::wstring display;   // отображаемое имя языка
    bool builtin = false;
};
void LocInit(const std::wstring& exeDir, const std::wstring& langId);
void LocRefresh(const std::wstring& exeDir, const std::wstring& langId);
bool LocSetLanguage(const std::wstring& id);
const std::vector<LangInfo>& LocLanguages();
const std::wstring& LocCurrentId();
const std::wstring& Tr(const wchar_t* key);
std::wstring TrFmt(const wchar_t* key, ...);

// Парсер XML vMix (вынесен отдельно, чтобы можно было тестировать).
bool ParseVmixXml(const std::string& utf8xml, Snapshot& out, std::wstring& err);

class VmixClient {
public:
    VmixClient();
    ~VmixClient();

    void Start();
    void Stop();

    Snapshot GetSnapshot();
    unsigned long long CmdSent() const;
    unsigned long long CmdErrors() const;
    void Command(const std::wstring& query); // "SetVolume Input=<key>&Value=82"

private:
    void PollLoop();
    void CmdLoop();
    void Fail(const std::wstring& error, bool keepData);

    std::atomic<bool> running_{ false };
    std::thread pollThread_;
    std::thread cmdThread_;

    std::mutex stateMtx_;
    Snapshot state_;

    std::atomic<unsigned long long> cmdSent_{ 0 };
    std::atomic<unsigned long long> cmdErrors_{ 0 };
    std::mutex qMtx_;
    std::condition_variable qCv_;
    std::deque<std::wstring> queue_;
};
