// VMixAudioConsole — конфигурация (простой key=value INI в UTF-8 рядом с exe)
#include "app.h"

#include <fstream>
#include <sstream>
#include <algorithm>
#include <cwchar>
#include <cstdarg>
#include <cstdio>

Config g_cfg;

static std::wstring TrimW(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) ++a;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) --b;
    return s.substr(a, b - a);
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring FormatDouble(double v, int decimals) {
    wchar_t buf[64];
    swprintf(buf, 64, L"%.*f", decimals, v);
    return buf;
}

std::wstring GetExeDir() {
    wchar_t path[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, path, (DWORD)(sizeof(path) / sizeof(path[0])));
    if (n == 0 || n >= sizeof(path) / sizeof(path[0])) return L".";
    std::wstring s(path, n);
    size_t p = s.find_last_of(L"\\/");
    if (p == std::wstring::npos) return L".";
    return s.substr(0, p);
}

bool LoadConfig(Config& cfg) {
    cfg.exeDir = GetExeDir();
    cfg.configPath = cfg.exeDir + L"\\" APP_DATA_PREFIX L".ini";
    cfg.logPath = cfg.exeDir + L"\\" APP_DATA_PREFIX L".log";
    DeleteFileW((cfg.configPath + L".tmp").c_str()); // остаток от прерванной записи

    std::ifstream in(WideToUtf8(cfg.configPath), std::ios::binary);
    if (!in) {
        // создаём шаблон конфигурации
        std::ofstream out(WideToUtf8(cfg.configPath), std::ios::binary);
        if (out) {
            out << "# VMixAudioConsole.ini — настройки пульта\r\n"
                   "# host: IP vMix (127.0.0.1 — если пульт на машине vMix, иначе LAN-адрес)\r\n"
                   "host=127.0.0.1\r\n"
                   "http_port=8088\r\n"
                   "tcp_port=8099\r\n"
                   "login=admin\r\n"
                   "password=\r\n"
                   "poll_ms=67\r\n"
                   "dev=0\r\n";
        }
        return true;
    }

    std::stringstream ss;
    ss << in.rdbuf();
    std::string text = ss.str();
    std::string line;
    std::istringstream lines(text);
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::wstring w = TrimW(Utf8ToWide(line));
        if (w.empty() || w[0] == L'#') continue;
        size_t eq = w.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring key = TrimW(w.substr(0, eq));
        std::wstring val = TrimW(w.substr(eq + 1));
        if (key == L"host" && !val.empty()) cfg.host = val;
        else if (key == L"http_port") cfg.httpPort = _wtoi(val.c_str());
        else if (key == L"tcp_port") cfg.tcpPort = _wtoi(val.c_str());
        else if (key == L"login") cfg.login = val;
        else if (key == L"password") cfg.password = val;
        else if (key == L"poll_ms") cfg.pollMs = _wtoi(val.c_str());
        else if (key == L"dev") cfg.dev = (_wtoi(val.c_str()) != 0);
    }
    if (cfg.httpPort < 1 || cfg.httpPort > 65535) cfg.httpPort = 8088;
    if (cfg.tcpPort < 1 || cfg.tcpPort > 65535) cfg.tcpPort = 8099;
    if (cfg.pollMs < 20) cfg.pollMs = 20;
    if (cfg.pollMs > 1000) cfg.pollMs = 1000;
    return true;
}

bool SaveConfig(const Config& cfg) {
    // сохраняем все поля; пароль пишется в локальный ini как есть (файл не коммитим)
    std::ostringstream ss;
    ss << "# VMixAudioConsole.ini — настройки пульта\r\n"
          "# host: IP vMix (127.0.0.1 — если пульт на машине vMix, иначе LAN-адрес)\r\n"
       << "host=" << WideToUtf8(cfg.host) << "\r\n"
       << "http_port=" << cfg.httpPort << "\r\n"
       << "tcp_port=" << cfg.tcpPort << "\r\n"
       << "login=" << WideToUtf8(cfg.login) << "\r\n"
       << "password=" << WideToUtf8(cfg.password) << "\r\n"
       << "poll_ms=" << cfg.pollMs << "\r\n"
       << "dev=" << (cfg.dev ? 1 : 0) << "\r\n";
    const std::string data = ss.str();
    auto writeFile = [](const std::wstring& path, const std::string& d) -> bool {
        std::ofstream f(WideToUtf8(path), std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(d.data(), (std::streamsize)d.size());
        f.flush();
        return f.good();
    };
    const std::wstring tmp = cfg.configPath + L".tmp";
    if (writeFile(tmp, data)) {
        for (int attempt = 0; attempt < 6; ++attempt) {
            if (MoveFileExW(tmp.c_str(), cfg.configPath.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
            Sleep(4);
        }
        DeleteFileW(tmp.c_str());
    }
    return writeFile(cfg.configPath, data);
}