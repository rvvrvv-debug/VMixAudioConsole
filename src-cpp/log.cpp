// VMixAudioConsole — простой журнал (UTF-8, рядом с exe); пароли не пишем.
#include "app.h"

#include <fstream>
#include <mutex>
#include <cstdarg>
#include <cstdio>
#include <ctime>

static std::mutex g_logMtx;
static std::wstring g_logPath;

static void WriteLog(const wchar_t* level, const wchar_t* fmt, va_list ap) {
    wchar_t msg[4096];
    swprintf(msg, 4096, L"%s", L"");
    _vsnwprintf_s(msg, 4096, _TRUNCATE, fmt, ap);

    wchar_t timebuf[64];
    SYSTEMTIME st;
    GetLocalTime(&st);
    swprintf(timebuf, 64, L"%04u-%02u-%02u %02u:%02u:%02u.%03u",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    std::lock_guard<std::mutex> lock(g_logMtx);
    if (g_logPath.empty()) g_logPath = g_cfg.logPath;
    if (g_logPath.empty()) g_logPath = L"VMixAudioConsole.log";
    // простая ротация: не даём журналу разрастаться (4 МБ -> .1)
    {
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (GetFileAttributesExW(g_logPath.c_str(), GetFileExInfoStandard, &fad)) {
            ULARGE_INTEGER sz;
            sz.LowPart = fad.nFileSizeLow;
            sz.HighPart = fad.nFileSizeHigh;
            if (sz.QuadPart > 4ULL * 1024ULL * 1024ULL) {
                std::wstring old = g_logPath + L".1";
                MoveFileExW(g_logPath.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
            }
        }
    }
    std::ofstream f(WideToUtf8(g_logPath), std::ios::binary | std::ios::app);
    if (f) {
        f << WideToUtf8(timebuf) << " [" << WideToUtf8(level) << "] " << WideToUtf8(msg) << "\r\n";
    }
}

void Log(const wchar_t* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    WriteLog(L"INFO", fmt, ap);
    va_end(ap);
}

void LogDev(const wchar_t* fmt, ...) {
    if (!g_cfg.dev) return;
    va_list ap;
    va_start(ap, fmt);
    WriteLog(L"DEV", fmt, ap);
    va_end(ap);
}
