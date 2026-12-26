// VMixAudioConsole — клиент vMix: HTTP XML (WinHTTP, Basic Auth) + команды TCP 8099
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <winhttp.h>
#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cwchar>

// ---------------------------------------------------------------------------
// Утилиты
// ---------------------------------------------------------------------------

static std::wstring ToLowerW(std::wstring s) {
    for (auto& c : s) if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
    return s;
}

static bool ParseBoolW(const std::wstring& v) {
    return v == L"True" || v == L"true" || v == L"1";
}

static double ToDoubleW(const std::wstring& v) {
    if (v.empty()) return 0.0;
    return wcstod(v.c_str(), nullptr);
}

static double ClampD(double v, double lo, double hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static double UiFromXmlVolume(double xmlVolume) {
    // XML volume = амплитуда*100; UI-фейдер = (амплитуда^0.25)*100
    if (xmlVolume <= 0.0) return 0.0;
    return ClampD(pow(xmlVolume / 100.0, 0.25) * 100.0, 0.0, 100.0);
}

static std::wstring DecodeXmlEntities(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (c != L'&') { out.push_back(c); continue; }
        size_t semi = s.find(L';', i + 1);
        if (semi == std::wstring::npos || semi - i > 10) { out.push_back(c); continue; }
        std::wstring ent = s.substr(i + 1, semi - i - 1);
        std::wstring rep;
        if (ent == L"amp") rep = L"&";
        else if (ent == L"lt") rep = L"<";
        else if (ent == L"gt") rep = L">";
        else if (ent == L"quot") rep = L"\"";
        else if (ent == L"apos") rep = L"'";
        else if (!ent.empty() && ent[0] == L'#') {
            unsigned long cp = 0;
            if (ent.size() > 1 && (ent[1] == L'x' || ent[1] == L'X')) cp = wcstoul(ent.c_str() + 2, nullptr, 16);
            else cp = wcstoul(ent.c_str() + 1, nullptr, 10);
            if (cp > 0 && cp <= 0x10FFFF) {
                if (cp < 0x10000) rep.push_back((wchar_t)cp);
                else {
                    cp -= 0x10000;
                    rep.push_back((wchar_t)(0xD800 + (cp >> 10)));
                    rep.push_back((wchar_t)(0xDC00 + (cp & 0x3FF)));
                }
            }
        }
        if (rep.empty()) { out.push_back(c); }
        else { out += rep; i = semi; }
    }
    return out;
}

struct TagAttrs {
    std::vector<std::pair<std::wstring, std::wstring>> items;
    bool Has(const wchar_t* name) const {
        for (const auto& kv : items) if (kv.first == name) return true;
        return false;
    }
    std::wstring Get(const wchar_t* name, const wchar_t* def = L"") const {
        for (const auto& kv : items) if (kv.first == name) return kv.second;
        return def;
    }
};

// Разбор атрибутов внутри тега (tag начинается с '<' и заканчивается '>').
static TagAttrs ParseTagAttrs(const std::wstring& tag) {
    TagAttrs a;
    size_t i = 0;
    size_t n = tag.size();
    if (i < n && tag[i] == L'<') ++i;
    // имя тега
    while (i < n && tag[i] != L' ' && tag[i] != L'\t' && tag[i] != L'\r' && tag[i] != L'\n' && tag[i] != L'>' && tag[i] != L'/') ++i;
    while (i < n) {
        while (i < n && (tag[i] == L' ' || tag[i] == L'\t' || tag[i] == L'\r' || tag[i] == L'\n')) ++i;
        if (i >= n || tag[i] == L'>' || tag[i] == L'/') break;
        size_t ns = i;
        while (i < n && tag[i] != L'=' && tag[i] != L' ' && tag[i] != L'\t' && tag[i] != L'\r' && tag[i] != L'\n' && tag[i] != L'>') ++i;
        std::wstring name = tag.substr(ns, i - ns);
        while (i < n && (tag[i] == L' ' || tag[i] == L'\t')) ++i;
        std::wstring val;
        if (i < n && tag[i] == L'=') {
            ++i;
            while (i < n && (tag[i] == L' ' || tag[i] == L'\t')) ++i;
            if (i < n && (tag[i] == L'"' || tag[i] == L'\'')) {
                wchar_t q = tag[i++];
                size_t vs = i;
                while (i < n && tag[i] != q) ++i;
                val = tag.substr(vs, i - vs);
                if (i < n) ++i;
            }
        }
        if (!name.empty()) a.items.emplace_back(name, DecodeXmlEntities(val));
    }
    return a;
}

// Находит следующий тег, начиная с позиции pos: возвращает содержимое <...>.
static bool NextTag(const std::wstring& xml, size_t& pos, std::wstring& tag, std::wstring& name, bool& closing) {
    closing = false;
    while (true) {
        size_t lt = xml.find(L'<', pos);
        if (lt == std::wstring::npos) return false;
        size_t i = lt + 1;
        bool close = false;
        if (i < xml.size() && xml[i] == L'/') { close = true; ++i; }
        if (i < xml.size() && (xml[i] == L'!' || xml[i] == L'?')) {
            size_t gt = xml.find(L'>', i);
            if (gt == std::wstring::npos) { pos = xml.size(); return false; }
            pos = gt + 1;
            continue;
        }
        size_t ns = i;
        while (i < xml.size() && xml[i] != L' ' && xml[i] != L'\t' && xml[i] != L'\r' && xml[i] != L'\n' && xml[i] != L'>' && xml[i] != L'/') ++i;
        std::wstring nm = xml.substr(ns, i - ns);
        // ищем закрывающую '>' с учётом кавычек
        wchar_t q = 0;
        size_t j = lt + 1;
        for (; j < xml.size(); ++j) {
            wchar_t c = xml[j];
            if (q) { if (c == q) q = 0; }
            else if (c == L'"' || c == L'\'') q = c;
            else if (c == L'>') break;
        }
        if (j >= xml.size()) { pos = xml.size(); return false; }
        tag = xml.substr(lt, j - lt + 1);
        name = nm;
        closing = close;
        pos = j + 1;
        return true;
    }
}

static bool FindTagBlock(const std::wstring& xml, const wchar_t* tagName, std::wstring& inner) {
    std::wstring open = std::wstring(L"<") + tagName;
    size_t p = xml.find(open);
    while (p != std::wstring::npos) {
        wchar_t c = (p + open.size() < xml.size()) ? xml[p + open.size()] : L'\0';
        if (c == L'>' || c == L' ' || c == L'/' || c == L'\t' || c == L'\r' || c == L'\n') break;
        p = xml.find(open, p + 1);
    }
    if (p == std::wstring::npos) return false;
    size_t gt = xml.find(L'>', p);
    if (gt == std::wstring::npos) return false;
    if (gt > p && xml[gt - 1] == L'/') { inner.clear(); return true; } // самозакрывающийся
    std::wstring close = std::wstring(L"</") + tagName + L">";
    size_t e = xml.find(close, gt + 1);
    if (e == std::wstring::npos) return false;
    inner = xml.substr(gt + 1, e - gt - 1);
    return true;
}

static bool FindElementText(const std::wstring& xml, const wchar_t* tagName, std::wstring& text) {
    std::wstring inner;
    if (!FindTagBlock(xml, tagName, inner)) return false;
    text = inner;
    return true;
}

// ---------------------------------------------------------------------------
// Разбор XML vMix
// ---------------------------------------------------------------------------

bool ParseVmixXml(const std::string& utf8xml, Snapshot& out, std::wstring& err) {
    out = Snapshot();
    out.master.id = L"M";
    out.master.available = true;
    for (int i = 0; i < 7; ++i) out.buses[i].id = std::wstring(1, (wchar_t)(L'A' + i));

    std::wstring xml = Utf8ToWide(utf8xml);
    if (xml.empty()) { err = Tr(L"err.xml_empty"); return false; }
    if (xml.find(L"<vmix") == std::wstring::npos) { err = Tr(L"err.xml_novmix"); return false; }

    std::wstring ver, ed;
    if (FindElementText(xml, L"version", ver)) out.version = ver;
    if (FindElementText(xml, L"edition", ed)) out.edition = ed;

    int activeNum = -1, previewNum = -1;
    std::wstring tmp;
    if (FindElementText(xml, L"active", tmp)) activeNum = _wtoi(tmp.c_str());
    if (FindElementText(xml, L"preview", tmp)) previewNum = _wtoi(tmp.c_str());

    // --- входы ---
    size_t pos = 0;
    while (true) {
        size_t p = xml.find(L"<input", pos);
        if (p == std::wstring::npos) break;
        wchar_t after = (p + 6 < xml.size()) ? xml[p + 6] : L'\0';
        if (!(after == L' ' || after == L'\t' || after == L'\r' || after == L'\n' || after == L'>' || after == L'/')) { pos = p + 6; continue; }
        wchar_t q = 0;
        size_t j = p + 1;
        for (; j < xml.size(); ++j) {
            wchar_t c = xml[j];
            if (q) { if (c == q) q = 0; }
            else if (c == L'"' || c == L'\'') q = c;
            else if (c == L'>') break;
        }
        if (j >= xml.size()) break;
        TagAttrs a = ParseTagAttrs(xml.substr(p, j - p + 1));
        pos = j + 1;

        // В список попадают ВСЕ входы vMix (нужны для SETUP), аудио-атрибуты могут отсутствовать.
        InputState in;
        in.key = a.Get(L"key");
        in.title = a.Get(L"title");
        in.type = a.Get(L"type");
        in.number = _wtoi(a.Get(L"number").c_str());
        if (in.key.empty()) in.key = a.Get(L"number");
        in.hasAudio = a.Has(L"muted") || a.Has(L"volume") || a.Has(L"audiobusses") || a.Has(L"meterF1") || a.Has(L"meterF2");
        in.muted = ParseBoolW(a.Get(L"muted"));
        in.solo = ParseBoolW(a.Get(L"solo"));
        in.soloPFL = ParseBoolW(a.Get(L"soloPFL"));
        in.volumeXml = ToDoubleW(a.Get(L"volume"));
        in.uiVolume = UiFromXmlVolume(in.volumeXml);
        in.balance = ToDoubleW(a.Get(L"balance"));
        in.gainDb = ToDoubleW(a.Get(L"gainDb"));
        in.meterL = ClampD(ToDoubleW(a.Get(L"meterF1")), 0.0, 1.0);
        in.meterR = ClampD(ToDoubleW(a.Get(L"meterF2")), 0.0, 1.0);

        std::wstring buses = a.Get(L"audiobusses");
        size_t bs = 0;
        while (bs < buses.size()) {
            size_t e = buses.find_first_of(L",; ", bs);
            if (e == std::wstring::npos) e = buses.size();
            std::wstring t = buses.substr(bs, e - bs);
            for (auto& c : t) if (c >= L'a' && c <= L'z') c = (wchar_t)(c - L'a' + L'A');
            if (t == L"M") in.bus[0] = true;
            else if (t.size() == 1 && t[0] >= L'A' && t[0] <= L'G') in.bus[1 + (t[0] - L'A')] = true;
            bs = e + 1;
        }
        if (activeNum > 0 && in.number == activeNum) in.pgm = true;
        if (previewNum > 0 && in.number == previewNum) in.pvw = true;
        out.inputs.push_back(std::move(in));
    }

    // --- аудио (master + busA..busG) ---
    std::wstring audioInner;
    if (FindTagBlock(xml, L"audio", audioInner)) {
        size_t ap = 0;
        while (true) {
            std::wstring tag, name;
            bool closing = false;
            if (!NextTag(audioInner, ap, tag, name, closing)) break;
            if (closing) continue;
            TagAttrs a = ParseTagAttrs(tag);
            if (name == L"master") {
                out.master.volumeXml = ToDoubleW(a.Get(L"volume", L"100"));
                out.master.uiVolume = UiFromXmlVolume(out.master.volumeXml);
                out.master.muted = ParseBoolW(a.Get(L"muted"));
                out.master.meterL = ClampD(ToDoubleW(a.Get(L"meterF1")), 0.0, 1.0);
                out.master.meterR = ClampD(ToDoubleW(a.Get(L"meterF2")), 0.0, 1.0);
                out.headphonesVolume = ToDoubleW(a.Get(L"headphonesVolume"));
            } else if (name.size() == 4 && name[0] == L'b' && name[1] == L'u' && name[2] == L's' && name[3] >= L'A' && name[3] <= L'G') {
                int idx = name[3] - L'A';
                BusState& b = out.buses[idx];
                b.available = true;
                b.volumeXml = ToDoubleW(a.Get(L"volume", L"100"));
                b.uiVolume = UiFromXmlVolume(b.volumeXml);
                b.muted = ParseBoolW(a.Get(L"muted"));
                b.solo = ParseBoolW(a.Get(L"solo"));
                b.sendToMaster = ParseBoolW(a.Get(L"sendToMaster"));
                b.meterL = ClampD(ToDoubleW(a.Get(L"meterF1")), 0.0, 1.0);
                b.meterR = ClampD(ToDoubleW(a.Get(L"meterF2")), 0.0, 1.0);
            }
        }
    }
    err.clear();
    return true;
}

// ---------------------------------------------------------------------------
// VmixClient
// ---------------------------------------------------------------------------

static std::string Base64Encode(const std::string& in) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i < in.size()) {
        unsigned a = (unsigned char)in[i++];
        bool haveB = i < in.size();
        unsigned b = haveB ? (unsigned char)in[i++] : 0;
        bool haveC = i < in.size();
        unsigned c = haveC ? (unsigned char)in[i++] : 0;
        unsigned triple = (a << 16) | (b << 8) | c;
        out.push_back(tbl[(triple >> 18) & 63]);
        out.push_back(tbl[(triple >> 12) & 63]);
        out.push_back(haveB ? tbl[(triple >> 6) & 63] : '=');
        out.push_back(haveC ? tbl[triple & 63] : '=');
    }
    return out;
}

static SOCKET ConnectTcp(const std::wstring& host, int port) {
    std::string h = WideToUtf8(host);
    addrinfo hints = {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* res = nullptr;
    char portStr[16];
    snprintf(portStr, sizeof(portStr), "%d", port);
    if (getaddrinfo(h.c_str(), portStr, &hints, &res) != 0 || !res) return INVALID_SOCKET;
    SOCKET s = INVALID_SOCKET;
    for (addrinfo* ai = res; ai; ai = ai->ai_next) {
        SOCKET t = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (t == INVALID_SOCKET) continue;
        // неблокирующий connect с таймаутом 700 мс, чтобы Stop() не зависал на недоступном хосте
        u_long nb = 1;
        ioctlsocket(t, FIONBIO, &nb);
        int cr = connect(t, ai->ai_addr, (int)ai->ai_addrlen);
        bool ok = (cr == 0);
        if (!ok && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(t, &wfds);
            timeval tv = { 0, 700000 };
            int sel = select(0, nullptr, &wfds, nullptr, &tv);
            if (sel > 0) {
                int soerr = 0, slen = sizeof(soerr);
                if (getsockopt(t, SOL_SOCKET, SO_ERROR, (char*)&soerr, &slen) == 0 && soerr == 0) ok = true;
            }
        }
        if (ok) {
            nb = 0;
            ioctlsocket(t, FIONBIO, &nb);
            DWORD timeout = 1200;
            setsockopt(t, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout));
            setsockopt(t, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeout, sizeof(timeout));
            s = t;
            break;
        }
        closesocket(t);
    }
    freeaddrinfo(res);
    return s;
}

static std::wstring BusMask(const InputState& in) {
    std::wstring s;
    for (int b = 0; b < 8; ++b) if (in.bus[b]) s.push_back((wchar_t)(L"MABCDEFG"[b]));
    return s.empty() ? L"-" : s;
}

static void LogDevSnapshot(const Snapshot& s) {
    if (!g_cfg.dev) return;
    LogDev(L"STATE vMix %ls %ls seq=%llu inputs=%zu master[volXml=%.2f ui=%.1f muted=%d meters=%.4f/%.4f hp=%.2f]",
           s.version.c_str(), s.edition.c_str(), s.seq, s.inputs.size(),
           s.master.volumeXml, s.master.uiVolume, s.master.muted ? 1 : 0, s.master.meterL, s.master.meterR, s.headphonesVolume);
    for (int i = 0; i < 7; ++i) {
        const BusState& b = s.buses[i];
        if (!b.available) continue;
        LogDev(L"BUS %c volXml=%.2f ui=%.1f muted=%d solo=%d sendToMaster=%d meters=%.4f/%.4f",
               (wchar_t)(L'A' + i), b.volumeXml, b.uiVolume, b.muted ? 1 : 0, b.solo ? 1 : 0, b.sendToMaster ? 1 : 0, b.meterL, b.meterR);
    }
    for (const auto& in : s.inputs) {
        LogDev(L"IN #%02d '%ls' [%ls] key=%ls hasAudio=%d muted=%d solo=%d pfl=%d volXml=%.3f ui=%.1f bal=%.3f gain=%.2f buses=%ls pgm=%d pvw=%d meters=%.4f/%.4f",
               in.number, in.title.c_str(), in.type.c_str(), in.key.c_str(), in.hasAudio ? 1 : 0, in.muted ? 1 : 0, in.solo ? 1 : 0, in.soloPFL ? 1 : 0,
               in.volumeXml, in.uiVolume, in.balance, in.gainDb, BusMask(in).c_str(), in.pgm ? 1 : 0, in.pvw ? 1 : 0, in.meterL, in.meterR);
    }
}

static void SleepInterruptible(std::atomic<bool>& running, int ms) {
    while (running && ms > 0) {
        int chunk = ms < 20 ? ms : 20;
        Sleep((DWORD)chunk);
        ms -= chunk;
    }
}
VmixClient::VmixClient() {
    state_.master.id = L"M";
    state_.master.available = true;
    for (int i = 0; i < 7; ++i) state_.buses[i].id = std::wstring(1, (wchar_t)(L'A' + i));
}

VmixClient::~VmixClient() {
    Stop();
}

void VmixClient::Start() {
    if (running_) return;
    running_ = true;
    pollThread_ = std::thread(&VmixClient::PollLoop, this);
    cmdThread_ = std::thread(&VmixClient::CmdLoop, this);
}

void VmixClient::Stop() {
    if (!running_.exchange(false)) return;
    qCv_.notify_all();
    if (pollThread_.joinable()) pollThread_.join();
    if (cmdThread_.joinable()) cmdThread_.join();
}

Snapshot VmixClient::GetSnapshot() {
    std::lock_guard<std::mutex> lock(stateMtx_);
    return state_;
}

void VmixClient::Command(const std::wstring& query) {
    {
        std::lock_guard<std::mutex> lock(qMtx_);
        queue_.push_back(query);
    }
    qCv_.notify_one();
}

void VmixClient::Fail(const std::wstring& error, bool keepData) {
    std::lock_guard<std::mutex> lock(stateMtx_);
    if (!keepData) state_ = Snapshot();
    state_.connected = false;
    state_.error = error;
}

void VmixClient::PollLoop() {
    std::wstring authHeader;
    if (!g_cfg.password.empty()) {
        std::string creds = WideToUtf8(g_cfg.login + L":" + g_cfg.password);
        authHeader = L"Authorization: Basic " + Utf8ToWide(Base64Encode(creds));
    }

    HINTERNET session = WinHttpOpen(L"VMixAudioConsole/0.1", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        Fail(Tr(L"err.http_init"), true);
        return;
    }
    WinHttpSetTimeouts(session, 1000, 1000, 2000, 2000);
    HINTERNET connect = nullptr;
    int backoffMs = 500;
    bool wasConnected = false;
    Log(L"Старт опроса vMix: %ls:%d (HTTP), %d (TCP), poll=%d мс", g_cfg.host.c_str(), g_cfg.httpPort, g_cfg.tcpPort, g_cfg.pollMs);

    while (running_) {
        ULONGLONG cycleStart = GetTickCount64();
        bool ok = false;
        std::string body;
        std::wstring err;

        if (!connect) {
            connect = WinHttpConnect(session, g_cfg.host.c_str(), (INTERNET_PORT)g_cfg.httpPort, 0);
            if (!connect) err = TrFmt(L"err.connect", g_cfg.host.c_str(), g_cfg.httpPort);
        }
        if (connect) {
            HINTERNET req = WinHttpOpenRequest(connect, L"GET", L"/api", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
            if (!req) {
                err = Tr(L"err.http_req");
            } else {
                if (!authHeader.empty()) {
                    WinHttpAddRequestHeaders(req, authHeader.c_str(), (ULONG)-1L, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
                }
                BOOL sent = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
                if (sent) sent = WinHttpReceiveResponse(req, nullptr);
                if (!sent) {
                    DWORD e = GetLastError();
                    err = TrFmt(L"err.http_noresp", (unsigned long long)e);
                } else {
                    DWORD status = 0, slen = sizeof(status);
                    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen, WINHTTP_NO_HEADER_INDEX);
                    if (status == 200) {
                        ok = true;
                        while (true) {
                            DWORD avail = 0;
                            if (!WinHttpQueryDataAvailable(req, &avail)) { ok = false; err = Tr(L"err.http_read"); break; }
                            if (avail == 0) break;
                            std::string chunk(avail, '\0');
                            DWORD got = 0;
                            if (!WinHttpReadData(req, chunk.data(), avail, &got) || got == 0) { ok = false; err = Tr(L"err.xml_read"); break; }
                            body.append(chunk.data(), got);
                        }
                    } else if (status == 401 || status == 403) {
                        err = TrFmt(L"err.http_auth", (int)status);
                    } else {
                        err = TrFmt(L"err.http_status", (int)status);
                    }
                }
                WinHttpCloseHandle(req);
            }
        }

        if (ok) {
            Snapshot tmp;
            std::wstring perr;
            if (ParseVmixXml(body, tmp, perr)) {
                if (g_cfg.dev) {
                    ULONGLONG now = GetTickCount64();
                    static ULONGLONG lastDump = 0;
                    if (now - lastDump >= 1000) {
                        lastDump = now;
                        LogDevSnapshot(tmp);
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(stateMtx_);
                    tmp.connected = true;
                    tmp.seq = state_.seq + 1;
                    tmp.lastXmlBytes = body.size();
                    tmp.error.clear();
                    state_ = std::move(tmp);
                }
                backoffMs = 500;
                if (!wasConnected) {
                    wasConnected = true;
                    Snapshot s = GetSnapshot();
                    size_t audioCount = 0;
                    for (const auto& in : s.inputs) if (in.hasAudio) ++audioCount;
                    Log(L"Подключено к vMix %ls (%ls), входов: %zu (с аудио: %zu), XML %zu байт",
                        s.version.c_str(), s.edition.c_str(), s.inputs.size(), audioCount, body.size());
                }
                LogDev(L"XML ok: %zu байт", body.size());
            } else {
                ok = false;
                err = L"XML: " + perr;
                std::string head = body.substr(0, std::min<size_t>(body.size(), 240));
                LogDev(L"XML parse error: %ls (bytes=%zu, head=%ls)", perr.c_str(), body.size(), Utf8ToWide(head).c_str());
            }
        }

        if (!ok) {
            if (connect) { WinHttpCloseHandle(connect); connect = nullptr; }
            std::wstring e = err.empty() ? Tr(L"err.no_data") : err;
            if (wasConnected || state_.error != e) Log(L"Нет связи с vMix: %ls", e.c_str());
            LogDev(L"Poll fail: %ls (host=%ls http=%d)", e.c_str(), g_cfg.host.c_str(), g_cfg.httpPort);
            wasConnected = false;
            Fail(e, true);
            SleepInterruptible(running_, backoffMs);
            backoffMs = (backoffMs < 3000) ? backoffMs * 2 : 3000;
            continue;
        }

        ULONGLONG elapsed = GetTickCount64() - cycleStart;
        if (elapsed < (ULONGLONG)g_cfg.pollMs) SleepInterruptible(running_, (int)(g_cfg.pollMs - elapsed));
        else SleepInterruptible(running_, 1);
    }

    if (connect) WinHttpCloseHandle(connect);
    if (session) WinHttpCloseHandle(session);
}

void VmixClient::CmdLoop() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        Log(L"WSAStartup: ошибка");
        return;
    }
    SOCKET s = INVALID_SOCKET;
    while (running_) {
        std::wstring query;
        {
            std::unique_lock<std::mutex> lk(qMtx_);
            qCv_.wait_for(lk, std::chrono::milliseconds(200), [&] { return !queue_.empty() || !running_; });
            if (!running_) break;
            if (queue_.empty()) continue;
            query = std::move(queue_.front());
            queue_.pop_front();
        }
        if (s == INVALID_SOCKET) s = ConnectTcp(g_cfg.host, g_cfg.tcpPort);
        if (!running_) break;
        if (s == INVALID_SOCKET) {
            LogDev(L"TCP: нет соединения с %ls:%d", g_cfg.host.c_str(), g_cfg.tcpPort);
            SleepInterruptible(running_, 250);
            continue;
        }
        std::string line = WideToUtf8(L"FUNCTION " + query + L"\r\n");
        int sent = send(s, line.data(), (int)line.size(), 0);
        if (sent != (int)line.size()) {
            closesocket(s); s = INVALID_SOCKET;
            LogDev(L"TCP: ошибка отправки команды");
            continue;
        }
        // vMix TCP API при подключении шлёт "VERSION OK ...", а также может присылать
        // события (TALLY/ACTS). Ответом на нашу команду считаем строку "FUNCTION ...".
        std::string lineBuf, resp;
        bool got = false;
        for (int guard = 0; guard < 16000; ++guard) {
            char c = 0;
            int r = recv(s, &c, 1, 0);
            if (r <= 0) break;
            if (c == '\n') {
                if (!lineBuf.empty() && lineBuf.back() == '\r') lineBuf.pop_back();
                if (lineBuf.rfind("FUNCTION ", 0) == 0) { resp = lineBuf; got = true; break; }
                if (!lineBuf.empty()) LogDev(L"TCP инфо: %ls", Utf8ToWide(lineBuf).c_str());
                lineBuf.clear();
            } else {
                lineBuf.push_back(c);
            }
        }
        if (!got) {
            cmdErrors_++;
            closesocket(s); s = INVALID_SOCKET;
            LogDev(L"TCP: нет ответа FUNCTION на команду");
            continue;
        }
        std::wstring wresp = Utf8ToWide(resp);
        cmdSent_++;
        if (wresp.rfind(L"FUNCTION ER", 0) == 0 || wresp.find(L" ER ") != std::wstring::npos) {
            cmdErrors_++;
            Log(L"vMix отклонил команду: %ls -> %ls", query.c_str(), wresp.c_str());
        } else {
            LogDev(L"CMD %ls -> %ls", query.c_str(), wresp.c_str());
        }
    }
    if (s != INVALID_SOCKET) closesocket(s);
    WSACleanup();
}

unsigned long long VmixClient::CmdSent() const { return cmdSent_.load(); }
unsigned long long VmixClient::CmdErrors() const { return cmdErrors_.load(); }
