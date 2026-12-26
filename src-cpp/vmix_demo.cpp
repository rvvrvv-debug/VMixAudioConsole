// VMixAudioConsole Demo — локальный симулятор vMix для демонстрации интерфейса.
// Реализует тот же класс VmixClient, что и vmix.cpp, но без сети, звука и vMix:
// виртуальные входы/шины, живые метры и применение команд к локальному состоянию.
#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <vector>

static double ClampD(double v, double lo, double hi) {
    return std::max(lo, std::min(hi, v));
}

static std::wstring UpperW(std::wstring s) {
    for (auto& c : s) if (c >= L'a' && c <= L'z') c = (wchar_t)(c - L'a' + L'A');
    return s;
}

static double VmixXmlFromUi(double ui) {
    return pow(ClampD(ui, 0.0, 100.0) / 100.0, 4.0) * 100.0;
}

struct DemoInputDef {
    const wchar_t* key;
    const wchar_t* title;
    const wchar_t* type;
    int number;
    bool audio;
    double uiVolume;
    double gainDb;
    bool pgm;
    bool pvw;
    unsigned busMask; // bit0=M, bit1=A ... bit7=G
};

static const DemoInputDef kDemoInputs[] = {
    { L"demo-01", L"Speaker 1",   L"Zoom",      1,  true,  82.0, 0.0, true,  false, 0b00000011 }, // M,A
    { L"demo-02", L"Speaker 2",   L"Zoom",      2,  true,  76.0, 0.0, false, false, 0b00000011 }, // M,A
    { L"demo-03", L"Presenter",   L"Audio",     3,  true,  86.0, 0.0, false, true,  0b00000011 }, // M,A
    { L"demo-04", L"Host Mic",    L"Audio",     4,  true,  88.0, 6.0, true,  false, 0b00000011 }, // M,A
    { L"demo-05", L"Music",       L"AudioFile", 5,  true,  62.0, 0.0, false, false, 0b00000101 }, // M,B
    { L"demo-06", L"Background",  L"AudioFile", 6,  true,  45.0, 0.0, false, false, 0b00000001 }, // M
    { L"demo-07", L"Remote Guest",L"SRT",       7,  true,  72.0, 0.0, false, false, 0b00000011 }, // M,A
    { L"demo-08", L"Intercom",    L"Audio",     8,  true,  55.0, 0.0, false, false, 0b00000001 }, // M
    { L"demo-09", L"Playback",    L"AudioFile", 9,  true,  74.0, 0.0, false, false, 0b00001001 }, // M,C
    { L"demo-10", L"Phone",       L"Audio",     10, true,  68.0, 0.0, false, false, 0b00000011 }, // M,A
    { L"demo-11", L"Camera 1",    L"Camera",    11, false, 0.0,  0.0, false, false, 0 },
    { L"demo-12", L"Camera 2",    L"Camera",    12, false, 0.0,  0.0, false, false, 0 },
    { L"demo-13", L"Logo Overlay",L"Image",     13, false, 0.0,  0.0, false, false, 0 },
};

static void InitDemoState(Snapshot& s) {
    s.connected = true;
    s.version = L"30.0.0.44";
    s.edition = L"Demo";
    s.error.clear();
    s.seq = 0;
    s.lastXmlBytes = 21750;
    s.inputs.clear();
    for (const auto& d : kDemoInputs) {
        InputState in;
        in.key = d.key;
        in.title = d.title;
        in.type = d.type;
        in.number = d.number;
        in.hasAudio = d.audio;
        in.muted = false;
        in.solo = false;
        in.soloPFL = false;
        in.uiVolume = d.audio ? d.uiVolume : 0.0;
        in.volumeXml = VmixXmlFromUi(in.uiVolume);
        in.balance = 0.0;
        in.gainDb = d.gainDb;
        in.meterL = 0.0;
        in.meterR = 0.0;
        for (int b = 0; b < 8; ++b) in.bus[b] = d.audio && ((d.busMask >> b) & 1u);
        in.pgm = d.pgm;
        in.pvw = d.pvw;
        s.inputs.push_back(in);
    }
    s.master = BusState();
    s.master.available = true;
    s.master.id = L"M";
    s.master.uiVolume = 95.0;
    s.master.volumeXml = VmixXmlFromUi(95.0);
    s.master.muted = false;
    s.master.solo = false;
    s.master.sendToMaster = true;
    s.master.meterL = s.master.meterR = 0.0;
    static const wchar_t* letters = L"MABCDEFG";
    for (int i = 0; i < 7; ++i) {
        BusState& b = s.buses[i];
        b.available = true;
        b.id = std::wstring(1, letters[i + 1]);
        b.uiVolume = (i == 1) ? 90.0 : 100.0;
        b.volumeXml = VmixXmlFromUi(b.uiVolume);
        b.muted = false;
        b.solo = false;
        b.sendToMaster = (i == 0 || i == 1); // A (Студия) и B (Zoom) в MAIN
        b.meterL = b.meterR = 0.0;
    }
    s.headphonesVolume = 0.0;
}

static const std::pair<std::wstring, std::wstring>* FindParam(
        const std::vector<std::pair<std::wstring, std::wstring>>& ps, const wchar_t* name) {
    for (const auto& p : ps) if (_wcsicmp(p.first.c_str(), name) == 0) return &p;
    return nullptr;
}

VmixClient::VmixClient() {}

VmixClient::~VmixClient() {
    running_ = false;
}

void VmixClient::Start() {
    std::lock_guard<std::mutex> lk(stateMtx_);
    if (state_.inputs.empty()) InitDemoState(state_);
    state_.connected = true;
    running_ = true;
    cmdSent_ = 0;
    cmdErrors_ = 0;
    Log(L"DEMO: симулятор интерфейса запущен (входов: %zu, с аудио: 10)", state_.inputs.size());
}

void VmixClient::Stop() {
    if (!running_.exchange(false)) return;
    std::lock_guard<std::mutex> lk(stateMtx_);
    state_.connected = false;
    Log(L"DEMO: симулятор остановлен");
}

Snapshot VmixClient::GetSnapshot() {
    std::lock_guard<std::mutex> lk(stateMtx_);
    bool run = running_.load();
    if (!run || state_.inputs.empty()) {
        state_.connected = run;
        return state_;
    }
    double t = (double)(GetTickCount64() % 600000ULL) / 1000.0;
    std::vector<std::pair<double, double>> sig(state_.inputs.size(), { 0.0, 0.0 });
    for (size_t i = 0; i < state_.inputs.size(); ++i) {
        InputState& in = state_.inputs[i];
        if (!in.hasAudio) { in.meterL = in.meterR = 0.0; continue; }
        double idx = (double)i;
        double phase = idx * 1.37;
        double base = 0.20 + 0.10 * sin(t * (1.3 + (idx - floor(idx / 5.0) * 5.0) * 0.17) + phase)
                           + 0.05 * sin(t * 2.7 + phase * 1.9);
        if (i == 3) { // Host Mic: периодический пик для демонстрации индикации клипа
            double c = fmod(t, 11.0);
            if (c > 7.5 && c < 8.3) base = 0.88 + 0.12 * (0.5 + 0.5 * sin(t * 38.0));
            else base *= 0.85;
        }
        double l = ClampD(0.12 + base * 0.80 + 0.025 * sin(t * 2.2 + phase), 0.02, 1.0);
        double r = ClampD(0.12 + base * 0.80 + 0.025 * cos(t * 2.5 + phase * 1.7), 0.02, 1.0);
        if (in.muted) { /* pre-fader метр в vMix продолжает идти даже при Mute */ }
        in.meterL = l;
        in.meterR = r;
        sig[i] = { l, r };
    }
    auto busMeter = [&](int busIdx) -> std::pair<double, double> {
        // busIdx = 0..7 (0=M, 1..7=A..G)
        double sl = 0.0, sr = 0.0;
        for (size_t i = 0; i < state_.inputs.size(); ++i) {
            const InputState& in = state_.inputs[i];
            if (!in.hasAudio || in.muted) continue;
            if (busIdx != 0 && !in.bus[busIdx]) continue;
            double g = 0.25 + 0.75 * (in.uiVolume / 100.0);
            sl += sig[i].first * g;
            sr += sig[i].second * g;
        }
        double k = (busIdx == 0) ? 0.16 : 0.22;
        return { ClampD(sl * k, 0.0, 0.95), ClampD(sr * k, 0.0, 0.95) };
    };
    auto m = busMeter(0);
    state_.master.meterL = m.first;
    state_.master.meterR = m.second;
    for (int b = 0; b < 7; ++b) {
        auto bm = busMeter(b + 1);
        state_.buses[b].meterL = bm.first;
        state_.buses[b].meterR = bm.second;
    }
    state_.connected = true;
    ++state_.seq;
    state_.lastXmlBytes = 21750 + (state_.seq % 5);
    return state_;
}

unsigned long long VmixClient::CmdSent() const { return cmdSent_.load(); }
unsigned long long VmixClient::CmdErrors() const { return cmdErrors_.load(); }

void VmixClient::Command(const std::wstring& query) {
    if (query.empty()) return;
    size_t sp = query.find(L' ');
    std::wstring fn = UpperW(sp == std::wstring::npos ? query : query.substr(0, sp));
    std::wstring rest = (sp == std::wstring::npos) ? L"" : query.substr(sp + 1);
    std::vector<std::pair<std::wstring, std::wstring>> ps;
    size_t pos = 0;
    while (pos <= rest.size()) {
        size_t amp = rest.find(L'&', pos);
        std::wstring tok = rest.substr(pos, amp == std::wstring::npos ? std::wstring::npos : amp - pos);
        if (!tok.empty()) {
            size_t eq = tok.find(L'=');
            if (eq == std::wstring::npos) ps.push_back({ tok, L"" });
            else ps.push_back({ tok.substr(0, eq), tok.substr(eq + 1) });
        }
        if (amp == std::wstring::npos) break;
        pos = amp + 1;
    }
    const auto* pInput = FindParam(ps, L"Input");
    const auto* pValue = FindParam(ps, L"Value");
    std::wstring key = pInput ? pInput->second : L"";
    std::wstring val = pValue ? pValue->second : L"";

    std::lock_guard<std::mutex> lk(stateMtx_);
    auto findInput = [&]() -> InputState* {
        for (auto& in : state_.inputs) if (in.key == key) return &in;
        return nullptr;
    };
    auto busIdxFromLetter = [](wchar_t ch) -> int {
        wchar_t u = (ch >= L'a' && ch <= L'z') ? (wchar_t)(ch - L'a' + L'A') : ch;
        if (u >= L'A' && u <= L'G') return (int)(u - L'A');
        return -1;
    };
    bool applied = false;
    if (fn == L"SETVOLUME") {
        if (InputState* in = findInput()) {
            double v = ClampD((double)_wtoi(val.c_str()), 0.0, 100.0);
            in->uiVolume = v;
            in->volumeXml = VmixXmlFromUi(v);
            applied = true;
        }
    } else if (fn == L"SETGAIN") {
        if (InputState* in = findInput()) {
            in->gainDb = ClampD((double)_wtoi(val.c_str()), 0.0, 24.0);
            applied = true;
        }
    } else if (fn == L"SETBALANCE") {
        if (InputState* in = findInput()) {
            double v = ClampD(wcstod(val.c_str(), nullptr), -1.0, 1.0);
            v = (v >= 0.0) ? floor(v * 100.0 + 0.5) / 100.0 : -floor(-v * 100.0 + 0.5) / 100.0;
            in->balance = v;
            applied = true;
        }
    } else if (fn == L"AUDIOON" || fn == L"AUDIOOFF") {
        if (InputState* in = findInput()) { in->muted = (fn == L"AUDIOOFF"); applied = true; }
    } else if (fn == L"SOLOON" || fn == L"SOLOOFF") {
        if (InputState* in = findInput()) { in->solo = (fn == L"SOLOON"); applied = true; }
    } else if (fn == L"AUDIOBUSON" || fn == L"AUDIOBUSOFF") {
        if (InputState* in = findInput()) {
            if (!val.empty()) {
                wchar_t ch = val[0];
                wchar_t u = (ch >= L'a' && ch <= L'z') ? (wchar_t)(ch - L'a' + L'A') : ch;
                if (u == L'M') { in->bus[0] = (fn == L"AUDIOBUSON"); applied = true; }
                else {
                    int bi = busIdxFromLetter(u);
                    if (bi >= 0) { in->bus[bi + 1] = (fn == L"AUDIOBUSON"); applied = true; }
                }
            }
        }
    } else if (fn == L"MASTERAUDIOON" || fn == L"MASTERAUDIOOFF") {
        state_.master.muted = (fn == L"MASTERAUDIOOFF");
        applied = true;
    } else if (fn == L"SETMASTERVOLUME") {
        double v = ClampD((double)_wtoi(val.c_str()), 0.0, 100.0);
        state_.master.uiVolume = v;
        state_.master.volumeXml = VmixXmlFromUi(v);
        applied = true;
    } else if (fn.size() >= 11 && fn.rfind(L"SETBUS", 0) == 0 && fn.substr(fn.size() - 6) == L"VOLUME") {
        int bi = busIdxFromLetter(fn[6]);
        if (bi >= 0) {
            double v = ClampD((double)_wtoi(val.c_str()), 0.0, 100.0);
            state_.buses[bi].uiVolume = v;
            state_.buses[bi].volumeXml = VmixXmlFromUi(v);
            applied = true;
        }
    } else if (fn.rfind(L"BUSX", 0) == 0) {
        int bi = val.empty() ? -1 : busIdxFromLetter(val[0]);
        if (bi >= 0) {
            if (fn.find(L"SENDTOMASTERON") != std::wstring::npos) { state_.buses[bi].sendToMaster = true; applied = true; }
            else if (fn.find(L"SENDTOMASTEROFF") != std::wstring::npos) { state_.buses[bi].sendToMaster = false; applied = true; }
            else if (fn.find(L"AUDIOON") != std::wstring::npos) { state_.buses[bi].muted = false; applied = true; }
            else if (fn.find(L"AUDIOOFF") != std::wstring::npos) { state_.buses[bi].muted = true; applied = true; }
        }
    } else if (fn == L"AUDIOAUTOOFF" || fn == L"AUDIOAUTOON" || fn == L"AUDIOAUTO") {
        applied = true; // состояния Follow в vMix нет; для демо просто принимаем
    }
    ++cmdSent_;
    if (!applied) ++cmdErrors_;
    LogDev(L"DEMO CMD: %ls -> %ls", query.c_str(), applied ? L"ok" : L"ignored");
}
