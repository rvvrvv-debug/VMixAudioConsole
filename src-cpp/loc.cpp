// VMixAudioConsole — локализация: встроенные русский и английский + внешние *.lng рядом с exe
#include "app.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <sstream>

static std::map<std::wstring, std::wstring> g_en;
static std::map<std::wstring, std::wstring> g_ru;
static std::map<std::wstring, std::wstring> g_active;
static std::vector<LangInfo> g_langs;
static std::wstring g_currentId = L"ru";
static std::wstring g_exeDir;

static void AddBilingual(const wchar_t* key, const wchar_t* ru, const wchar_t* en) {
    g_ru[key] = ru;
    g_en[key] = en;
}

static void BuildBuiltin() {
    if (!g_en.empty()) return;
    AddBilingual(L"demo.subtitle", L"демо-симулятор интерфейса", L"interface demo simulator");
    AddBilingual(L"demo.status",
        L"ДЕМО-РЕЖИМ · виртуальный vMix 30 · входов: %d (аудио: %d) · %d Гц",
        L"DEMO MODE · virtual vMix 30 · inputs: %d (audio: %d) · %d Hz");
    AddBilingual(L"demo.link.subtitle",
        L"Демо-режим: настройки сохраняются в VMixAudioConsole-Demo.ini; подключение к vMix не выполняется — это симулятор для ознакомления с интерфейсом.",
        L"Demo mode: settings are saved to VMixAudioConsole-Demo.ini; no connection to vMix is made — this is a simulator for UI preview.");    AddBilingual(L"app.subtitle", L"пульт аудиовходов", L"audio input console");
    AddBilingual(L"app.ai", L"AI-ассистент: %ls", L"AI assistant: %ls");
    AddBilingual(L"status.connected",
        L"vMix %ls%ls · %ls:%d · входов: %d (аудио: %d) · %d Гц",
        L"vMix %ls%ls · %ls:%d · inputs: %d (audio: %d) · %d Hz");
    AddBilingual(L"status.noconn", L"НЕТ СВЯЗИ · %ls:%d%ls", L"NO CONNECTION · %ls:%d%ls");
    AddBilingual(L"service.info",
        L"сервис: %d Гц · XML %.1f КБ · команд %llu · ошибок %llu",
        L"service: %d Hz · XML %.1f KB · commands %llu · errors %llu");
    AddBilingual(L"dev.label", L"Режим разработчика", L"Developer mode");
    AddBilingual(L"bus.label.a", L"Студия", L"Studio");
    AddBilingual(L"bus.label.b", L"Zoom", L"Zoom");
    AddBilingual(L"bus.label.c", L"Запись", L"Record");
    AddBilingual(L"bus.label.d", L"Cable D", L"Cable D");
    AddBilingual(L"master.mix", L"Master mix", L"Master mix");
    AddBilingual(L"master.bus", L"мастер-шина", L"bus master");
    AddBilingual(L"setup.settings.title", L"Настройки интерфейса", L"Interface settings");
    AddBilingual(L"setup.theme", L"Тема", L"Theme");
    AddBilingual(L"setup.theme.dark", L"Тёмная", L"Dark");
    AddBilingual(L"setup.theme.light", L"Светлая", L"Light");
    AddBilingual(L"setup.lang", L"Язык", L"Language");
    AddBilingual(L"setup.counts",
        L"всего: %d · с аудио: %d · видимых: %d · скрытых: %d",
        L"total: %d · with audio: %d · visible: %d · hidden: %d");
    AddBilingual(L"setup.hint",
        L"Галочка visible — показывать вход в пульте (снятие: AudioOff + SoloOff, шины сохраняются); новые входы скрыты. MONO — ручная пометка (BAL → MONO); vMix не отдаёт каналы по API.",
        L"Visible checkbox — show input in console (off: AudioOff + SoloOff, buses kept); new inputs are hidden. MONO — manual flag (BAL → MONO); vMix does not expose channels via API.");
    AddBilingual(L"setup.no_audio", L"нет аудио", L"no audio");
    AddBilingual(L"setup.no_vmix_inputs", L"vMix не вернул входов", L"vMix returned no inputs");
    AddBilingual(L"setup.no_connection", L"Нет связи с vMix", L"No connection to vMix");
    AddBilingual(L"main.no_data", L"Нет данных от vMix", L"No data from vMix");
    AddBilingual(L"main.check_config",
        L"Проверьте VMixAudioConsole.ini и Web Controller vMix",
        L"Check VMixAudioConsole.ini and vMix Web Controller");
    AddBilingual(L"bus.empty", L"На шине «%ls» нет видимых входов", L"No visible inputs on bus “%ls”");
    AddBilingual(L"main.empty",
        L"Нет видимых входов с аудио — включите их в SETUP",
        L"No visible audio inputs — enable them in SETUP");
    AddBilingual(L"edit.hint.bus",
        L"подпись шины · Enter — сохранить, Esc — отмена",
        L"bus label · Enter — save, Esc — cancel");
    AddBilingual(L"edit.hint.input",
        L"имя входа · пусто = как в vMix · Enter — сохранить",
        L"input name · empty = as in vMix · Enter — save");
    AddBilingual(L"link.title", L"Подключение к vMix", L"Connect to vMix");
    AddBilingual(L"link.subtitle",
        L"Настройки сохраняются в VMixAudioConsole.ini и применяются сразу (опрос vMix перезапускается).",
        L"Settings are saved to VMixAudioConsole.ini and applied immediately (vMix polling restarts).");
    AddBilingual(L"link.host", L"Хост / IP vMix", L"vMix host / IP");
    AddBilingual(L"link.http", L"HTTP-порт", L"HTTP port");
    AddBilingual(L"link.tcp", L"TCP-порт", L"TCP port");
    AddBilingual(L"link.login", L"Логин", L"Login");
    AddBilingual(L"link.password", L"Пароль", L"Password");
    AddBilingual(L"link.showpass", L"показать пароль", L"show password");
    AddBilingual(L"link.cancel", L"Отмена", L"Cancel");
    AddBilingual(L"link.save", L"Сохранить и подключить", L"Save & connect");
    AddBilingual(L"link.hint", L"Esc — отмена · Enter — сохранить · Tab — поле",
                               L"Esc — cancel · Enter — save · Tab — field");
    AddBilingual(L"link.err.host", L"Укажите IP или имя хоста vMix", L"Enter vMix IP or hostname");
    AddBilingual(L"link.err.http", L"HTTP-порт: целое число 1–65535", L"HTTP port: integer 1–65535");
    AddBilingual(L"link.err.tcp", L"TCP-порт: целое число 1–65535", L"TCP port: integer 1–65535");
    AddBilingual(L"err.xml_empty", L"пустой XML", L"empty XML");
    AddBilingual(L"err.xml_novmix", L"в ответе нет <vmix>", L"response has no <vmix>");
    AddBilingual(L"err.http_init", L"WinHttpOpen: не удалось инициализировать HTTP", L"WinHttpOpen: failed to initialize HTTP");
    AddBilingual(L"err.connect", L"не удалось подключиться к %ls:%d", L"failed to connect to %ls:%d");
    AddBilingual(L"err.http_req", L"WinHttpOpenRequest: ошибка", L"WinHttpOpenRequest: error");
    AddBilingual(L"err.http_noresp", L"нет ответа vMix (WinHTTP %llu)", L"no response from vMix (WinHTTP %llu)");
    AddBilingual(L"err.http_read", L"ошибка чтения ответа vMix", L"error reading vMix response");
    AddBilingual(L"err.xml_read", L"ошибка чтения XML", L"error reading XML");
    AddBilingual(L"err.http_auth", L"HTTP %d: нужен логин/пароль vMix Web Controller", L"HTTP %d: vMix Web Controller login/password required");
    AddBilingual(L"err.http_status", L"HTTP %d от vMix", L"HTTP %d from vMix");
    AddBilingual(L"err.no_data", L"нет данных vMix", L"no data from vMix");    AddBilingual(L"err.d2d", L"Не удалось инициализировать Direct2D/DirectWrite", L"Failed to initialize Direct2D/DirectWrite");
    AddBilingual(L"err.window", L"Не удалось создать окно", L"Failed to create window");
}

static std::wstring TrimW(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) ++a;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) --b;
    return s.substr(a, b - a);
}

static std::wstring UnescapeLng(const std::wstring& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\\' && i + 1 < s.size()) {
            wchar_t n = s[++i];
            if (n == L'n') out.push_back(L'\n');
            else if (n == L't') out.push_back(L'\t');
            else if (n == L'r') out.push_back(L'\r');
            else if (n == L'\\') out.push_back(L'\\');
            else { out.push_back(L'\\'); out.push_back(n); }
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

static bool ParseLngFile(const std::wstring& path, std::map<std::wstring, std::wstring>& out) {
    std::ifstream in(WideToUtf8(path), std::ios::binary);
    if (!in) return false;
    std::string lineUtf8;
    bool first = true;
    while (std::getline(in, lineUtf8)) {
        if (!lineUtf8.empty() && lineUtf8.back() == '\r') lineUtf8.pop_back();
        if (first) {
            first = false;
            if (lineUtf8.size() >= 3 && (unsigned char)lineUtf8[0] == 0xEF && (unsigned char)lineUtf8[1] == 0xBB && (unsigned char)lineUtf8[2] == 0xBF)
                lineUtf8.erase(0, 3);
        }
        std::wstring line = TrimW(Utf8ToWide(lineUtf8));
        if (line.empty() || line[0] == L'#' || line[0] == L';') continue;
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring key = TrimW(line.substr(0, eq));
        std::wstring val = UnescapeLng(TrimW(line.substr(eq + 1)));
        if (!key.empty()) out[key] = val;
    }
    return true;
}

static void EnsureTemplateFile() {
    if (g_exeDir.empty()) return;
    namespace fs = std::filesystem;
    std::error_code ec;
    bool haveLng = false;
    for (const auto& e : fs::directory_iterator(fs::path(g_exeDir), ec)) {
        if (ec) break;
        if (!e.is_regular_file()) continue;
        std::wstring name = e.path().filename().wstring();
        std::wstring low = name;
        for (auto& c : low) if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
        if (low.size() > 4 && low.substr(low.size() - 4) == L".lng") { haveLng = true; break; }
    }
    if (haveLng) return;
    std::wstring path = g_exeDir + L"\\language-template.lng";
    std::ofstream out(WideToUtf8(path), std::ios::binary | std::ios::trunc);
    if (!out) return;
    out << "# VMixAudioConsole language file / шаблон языка\r\n"
           "# 1. Переименуйте файл, например в Deutsch.lng (расширение .lng обязательно).\r\n"
           "# 2. Измените language=Deutsch ниже — это имя появится в SETUP → Язык.\r\n"
           "# 3. Переводите значения после '=', ключи не меняйте; сохраняйте %d, %ls, %.1f и т. п.\r\n"
           "# 4. Кодировка UTF-8. Недостающие ключи берутся из встроенного английского.\r\n"
           "# Файлы *.lng рядом с VMixAudioConsole.exe подхватываются автоматически.\r\n"
           "# 1. Rename this file, e.g. Deutsch.lng (.lng extension required).\r\n"
           "# 2. Change language=Deutsch below — this name appears in SETUP -> Language.\r\n"
           "# 3. Translate values after '='; keep keys and %d / %ls / %.1f placeholders.\r\n"
           "# 4. UTF-8. Missing keys fall back to built-in English.\r\n"
           "language=Template\r\n"
           "code=template\r\n";
    for (const auto& kv : g_en) {
        out << WideToUtf8(kv.first) << "=" << WideToUtf8(kv.second) << "\r\n";
    }
}

void LocRefresh(const std::wstring& exeDir, const std::wstring& langId) {
    BuildBuiltin();
    g_exeDir = exeDir;
    g_langs.clear();
    g_langs.push_back({ L"ru", L"Русский", true });
    g_langs.push_back({ L"en", L"English", true });
    namespace fs = std::filesystem;
    std::error_code ec;
    struct Ext { std::wstring file; std::wstring display; };
    std::vector<Ext> exts;
    for (const auto& e : fs::directory_iterator(fs::path(exeDir), ec)) {
        if (ec) break;
        if (!e.is_regular_file()) continue;
        std::wstring name = e.path().filename().wstring();
        std::wstring low = name;
        for (auto& c : low) if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
        if (low.size() <= 4 || low.substr(low.size() - 4) != L".lng") continue;
        std::map<std::wstring, std::wstring> m;
        std::wstring display;
        if (ParseLngFile(e.path().wstring(), m)) {
            auto it = m.find(L"language");
            if (it != m.end() && !it->second.empty()) display = it->second;
        }
        if (display.empty()) display = name.substr(0, name.size() - 4);
        exts.push_back({ name, display });
    }
    std::sort(exts.begin(), exts.end(), [](const Ext& a, const Ext& b) { return a.file < b.file; });
    for (const auto& x : exts) g_langs.push_back({ x.file, x.display, false });
    LocSetLanguage(langId);
}

void LocInit(const std::wstring& exeDir, const std::wstring& langId) {
    BuildBuiltin();
    g_exeDir = exeDir;
    EnsureTemplateFile();
    LocRefresh(exeDir, langId);
}

bool LocSetLanguage(const std::wstring& id) {
    BuildBuiltin();
    if (id == L"ru") { g_active = g_ru; g_currentId = L"ru"; return true; }
    if (id == L"en") { g_active = g_en; g_currentId = L"en"; return true; }
    for (const auto& l : g_langs) {
        if (!l.builtin && l.id == id) {
            std::map<std::wstring, std::wstring> m;
            if (!ParseLngFile(g_exeDir + L"\\" + id, m)) break;
            g_active.clear();
            for (const auto& kv : m) {
                if (kv.first == L"language" || kv.first == L"code") continue;
                g_active[kv.first] = kv.second;
            }
            g_currentId = id;
            return true;
        }
    }
    // файл не найден / удалён — откат на встроенный русский
    g_active = g_ru;
    g_currentId = L"ru";
    return false;
}

const std::vector<LangInfo>& LocLanguages() { return g_langs; }
const std::wstring& LocCurrentId() { return g_currentId; }

const std::wstring& Tr(const wchar_t* key) {
    BuildBuiltin();
    auto it = g_active.find(key);
    if (it != g_active.end()) return it->second;
    auto ie = g_en.find(key);
    if (ie != g_en.end()) return ie->second;
    static std::wstring fallback;
    fallback = key;
    return fallback;
}

std::wstring TrFmt(const wchar_t* key, ...) {
    const std::wstring& f = Tr(key);
    wchar_t buf[2048];
    va_list ap;
    va_start(ap, key);
    _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, f.c_str(), ap);
    va_end(ap);
    buf[_countof(buf) - 1] = L'\0';
    return std::wstring(buf);
}
