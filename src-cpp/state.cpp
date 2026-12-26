// VMixAudioConsole — сохраняемое состояние (видимость и локальные подписи по GUID vMix)
#include "app.h"

#include <fstream>
#include <sstream>
#include <string>

static std::wstring TrimW(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) ++a;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) --b;
    return s.substr(a, b - a);
}

bool LoadAppState(AppState& st, const std::wstring& path) {
    const std::wstring p = path; // копия: path может ссылаться на st.path
    st = AppState();
    st.path = p;
    std::ifstream in(WideToUtf8(p), std::ios::binary);
    if (!in) {
        st.firstRun = true;
        return false;
    }
    st.firstRun = false;
    std::string lineUtf8;
    while (std::getline(in, lineUtf8)) {
        if (!lineUtf8.empty() && lineUtf8.back() == '\r') lineUtf8.pop_back();
        std::wstring line = TrimW(Utf8ToWide(lineUtf8));
        if (line.empty() || line[0] == L'#' || line[0] == L';') continue;
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring key = TrimW(line.substr(0, eq));
        std::wstring val = TrimW(line.substr(eq + 1));
        if (key == L"theme") { st.theme = (val == L"light") ? L"light" : L"dark"; continue; }
        if (key == L"lang") { if (!val.empty()) st.lang = val; continue; }
        const std::wstring vprefix = L"visible.";
        const std::wstring lprefix = L"label.";
        const std::wstring bprefix = L"bus.";
        const std::wstring mprefix = L"mono.";
        if (key.rfind(vprefix, 0) == 0 && key.size() > vprefix.size()) {
            InputPref& p2 = st.inputs[key.substr(vprefix.size())];
            p2.visible = (val == L"1" || val == L"true" || val == L"True" || val == L"yes");
        } else if (key.rfind(lprefix, 0) == 0 && key.size() > lprefix.size()) {
            st.inputs[key.substr(lprefix.size())].label = val;
        } else if (key.rfind(mprefix, 0) == 0 && key.size() > mprefix.size()) {
            st.inputs[key.substr(mprefix.size())].mono = (val == L"1" || val == L"true" || val == L"True");
        } else if (key.rfind(bprefix, 0) == 0 && key.size() == bprefix.size() + 1) {
            wchar_t letter = key[bprefix.size()];
            int b = -1;
            if (letter == L'M') b = 0;
            else if (letter >= L'A' && letter <= L'G') b = 1 + (letter - L'A');
            if (b >= 0) {
                st.busLabels[b] = val;
                st.busLabelSet[b] = true;
            }
        }
    }
    return true;
}

static bool WriteTextFile(const std::wstring& path, const std::string& data) {
    std::ofstream out(WideToUtf8(path), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(data.data(), (std::streamsize)data.size());
    out.flush();
    return out.good();
}

bool SaveAppState(const AppState& st) {
    std::ostringstream ss;
    ss << "# VMixAudioConsole state v1 — видимость и подписи входов по GUID vMix\r\n"
          "# visible.<guid>=1|0 (1 — показывать в пульте, 0 — скрыт)\r\n"
          "# label.<guid>=... (локальная подпись входа; нет строки — имя из vMix)\r\n"
          "# bus.M|A..G=... (глобальная подпись шины; нет строки — подпись по умолчанию)\r\n"
          "# mono.<guid>=1 (ручная пометка моно: вместо BAL на линейке — плашка MONO)\r\n";
    ss << "theme=" << WideToUtf8(st.theme) << "\r\n";
    ss << "lang=" << WideToUtf8(st.lang) << "\r\n";
    for (const auto& kv : st.inputs) {
        ss << "visible." << WideToUtf8(kv.first) << "=" << (kv.second.visible ? 1 : 0) << "\r\n";
        if (!kv.second.label.empty()) {
            ss << "label." << WideToUtf8(kv.first) << "=" << WideToUtf8(kv.second.label) << "\r\n";
        }
        if (kv.second.mono) {
            ss << "mono." << WideToUtf8(kv.first) << "=1\r\n";
        }
    }
    static const wchar_t* letters = L"MABCDEFG";
    for (int b = 0; b < 8; ++b) {
        if (!st.busLabelSet[b]) continue;
        ss << "bus." << WideToUtf8(std::wstring(1, letters[b])) << "=" << WideToUtf8(st.busLabels[b]) << "\r\n";
    }
    const std::string data = ss.str();
    const std::wstring tmp = st.path + L".tmp";
    if (WriteTextFile(tmp, data)) {
        // атомарная замена; на Windows возможна кратковременная блокировка файла
        // (индексатор/антивирус) — пробуем несколько раз, затем пишем напрямую.
        for (int attempt = 0; attempt < 6; ++attempt) {
            if (MoveFileExW(tmp.c_str(), st.path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
            Sleep(4);
        }
        DeleteFileW(tmp.c_str());
    }
    return WriteTextFile(st.path, data);
}