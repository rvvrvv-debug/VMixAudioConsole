// VMixAudioConsole — Phase 1: Win32 + Direct2D интерфейс, прямой опрос vMix.
// Реализовано: Link-статус, закладки MAIN/A..G, вертикальные линейки входов,
// мастер-линейки (включая шины с sendToMaster в MAIN), Mute/Solo/шины,
// фейдеры с pre/post-метрами. Setup, тексты/подписи, Gain/Balance, Toggle,
// сохранение видимости и редактор Link — следующими этапами.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include <algorithm>
#include <unordered_map>
#include <cstdint>

#include "app.h"

#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((HANDLE)-4)
#endif

// ---------------------------------------------------------------------------
// Глобальные ресурсы
// ---------------------------------------------------------------------------
static ID2D1Factory* g_d2d = nullptr;
static IDWriteFactory* g_dw = nullptr;
static ID2D1HwndRenderTarget* g_rt = nullptr;
static ID2D1SolidColorBrush* g_brush = nullptr;
// Кэши градиентных кистей по паре цветов (кисти переиспользуются между кадрами)
static std::unordered_map<uint64_t, ID2D1LinearGradientBrush*> g_linCache;
static std::unordered_map<uint64_t, ID2D1RadialGradientBrush*> g_radCache;
static IDWriteTextFormat* g_fTiny = nullptr;
static IDWriteTextFormat* g_fTinyB = nullptr;
static IDWriteTextFormat* g_fSmall = nullptr;
static IDWriteTextFormat* g_fSmallB = nullptr;
static IDWriteTextFormat* g_fMed = nullptr;
static IDWriteTextFormat* g_fName = nullptr;
static IDWriteTextFormat* g_fBig = nullptr;
static IDWriteTextFormat* g_fHead = nullptr;
static IDWriteTextFormat* g_fTile = nullptr;
static IDWriteTextFormat* g_fEdit = nullptr;
static IDWriteTextFormat* g_fHdr = nullptr; // шапка линейки: #NN · TYPE (8.6 pt)

static VmixClient* g_client = nullptr;
static HWND g_hwnd = nullptr;
static int g_activeTab = -1;            // -1 MAIN, 0..6 = A..G, 7 = SETUP
static float g_scrollX = 0.0f;
static bool g_tracking = false;
static float g_uiScale = 1.0f; // DPI / 96: координаты и шрифты в DIP, ввод мыши переводим из физ. пикселей
static bool g_themeLight = false; // светлая тема: Col() перекрашивает палитру

static const wchar_t* kWndClass = APP_WND_CLASS;
static const wchar_t* kAppTitle = L"VMixAudioConsole";

// Палитра шин: M, A..G
static const unsigned BUS_COLORS[8] = {
    0xcbd5e1, 0xf59e0b, 0xeab308, 0x84cc16, 0x14b8a6, 0x38bdf8, 0x818cf8, 0xc084fc
};
static const wchar_t* BUS_LETTERS = L"MABCDEFG";
static std::wstring DefaultBusLabel(int b) {
    switch (b) {
    case 0: return L"Master";
    case 1: return Tr(L"bus.label.a");
    case 2: return Tr(L"bus.label.b");
    case 3: return Tr(L"bus.label.c");
    case 4: return Tr(L"bus.label.d");
    default: return L"";
    }
}

template <class T> static void SafeRelease(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}

static void RgbToHsl(unsigned rgb, double& h, double& s, double& l) {
    double r = ((rgb >> 16) & 255) / 255.0, g = ((rgb >> 8) & 255) / 255.0, b = (rgb & 255) / 255.0;
    double mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
    h = 0.0; s = 0.0; l = (mx + mn) * 0.5;
    double d = mx - mn;
    if (d > 1e-9) {
        s = (l > 0.5) ? d / (2.0 - mx - mn) : d / (mx + mn);
        if (mx == r) h = (g - b) / d + (g < b ? 6.0 : 0.0);
        else if (mx == g) h = (b - r) / d + 2.0;
        else h = (r - g) / d + 4.0;
        h /= 6.0;
    }
}
static double Hue2Rgb(double p, double q, double t) {
    if (t < 0.0) t += 1.0;
    if (t > 1.0) t -= 1.0;
    if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
    if (t < 0.5) return q;
    if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
    return p;
}
static unsigned HslToRgb(double h, double s, double l) {
    h -= floor(h);
    s = std::max(0.0, std::min(1.0, s));
    l = std::max(0.0, std::min(1.0, l));
    double r, g, b;
    if (s < 1e-9) { r = g = b = l; }
    else {
        double q = (l < 0.5) ? l * (1.0 + s) : l + s - l * s;
        double p = 2.0 * l - q;
        r = Hue2Rgb(p, q, h + 1.0 / 3.0);
        g = Hue2Rgb(p, q, h);
        b = Hue2Rgb(p, q, h - 1.0 / 3.0);
    }
    auto ch = [](double v) -> unsigned { int i = (int)(v * 255.0 + 0.5); return (unsigned)std::max(0, std::min(255, i)); };
    return (ch(r) << 16) | (ch(g) << 8) | ch(b);
}

// Светлая тема: перекрашиваем палитру тёмной темы в светлую (сохраняя семантику).
static unsigned MapColForTheme(unsigned rgb) {
    if (!g_themeLight) return rgb;
    if (rgb == 0x000000 || rgb == 0xffffff) return rgb;
    switch (rgb) {
    case 0x05090e: case 0x05090d: return 0x1b2634; // затемнение фона модального окна
    // цвета шин и акценты — чуть темнее для контраста на светлом
    case 0xcbd5e1: return 0x64748b;
    case 0xf59e0b: return 0xd97706;
    case 0xeab308: return 0xca8a04;
    case 0x84cc16: return 0x65a30d;
    case 0x14b8a6: return 0x0d9488;
    case 0x38bdf8: return 0x0284c7;
    case 0x818cf8: return 0x4f46e5;
    case 0xc084fc: return 0x9333ea;
    case 0x2dd4bf: return 0x0d9488;
    case 0x8ee7da: case 0x9ff0e4: return 0x0f766e;
    case 0x34d399: return 0x059669;
    case 0x22c55e: return 0x16a34a;
    case 0x60a5fa: return 0x2563eb;
    case 0x7fe0aa: return 0x15803d;
    case 0xe5484d: case 0xff2b2b: case 0xff3b3b: return 0xdc2626;
    // металлические ползунки остаются светлыми
    case 0xf6fafe: case 0xf4f9ff: return 0xffffff;
    case 0xaab9ca: case 0xa1aebc: return 0xcbd5e1;
    case 0xa4bfdf: return 0xb6cbe6;
    case 0x66727f: return 0x94a3b8;
    // детали ручек/шкал
    case 0x3a4d63: return 0x94a3b8;
    case 0x253547: return 0xcbd5e1;
    case 0x16212d: return 0x94a3b8;
    case 0x3a1518: return 0xfecaca;
    default: break;
    }
    double h, s, l;
    RgbToHsl(rgb, h, s, l);
    if (s < 0.45) {
        if (l < 0.28) {            // тёмные нейтральные поверхности -> светлые (порядок сохраняем)
            l = 0.82 + (l / 0.28) * 0.17;
            s *= 0.50;
        } else if (l > 0.55) {     // светлый текст -> тёмный (ярче был — темнее станет)
            l = 0.08 + (1.0 - l) * 0.60;
            s *= 0.65;
        } else {                   // средние серые (отключённый текст и пр.)
            l = 0.30 + (l - 0.28) * 0.8;
            s *= 0.55;
        }
    } else {
        if (l < 0.35) {            // тёмные цветные заливки -> светлая пастель
            l = 0.80 + (l / 0.35) * 0.17;
            s *= 0.60;
        } else if (l > 0.75) {     // светлый цветной текст -> тёмный насыщенный
            l = 0.20 + (1.0 - l) * 0.50;
            s *= 0.85;
        } else {
            s = std::min(1.0, s * 1.05);
        }
    }
    return HslToRgb(h, s, l);
}

static D2D1_COLOR_F Col(unsigned rgb, float a = 1.0f) {
    return D2D1::ColorF(MapColForTheme(rgb), a);
}

// ---------------------------------------------------------------------------
// Примитивы рисования
// ---------------------------------------------------------------------------
static void FillRRect(const D2D1_RECT_F& r, float rad, const D2D1_COLOR_F& c) {
    g_brush->SetColor(c);
    g_rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g_brush);
}
static void StrokeRRect(const D2D1_RECT_F& r, float rad, const D2D1_COLOR_F& c, float w = 1.0f) {
    g_brush->SetColor(c);
    g_rt->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g_brush, w);
}
static void FillRect(const D2D1_RECT_F& r, const D2D1_COLOR_F& c) {
    g_brush->SetColor(c);
    g_rt->FillRectangle(r, g_brush);
}
static void StrokeRect(const D2D1_RECT_F& r, const D2D1_COLOR_F& c, float w = 1.0f) {
    g_brush->SetColor(c);
    g_rt->DrawRectangle(r, g_brush, w);
}
static void FillCircle(float cx, float cy, float rad, const D2D1_COLOR_F& c) {
    g_brush->SetColor(c);
    g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), g_brush);
}
static void StrokeCircle(float cx, float cy, float rad, const D2D1_COLOR_F& c, float w = 1.0f) {
    g_brush->SetColor(c);
    g_rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), g_brush, w);
}
static void Line(float x1, float y1, float x2, float y2, const D2D1_COLOR_F& c, float w = 1.0f) {
    g_brush->SetColor(c);
    g_rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), g_brush, w);
}
static void Text(const std::wstring& s, const D2D1_RECT_F& r, IDWriteTextFormat* fmt, const D2D1_COLOR_F& c) {
    if (s.empty()) return;
    g_brush->SetColor(c);
    g_rt->DrawText(s.c_str(), (UINT32)s.size(), fmt, r, g_brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

static float MeasureTextW(const std::wstring& s, IDWriteTextFormat* fmt) {
    if (s.empty() || !g_dw) return 0.0f;
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(g_dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), fmt, 2000.0f, 100.0f, &layout)) || !layout) return 0.0f;
    DWRITE_TEXT_METRICS m = {};
    layout->GetMetrics(&m);
    layout->Release();
    return m.widthIncludingTrailingWhitespace;
}

// ---------------------------------------------------------------------------
// Градиенты и рельеф (объём кнопок, энкодеров, фейдеров)
// ---------------------------------------------------------------------------
static uint32_t PackColor(const D2D1_COLOR_F& c) {
    auto ch = [](float v) -> uint32_t { int i = (int)(v * 255.0f + 0.5f); return (uint32_t)std::max(0, std::min(255, i)); };
    return (ch(c.a) << 24) | (ch(c.r) << 16) | (ch(c.g) << 8) | ch(c.b);
}

static ID2D1LinearGradientBrush* GetLinBrush(const D2D1_COLOR_F& top, const D2D1_COLOR_F& bottom) {
    uint64_t key = ((uint64_t)PackColor(top) << 32) | PackColor(bottom);
    auto it = g_linCache.find(key);
    if (it != g_linCache.end()) return it->second;
    D2D1_GRADIENT_STOP stops[2] = { { 0.0f, top }, { 1.0f, bottom } };
    ID2D1GradientStopCollection* sc = nullptr;
    if (FAILED(g_rt->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &sc)) || !sc) return nullptr;
    D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props = D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 1));
    ID2D1LinearGradientBrush* br = nullptr;
    HRESULT hr = g_rt->CreateLinearGradientBrush(&props, nullptr, sc, &br);
    sc->Release();
    if (FAILED(hr) || !br) return nullptr;
    g_linCache[key] = br;
    return br;
}

static ID2D1RadialGradientBrush* GetRadBrush(const D2D1_COLOR_F& inner, const D2D1_COLOR_F& outer) {
    uint64_t key = ((uint64_t)PackColor(inner) << 32) | PackColor(outer);
    auto it = g_radCache.find(key);
    if (it != g_radCache.end()) return it->second;
    D2D1_GRADIENT_STOP stops[2] = { { 0.0f, inner }, { 1.0f, outer } };
    ID2D1GradientStopCollection* sc = nullptr;
    if (FAILED(g_rt->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &sc)) || !sc) return nullptr;
    D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES props = D2D1::RadialGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 0), 1, 1);
    ID2D1RadialGradientBrush* br = nullptr;
    HRESULT hr = g_rt->CreateRadialGradientBrush(&props, nullptr, sc, &br);
    sc->Release();
    if (FAILED(hr) || !br) return nullptr;
    g_radCache[key] = br;
    return br;
}

static void FillRRectVGrad(const D2D1_RECT_F& r, float rad, const D2D1_COLOR_F& top, const D2D1_COLOR_F& bottom) {
    ID2D1LinearGradientBrush* br = GetLinBrush(top, bottom);
    if (!br) { FillRRect(r, rad, top); return; }
    br->SetStartPoint(D2D1::Point2F(0.0f, r.top));
    br->SetEndPoint(D2D1::Point2F(0.0f, r.bottom));
    g_rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), br);
}

static void FillRectVGrad(const D2D1_RECT_F& r, const D2D1_COLOR_F& top, const D2D1_COLOR_F& bottom) {
    ID2D1LinearGradientBrush* br = GetLinBrush(top, bottom);
    if (!br) { FillRect(r, top); return; }
    br->SetStartPoint(D2D1::Point2F(0.0f, r.top));
    br->SetEndPoint(D2D1::Point2F(0.0f, r.bottom));
    g_rt->FillRectangle(r, br);
}

static void FillCircleRadial(float cx, float cy, float rad, const D2D1_COLOR_F& inner, const D2D1_COLOR_F& outer) {
    ID2D1RadialGradientBrush* br = GetRadBrush(inner, outer);
    if (!br) { FillCircle(cx, cy, rad, outer); return; }
    br->SetCenter(D2D1::Point2F(cx, cy));
    br->SetGradientOriginOffset(D2D1::Point2F(-rad * 0.30f, -rad * 0.34f));
    br->SetRadiusX(rad * 1.5f);
    br->SetRadiusY(rad * 1.5f);
    g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), br);
}

// Приподнятая кнопка/панель: мягкая тень, вертикальный градиент, верхний блик и нижняя тень-фаска.
static void RaisedFace(const D2D1_RECT_F& r, float rad, const D2D1_COLOR_F& top, const D2D1_COLOR_F& bottom,
                       const D2D1_COLOR_F& border, float borderW = 1.0f, bool shadow = true) {
    if (shadow) FillRRect(D2D1::RectF(r.left, r.top + 1.3f, r.right, r.bottom + 1.3f), rad, Col(0x000000, 0.24f));
    FillRRectVGrad(r, rad, top, bottom);
    StrokeRRect(r, rad, border, borderW);
    float inset = std::min(rad + 1.5f, (r.right - r.left) * 0.25f);
    if (r.right - r.left > 14.0f) {
        Line(r.left + inset, r.top + 1.15f, r.right - inset, r.top + 1.15f, Col(0xffffff, 0.10f), 1.0f);
        Line(r.left + inset, r.bottom - 1.15f, r.right - inset, r.bottom - 1.15f, Col(0x000000, 0.30f), 1.0f);
    }
}

// Вдавленное поле (имя, подпись шины, поле ввода): тёмный градиент и внутренняя тень.
static void InsetField(const D2D1_RECT_F& r, float rad, const D2D1_COLOR_F& border, float borderW = 1.0f) {
    FillRRectVGrad(r, rad, Col(0x070c12), Col(0x101925));
    float inset = std::min(rad + 1.0f, (r.right - r.left) * 0.25f);
    if (r.right - r.left > 12.0f) {
        Line(r.left + inset, r.top + 1.05f, r.right - inset, r.top + 1.05f, Col(0x000000, 0.55f), 1.0f);
        Line(r.left + inset, r.bottom - 1.05f, r.right - inset, r.bottom - 1.05f, Col(0xffffff, 0.045f), 1.0f);
    }
    StrokeRRect(r, rad, border, borderW);
}
static std::wstring UpperAscii(std::wstring s) {
    for (auto& c : s) if (c >= L'a' && c <= L'z') c = (wchar_t)(c - L'a' + L'A');
    return s;
}

static std::wstring FmtDb(double uiVolume) {
    if (uiVolume <= 0.05) return L"−∞ dB";
    double db = 80.0 * log10(uiVolume / 100.0);
    wchar_t buf[32];
    swprintf(buf, 32, L"%.1f dB", db);
    std::wstring s = buf;
    for (auto& c : s) if (c == L'-') c = L'−';
    return s;
}

static std::wstring Fmt1(double v) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%.1f", v);
    return buf;
}

// ---------------------------------------------------------------------------
// Hit-регионы и перетаскивание
// ---------------------------------------------------------------------------
enum HitType {
    HIT_NONE = 0,
    HIT_TAB,
    HIT_MUTE,
    HIT_SOLO,
    HIT_BUS,
    HIT_FADER,
    HIT_M_MUTE,
    HIT_M_SEND,
    HIT_M_FADER,
    HIT_DEV,
    HIT_SITE,
    HIT_SCROLLBAR,
    HIT_SETUP_TOGGLE,
    HIT_NAME_EDIT,
    HIT_BUS_LABEL,
    HIT_GAIN,
    HIT_BALANCE,
    HIT_SETUP_MONO,
    HIT_SETUP_THEME,
    HIT_SETUP_LANG,
    HIT_LINK_OPEN
};

struct Hit {
    HitType type = HIT_NONE;
    D2D1_RECT_F rect = {};
    D2D1_RECT_F track = {};
    int index = 0;        // для HIT_TAB: id закладки; для *_M_*: masterIdx (-1 = M, 0..6 = A..G)
    int param = 0;        // для HIT_BUS: индекс шины 0..7
    std::wstring key;     // ключ входа для входных hit-регионов
};

static std::vector<Hit> g_hits;

static void AddHit(HitType type, const D2D1_RECT_F& r, int index, int param = 0, const std::wstring& key = L"", const D2D1_RECT_F& track = {}) {
    Hit h;
    h.type = type; h.rect = r; h.index = index; h.param = param; h.key = key; h.track = track;
    g_hits.push_back(std::move(h));
}

struct DragState {
    bool active = false;
    bool master = false;
    std::wstring key;
    int masterIdx = -1;
    D2D1_RECT_F track = {};
    double value = 0.0;
    ULONGLONG lastSend = 0;
};
static DragState g_drag;

struct WheelOverride {
    bool active = false;
    bool master = false;
    std::wstring key;
    int masterIdx = -1;
    double value = 0.0;
    ULONGLONG until = 0;
};
static WheelOverride g_wheel;

static float g_mouseX = -1.0f, g_mouseY = -1.0f;
static bool g_mouseInside = false;
static bool g_mouseTrack = false;
static bool g_hoverValid = false;
static Hit g_hoverHit;
static bool g_scrollDrag = false;
static D2D1_RECT_F g_scrollTrack = {};
static float g_scrollThumbW = 0.0f;
static float g_scrollMax = 0.0f;

static Hit HitAt(float mx, float my) {
    for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it) {
        if (mx >= it->rect.left && mx <= it->rect.right && my >= it->rect.top && my <= it->rect.bottom) return *it;
    }
    return Hit();
}
static AppState g_state;
static std::set<std::wstring> g_enforcedHidden;
static float g_setupScrollY = 0.0f;
enum EditKind { EDIT_NONE = 0, EDIT_INPUT_NAME, EDIT_BUS_LABEL };
struct EditState {
    bool active = false;
    int kind = EDIT_NONE;
    std::wstring key;
    int busIndex = -1;
    std::wstring text;
    D2D1_RECT_F rect = {};
};
static EditState g_edit;
struct EncDragState {
    bool active = false;
    int kind = 0;            // 0 = gain, 1 = balance
    std::wstring key;
    double startVal = 0.0;
    float startY = 0.0f;
    double value = 0.0;
    ULONGLONG lastSend = 0;
};
static EncDragState g_encDrag;

struct EncOverride {
    bool active = false;
    int kind = 0;
    std::wstring key;
    double value = 0.0;
    ULONGLONG until = 0;
};
static EncOverride g_encOvr;

static HitType g_lastEncClickType = HIT_NONE;
static std::wstring g_lastEncClickKey;
static ULONGLONG g_lastEncClickTime = 0;
static std::map<std::wstring, ULONGLONG> g_clipUntil; // удержание индикации клипа (мс)
struct LinkForm {
    bool open = false;
    int focus = 0;          // 0 host, 1 http, 2 tcp, 3 login, 4 password
    bool showPass = false;
    std::wstring host, http, tcp, login, pass;
    std::wstring error;
    D2D1_RECT_F fieldR[5] = {};
    D2D1_RECT_F showPassR = {};
    D2D1_RECT_F saveR = {};
    D2D1_RECT_F cancelR = {};
    D2D1_RECT_F panelR = {};
};
static LinkForm g_linkForm;

// ---------------------------------------------------------------------------
// Создание ресурсов
// ---------------------------------------------------------------------------
static IDWriteTextFormat* MakeFormat(float size, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align, bool wrap = false) {
    IDWriteTextFormat* f = nullptr;
    HRESULT hr = g_dw->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, size, L"ru-RU", &f);
    if (FAILED(hr) || !f) return nullptr;
    f->SetTextAlignment(align);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    return f;
}

static bool CreateResources() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2d)) || !g_d2d) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&g_dw))) || !g_dw) return false;
    g_fTiny = MakeFormat(7.6f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    g_fTinyB = MakeFormat(7.6f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    g_fSmall = MakeFormat(8.6f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    g_fSmallB = MakeFormat(8.6f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    g_fMed = MakeFormat(10.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    g_fName = MakeFormat(9.6f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, true);
    g_fBig = MakeFormat(14.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    g_fHead = MakeFormat(12.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    g_fTile = MakeFormat(9.4f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    g_fEdit = MakeFormat(10.2f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    g_fHdr = MakeFormat(8.6f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    return g_fTiny && g_fTinyB && g_fSmall && g_fSmallB && g_fMed && g_fName && g_fBig && g_fHead && g_fTile && g_fEdit && g_fHdr;
}

static bool EnsureRenderTarget() {
    if (g_rt) return true;
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    D2D1_SIZE_U size = D2D1::SizeU((UINT32)(rc.right - rc.left), (UINT32)(rc.bottom - rc.top));
    if (size.width == 0 || size.height == 0) return false;
    D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties();
    rtp.dpiX = 96.0f * g_uiScale; rtp.dpiY = 96.0f * g_uiScale;
    D2D1_HWND_RENDER_TARGET_PROPERTIES htp = D2D1::HwndRenderTargetProperties(g_hwnd, size, D2D1_PRESENT_OPTIONS_NONE);
    if (FAILED(g_d2d->CreateHwndRenderTarget(rtp, htp, &g_rt)) || !g_rt) return false;
    HRESULT hr = g_rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &g_brush);
    return SUCCEEDED(hr) && g_brush;
}

static void ClearGradientCaches() {
    for (auto& kv : g_linCache) SafeRelease(kv.second);
    for (auto& kv : g_radCache) SafeRelease(kv.second);
    g_linCache.clear();
    g_radCache.clear();
}
static void DiscardRenderTarget() {
    ClearGradientCaches();
    SafeRelease(g_brush);
    SafeRelease(g_rt);
}

// ---------------------------------------------------------------------------
// Отрисовка
// ---------------------------------------------------------------------------
static bool IsTopLevelAmp(double amp) {
    double a = std::max(0.0, std::min(1.0, amp));
    double disp = a > 0.0 ? pow(a, 0.25) : 0.0;
    return (int)floor(disp * 16.0 + 0.5) >= 16; // тот же порог, что зажигает верхний сегмент
}

static void DrawLedBar(const D2D1_RECT_F& r, double level, bool pre, bool gray) {
    // 16 сегментов снизу вверх
    const int SEGS = 16;
    float x = r.left, w = r.right - r.left;
    float totalH = r.bottom - r.top;
    float gap = 2.0f;
    float segH = (totalH - gap * (SEGS - 1)) / SEGS;
    if (segH < 1.0f) segH = 1.0f;
    // meterF1/F2 — линейная амплитуда 0..1; визуальная шкала vMix — (амплитуда^0.25)*100 (см. KB vMix).
    double amp = std::max(0.0, std::min(1.0, level));
    double disp = amp > 0.0 ? pow(amp, 0.25) : 0.0;
    int lit = (int)floor(disp * SEGS + 0.5);
    for (int i = 0; i < SEGS; ++i) {
        float y2 = r.bottom - i * (segH + gap);
        float y1 = y2 - segH;
        D2D1_COLOR_F c;
        if (i >= lit) {
            c = (i == SEGS - 1) ? Col(0x3a1518) : Col(0x1b2734); // не зажжённый верхний — тёмно-красный
        } else if (i == SEGS - 1) {
            c = Col(0xff2b2b); // верхний кубик — ярко-красный (зона ограничения)
        } else if (gray) {
            c = Col(0x94a3b8);
        } else if (i >= 14) {
            c = Col(0xef4444);
        } else if (i >= 11) {
            c = Col(0xf59e0b);
        } else {
            c = pre ? Col(0x2dd4bf) : Col(0x22c55e);
        }
        FillRect(D2D1::RectF(x, y1, x + w, y2), c);
    }
}

static const InputState* FindInputByKey(const Snapshot& snap, const std::wstring& key) {
    for (const auto& in : snap.inputs) if (in.key == key) return &in;
    return nullptr;
}

static int InputIndexByKey(const Snapshot& snap, const std::wstring& key) {
    for (size_t i = 0; i < snap.inputs.size(); ++i) if (snap.inputs[i].key == key) return (int)i;
    return -1;
}
static std::wstring TrimLabel(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) ++a;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) --b;
    return s.substr(a, b - a);
}

static std::wstring InputDisplayName(const InputState& in) {
    auto it = g_state.inputs.find(in.key);
    if (it != g_state.inputs.end() && !it->second.label.empty()) return it->second.label;
    return in.title;
}

static std::wstring BusDisplayLabel(int b) {
    if (b < 0 || b > 7) return L"";
    if (g_state.busLabelSet[b]) return g_state.busLabels[b];
    return DefaultBusLabel(b);
}

static void StartEditAt(int kind, const std::wstring& key, int busIndex, const std::wstring& initial, const D2D1_RECT_F& anchor) {
    g_edit.active = true;
    g_edit.kind = kind;
    g_edit.key = key;
    g_edit.busIndex = busIndex;
    g_edit.text = initial;
    D2D1_SIZE_F ds = g_rt ? g_rt->GetSize() : D2D1::SizeF(1600.0f, 930.0f);
    float W = ds.width, H = ds.height;
    const float ew = 250.0f, eh = 28.0f;
    float ex = anchor.left - 8.0f;
    if (ex + ew > W - 14.0f) ex = W - 14.0f - ew;
    if (ex < 14.0f) ex = 14.0f;
    float ey = anchor.top - eh - 6.0f;
    if (ey < 60.0f) ey = anchor.bottom + 6.0f;
    if (ey + eh > H - 60.0f) ey = H - 60.0f - eh;
    g_edit.rect = D2D1::RectF(ex, ey, ex + ew, ey + eh);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void CommitEdit(bool save) {
    if (!g_edit.active) return;
    std::wstring newText = TrimLabel(g_edit.text);
    bool saved = true;
    if (save) {
        if (g_edit.kind == EDIT_INPUT_NAME) {
            auto it = g_state.inputs.find(g_edit.key);
            if (it != g_state.inputs.end()) {
                std::wstring orig;
                if (g_client) {
                    Snapshot s = g_client->GetSnapshot();
                    const InputState* in = FindInputByKey(s, g_edit.key);
                    if (in) orig = in->title;
                }
                if (newText.empty() || newText == orig) it->second.label.clear();
                else it->second.label = newText;
                saved = SaveAppState(g_state);
                LogDev(L"LABEL: вход %ls -> '%ls'", g_edit.key.c_str(), it->second.label.c_str());
            }
        } else if (g_edit.kind == EDIT_BUS_LABEL && g_edit.busIndex >= 0 && g_edit.busIndex <= 7) {
            int b = g_edit.busIndex;
            if (newText == DefaultBusLabel(b)) {
                g_state.busLabels[b].clear();
                g_state.busLabelSet[b] = false; // совпало с подписью по умолчанию — не храним override
            } else {
                g_state.busLabels[b] = newText;
                g_state.busLabelSet[b] = true;
            }
            saved = SaveAppState(g_state);
            LogDev(L"LABEL: шина %c -> '%ls'", (wchar_t)BUS_LETTERS[b], BusDisplayLabel(b).c_str());
        }
        if (!saved) Log(L"Не удалось сохранить состояние: %ls", g_state.path.c_str());
    }
    g_edit.active = false;
    g_edit.kind = EDIT_NONE;
    InvalidateRect(g_hwnd, nullptr, FALSE);
}
static bool InputIsMono(const InputState& in) {
    auto it = g_state.inputs.find(in.key);
    return it != g_state.inputs.end() && it->second.mono;
}
static bool IsInputVisible(const InputState& in) {
    if (!in.hasAudio) return false;
    auto it = g_state.inputs.find(in.key);
    return it != g_state.inputs.end() && it->second.visible;
}

// Сверяем состояние с текущим XML: новые входы при существующем state скрываем
// по умолчанию (и один раз глушим), скрытые — один раз за запуск проверяем на mute/solo.
static void SyncAppStateWithSnapshot(const Snapshot& snap) {
    if (!snap.connected || !g_client) return;
    bool dirty = false;
    bool hasAudioInputs = false;
    for (const auto& in : snap.inputs) {
        if (!in.hasAudio) continue;
        hasAudioInputs = true;
        auto it = g_state.inputs.find(in.key);
        if (it == g_state.inputs.end()) {
            InputPref pref;
            pref.visible = g_state.firstRun; // первый запуск: текущие аудиовходы видимы; новые — скрыты
            g_state.inputs.emplace(in.key, pref);
            dirty = true;
            if (!g_state.firstRun) {
                g_enforcedHidden.insert(in.key);
                if (!in.muted) g_client->Command(L"AudioOff Input=" + in.key);
                if (in.solo) g_client->Command(L"SoloOff Input=" + in.key);
                g_client->Command(L"AudioAutoOff Input=" + in.key);
                LogDev(L"STATE: новый вход #%02d '%ls' key=%ls скрыт по умолчанию (AudioOff/SoloOff/AudioAutoOff)", in.number, in.title.c_str(), in.key.c_str());
            }
        } else if (!it->second.visible) {
            if (g_enforcedHidden.insert(in.key).second) {
                if (!in.muted) g_client->Command(L"AudioOff Input=" + in.key);
                if (in.solo) g_client->Command(L"SoloOff Input=" + in.key);
                g_client->Command(L"AudioAutoOff Input=" + in.key); // скрытый вход: Follow выкл (без отслеживания)
                LogDev(L"STATE: скрытый вход #%02d '%ls' — проверка mute/solo/AudioAutoOff (muted=%d solo=%d)", in.number, in.title.c_str(), in.muted ? 1 : 0, in.solo ? 1 : 0);
            }
        }
    }
    if (g_state.firstRun && hasAudioInputs) {
        g_state.firstRun = false;
        dirty = true;
        Log(L"Состояние: первый запуск — все текущие аудиовходы включены в видимые (%zu)", g_state.inputs.size());
    }
    if (dirty) {
        if (SaveAppState(g_state)) g_state.dirty = false;
        else Log(L"Не удалось сохранить состояние: %ls", g_state.path.c_str());
    }
}

static int GainInt(double v) {
    return (int)floor(std::max(0.0, std::min(24.0, v)) + 0.5);
}

static double BalanceClamp(double v) {
    v = std::max(-1.0, std::min(1.0, v));
    if (v >= 0.0) return floor(v * 100.0 + 0.5) / 100.0;
    return -floor(-v * 100.0 + 0.5) / 100.0;
}

static std::wstring FmtGainText(double v) {
    return std::to_wstring(GainInt(v)) + L" dB";
}

static std::wstring FmtBalanceText(double v) {
    if (fabs(v) < 0.005) return L"C";
    int pct = (int)floor(fabs(v) * 100.0 + 0.5);
    if (pct > 100) pct = 100;
    return std::wstring(v < 0.0 ? L"L " : L"R ") + std::to_wstring(pct) + L"%";
}

// Энкодер: заголовок (GAIN/BAL), значение, круглый ползунок с указателем. norm = 0..1.
static void DrawEncoderBlock(const D2D1_RECT_F& r, const wchar_t* title, const std::wstring& valueText,
                             double norm, bool hovered, bool dragging, bool clip = false) {
    bool hot = hovered || dragging;
    D2D1_COLOR_F bTop = dragging ? Col(0x1b2e39) : (hovered ? Col(0x192b38) : Col(0x182634));
    D2D1_COLOR_F bBot = dragging ? Col(0x101b24) : Col(0x0d151d);
    D2D1_COLOR_F bBorder = clip ? Col(0xff3b3b, 0.95f) : (hot ? Col(0x2dd4bf, 0.72f) : (hovered ? Col(0x3d5c72) : Col(0x283a4c)));
    float bW = clip ? 1.7f : (hot ? 1.3f : 1.0f);
    RaisedFace(r, 6.0f, bTop, bBot, bBorder, bW, true);
    Text(title, D2D1::RectF(r.left + 6, r.top + 3, r.right - 6, r.top + 16), g_fTiny, clip ? Col(0xffb4b4) : Col(0x8ea1b5));
    Text(valueText, D2D1::RectF(r.left + 4, r.bottom - 17, r.right - 4, r.bottom - 3), g_fTinyB,
         clip ? Col(0xffc0c0) : (hot ? Col(0xd8f5f0) : Col(0xcfe0ef)));
    float topY = r.top + 17.0f, botY = r.bottom - 18.0f;
    float areaH = std::max(1.0f, botY - topY);
    float cx = (r.left + r.right) * 0.5f;
    float cy = (topY + botY) * 0.5f;
    float rad = std::min(15.0f, std::max(7.0f, areaH * 0.42f));
    const double PI = 3.14159265358979323846;
    for (int k = 0; k < 3; ++k) {
        double ang = -135.0 + k * 135.0;
        double rr = ang * PI / 180.0;
        float dx = (float)sin(rr), dy = (float)(-cos(rr));
        Line(cx + dx * (rad + 3.0f), cy + dy * (rad + 3.0f), cx + dx * (rad + 6.0f), cy + dy * (rad + 6.0f), Col(0x3a4d63), 1.2f);
    }
    // тень под ручкой
    FillCircle(cx, cy + 1.5f, rad + 1.2f, Col(0x000000, 0.42f));
    // корпус ручки: радиальный градиент (свет сверху-слева) + фаски
    FillCircleRadial(cx, cy, rad, hot ? Col(0x46627b) : Col(0x3a5168), Col(0x0a1017));
    StrokeCircle(cx, cy, rad, hot ? Col(0x568096) : Col(0x243546), 1.3f);
    StrokeCircle(cx, cy, rad * 0.66f, Col(0xffffff, 0.07f), 1.0f);
    FillCircle(cx - rad * 0.30f, cy - rad * 0.34f, rad * 0.16f, Col(0xffffff, 0.17f));
    double ang = -135.0 + std::max(0.0, std::min(1.0, norm)) * 270.0;
    double rr = ang * PI / 180.0;
    float dx = (float)sin(rr), dy = (float)(-cos(rr));
    // указатель с тенью и бликом
    Line(cx + dx * rad * 0.22f + 0.7f, cy + dy * rad * 0.22f + 0.9f, cx + dx * rad * 0.86f + 0.7f, cy + dy * rad * 0.86f + 0.9f,
         Col(0x000000, 0.50f), 3.0f);
    Line(cx + dx * rad * 0.22f, cy + dy * rad * 0.22f, cx + dx * rad * 0.86f, cy + dy * rad * 0.86f,
         hot ? Col(0x9ff0e4) : Col(0x2dd4bf), 2.2f);
    FillCircle(cx, cy, 2.5f, Col(0x05090d, 0.85f));
    FillCircle(cx, cy, 2.0f, Col(0xe8f2fb));
    if (clip) {
        StrokeCircle(cx, cy, rad + 3.4f, Col(0xff2b2b), 2.6f);        // красное кольцо вокруг GAIN
        StrokeCircle(cx, cy, rad + 6.0f, Col(0xff2b2b, 0.35f), 1.2f); // мягкий ореол
    }
}

static void DrawMonoBlock(const D2D1_RECT_F& r) {
    RaisedFace(r, 6.0f, Col(0x141f2b), Col(0x0c131b), Col(0x223142), 1.0f, true);
    Text(L"BAL", D2D1::RectF(r.left + 6, r.top + 3, r.right - 6, r.top + 16), g_fTiny, Col(0x6f8398));
    D2D1_RECT_F p = D2D1::RectF(r.left + 10, r.top + 20, r.right - 10, r.bottom - 8);
    InsetField(p, 4.0f, Col(0x223142));
    Text(L"MONO", p, g_fTinyB, Col(0x5f7186));
}
static void DrawInputStrip(const Snapshot& snap, int idx, float x, float y, float w, float h) {
    const InputState& in = snap.inputs[(size_t)idx];

    // базовый цвет: приоритет Master -> иначе первая шина A..G -> иначе серый
    unsigned baseColor = 0x64748b;
    if (in.bus[0]) baseColor = BUS_COLORS[0];
    else {
        for (int b = 1; b <= 7; ++b) {
            if (in.bus[b] && snap.buses[b - 1].available) { baseColor = BUS_COLORS[b]; break; }
        }
    }

    D2D1_RECT_F card = D2D1::RectF(x, y, x + w, y + h);
    FillRRect(D2D1::RectF(x, y + 2.0f, x + w, y + h + 2.0f), 8.0f, Col(0x000000, 0.22f));
    FillRRectVGrad(card, 8.0f, Col(0x192633), Col(0x101922));
    StrokeRRect(card, 8.0f, in.muted ? Col(0x3b2a2d) : Col(0x2a3b4e));
    // верхняя цветная кромка
    FillRRect(D2D1::RectF(x + 1.5f, y + 1.5f, x + w - 1.5f, y + 4.5f), 2.0f, Col(baseColor));

    // ---- header ----
    std::wstring hdr = L"#" + std::wstring(in.number < 10 ? L"0" : L"") + std::to_wstring(in.number) + L" · " + UpperAscii(in.type);
    float tagW = 0.0f;
    if (in.pgm) tagW = 22.0f; else if (in.pvw) tagW = 22.0f;
    Text(hdr, D2D1::RectF(x + 5, y + 5, x + w - 5 - tagW, y + 23), g_fHdr, Col(0x9fb2c6));
    if (in.pgm || in.pvw) {
        D2D1_RECT_F tr = D2D1::RectF(x + w - 27, y + 8, x + w - 5, y + 20);
        FillRRect(tr, 3.0f, in.pgm ? Col(0x3a1518) : Col(0x102d1d));
        StrokeRRect(tr, 3.0f, in.pgm ? Col(0x6d262b) : Col(0x256243));
        Text(in.pgm ? L"PGM" : L"PVW", tr, g_fTinyB, in.pgm ? Col(0xff9a9a) : Col(0x7fe0aa));
    }

    // ---- routebar: назначения A..G ----
    D2D1_RECT_F rb = D2D1::RectF(x + 7, y + 23, x + w - 7, y + 26);
    FillRRect(rb, 1.5f, Col(0x1b2734));
    {
        int nB = 0;
        for (int b = 1; b <= 7; ++b) if (in.bus[b] && snap.buses[b - 1].available) ++nB;
        if (nB > 0) {
            float segW = (rb.right - rb.left) / (float)nB;
            int k = 0;
            for (int b = 1; b <= 7; ++b) {
                if (in.bus[b] && snap.buses[b - 1].available) {
                    FillRect(D2D1::RectF(rb.left + k * segW, rb.top, rb.left + (k + 1) * segW - 1.0f, rb.bottom), Col(BUS_COLORS[b]));
                    ++k;
                }
            }
        }
    }

    // ---- геометрия снизу вверх ----
    float bottom = y + h;
    D2D1_RECT_F muteR = D2D1::RectF(x + 7, bottom - 8 - 24, x + w - 7, bottom - 8);
    float faderBottom = bottom - 8 - 24 - 6;
    float faderTop = faderBottom - 170.0f;
    D2D1_RECT_F nameR = D2D1::RectF(x + 7, faderTop - 5 - 34, x + w - 7, faderTop - 5);
    D2D1_RECT_F soloR = D2D1::RectF(x + 7, nameR.top - 4 - 22, x + w - 7, nameR.top - 4);
    float busRowH = 20.0f, busGap = 2.0f;
    float busBottom = soloR.top - 6;
    float busTop = busBottom - (8 * busRowH + 7 * busGap);

    // ---- Gain / Balance энкодеры (верхняя зона линейки) ----
    {
        float encAreaTop = y + 31.0f;
        float encAreaBottom = busTop - 8.0f;
        float availH = std::max(0.0f, encAreaBottom - encAreaTop);
        const float encGap = 6.0f;
        float blockH = std::min(88.0f, std::max(0.0f, (availH - encGap) / 2.0f));
        if (blockH >= 56.0f) {
            float totalH = blockH * 2.0f + encGap;
            float top0 = encAreaTop + std::max(0.0f, (availH - totalH) * 0.5f);
            D2D1_RECT_F gainR = D2D1::RectF(x + 7, top0, x + w - 7, top0 + blockH);
            D2D1_RECT_F balR = D2D1::RectF(x + 7, top0 + blockH + encGap, x + w - 7, top0 + blockH * 2.0f + encGap);
            double gainVal = (double)GainInt(in.gainDb);
            double balVal = BalanceClamp(in.balance);
            ULONGLONG nowE = GetTickCount64();
            bool preClipNow = IsTopLevelAmp(std::max(in.meterL, in.meterR));
            if (preClipNow) g_clipUntil[in.key] = nowE + 1500;
            bool preClip = preClipNow;
            if (!preClip) {
                auto ic = g_clipUntil.find(in.key);
                if (ic != g_clipUntil.end() && nowE < ic->second) preClip = true;
            }
            if (g_encDrag.active && g_encDrag.key == in.key && g_encDrag.kind == 0) gainVal = g_encDrag.value;
            else if (g_encOvr.active && g_encOvr.kind == 0 && g_encOvr.key == in.key && nowE <= g_encOvr.until) gainVal = g_encOvr.value;
            if (g_encDrag.active && g_encDrag.key == in.key && g_encDrag.kind == 1) balVal = g_encDrag.value;
            else if (g_encOvr.active && g_encOvr.kind == 1 && g_encOvr.key == in.key && nowE <= g_encOvr.until) balVal = g_encOvr.value;
            bool hovG = g_hoverValid && g_hoverHit.type == HIT_GAIN && g_hoverHit.key == in.key;
            bool hovB = g_hoverValid && g_hoverHit.type == HIT_BALANCE && g_hoverHit.key == in.key;
            bool dragG = g_encDrag.active && g_encDrag.kind == 0 && g_encDrag.key == in.key;
            bool dragB = g_encDrag.active && g_encDrag.kind == 1 && g_encDrag.key == in.key;
            DrawEncoderBlock(gainR, L"GAIN", FmtGainText(gainVal), gainVal / 24.0, hovG, dragG, preClip);
            AddHit(HIT_GAIN, gainR, idx, 0, in.key);
            if (InputIsMono(in)) {
                DrawMonoBlock(balR); // ручная пометка mono в SETUP: вместо BAL — плашка MONO
            } else {
                DrawEncoderBlock(balR, L"BAL", FmtBalanceText(balVal), (balVal + 1.0) * 0.5, hovB, dragB, false);
                AddHit(HIT_BALANCE, balR, idx, 0, in.key);
            }
        }
    }

    // ---- колонка шин M, A..G ----
    for (int b = 0; b < 8; ++b) {
        float ry = busTop + b * (busRowH + busGap);
        bool avail = (b == 0) || snap.buses[b - 1].available;
        bool on = in.bus[b];
        D2D1_RECT_F br = D2D1::RectF(x + 7, ry, x + 29, ry + busRowH);
        D2D1_RECT_F lr = D2D1::RectF(x + 33, ry + 1, x + w - 7, ry + busRowH - 1);
        if (!avail) {
            FillRRect(br, 4.0f, Col(0x101822)); StrokeRRect(br, 4.0f, Col(0x1c2834));
            Text(std::wstring(1, BUS_LETTERS[b]), br, g_fTinyB, Col(0x415366));
        } else if (on) {
            RaisedFace(br, 4.0f, Col(BUS_COLORS[b], 0.34f), Col(BUS_COLORS[b], 0.14f), Col(BUS_COLORS[b], 0.85f), 1.0f, true);
            Text(std::wstring(1, BUS_LETTERS[b]), br, g_fTinyB, Col(BUS_COLORS[b]));
        } else {
            RaisedFace(br, 4.0f, Col(0x24374a), Col(0x131e29), Col(0x354b60), 1.0f, true);
            Text(std::wstring(1, BUS_LETTERS[b]), br, g_fTinyB, Col(0x9fb6cc));
        }
        InsetField(lr, 3.0f, avail ? Col(0x223245) : Col(0x18222d));
        Text(BusDisplayLabel(b), D2D1::RectF(lr.left + 4, lr.top, lr.right - 2, lr.bottom), g_fTiny,
             avail ? Col(0xa9bbce) : Col(0x46586a));
        if (avail) {
            AddHit(HIT_BUS, br, idx, b, in.key);
            AddHit(HIT_BUS_LABEL, lr, 0, b);
        }
    }


    // ---- Solo ----
    if (in.solo) RaisedFace(soloR, 5.0f, Col(0x5a4318), Col(0x32250c), Col(0xf59e0b), 1.1f, true);
    else RaisedFace(soloR, 5.0f, Col(0x223343), Col(0x131d28), Col(0x364b60), 1.0f, true);
    Text(L"SOLO", soloR, g_fSmallB, in.solo ? Col(0xffd996) : Col(0x8ea3b8));
    AddHit(HIT_SOLO, soloR, idx, 0, in.key);

    // ---- имя входа (пока только просмотр) ----
    InsetField(nameR, 5.0f, Col(0x2b3f55));
    Text(InputDisplayName(in), nameR, g_fName, in.muted ? Col(0x93a6b9) : Col(0xf1f6fb));
    AddHit(HIT_NAME_EDIT, nameR, idx, 0, in.key);

    // ---- фейдер + метры ----
    double baseVal = in.uiVolume;
    if (g_wheel.active && !g_wheel.master && g_wheel.key == in.key && GetTickCount64() <= g_wheel.until) baseVal = g_wheel.value;
    double dragVal = (g_drag.active && !g_drag.master && g_drag.key == in.key) ? g_drag.value : baseVal;
    float trackY1 = faderTop + 4.0f;
    float trackY2 = faderTop + 134.0f;
    float trackH = trackY2 - trackY1;

    // поле фокуса фейдера: захват за ползунок в любом положении (включая верхнее) и колесо мыши
    D2D1_RECT_F focusR = D2D1::RectF(x + 5.0f, faderTop - 4.0f, x + w - 5.0f, faderTop + 158.0f);
    bool focused = (g_drag.active && !g_drag.master && g_drag.key == in.key) ||
                   (g_hoverValid && g_hoverHit.type == HIT_FADER && g_hoverHit.key == in.key);
    if (focused) {
        FillRRect(focusR, 6.0f, Col(0x2dd4bf, 0.09f));
        StrokeRRect(focusR, 6.0f, Col(0x2dd4bf, 0.80f), 1.4f);
    }

    // pre-fader: узкая полоска слева
    D2D1_RECT_F preR = D2D1::RectF(x + 11, trackY1, x + 17, trackY2);
    FillRRectVGrad(preR, 2.0f, Col(0x070c12), Col(0x1d2b3a));
    DrawLedBar(preR, std::max(in.meterL, in.meterR), true, in.muted);
    StrokeRRect(preR, 2.0f, Col(0x16212d));

    // фейдер
    float faderX = x + w * 0.45f;
    // трек: приподнятые края + вдавленная тёмная канавка
    FillRRect(D2D1::RectF(faderX - 3.8f, trackY1 - 1.0f, faderX + 3.8f, trackY2 + 1.0f), 3.8f, Col(0x253547));
    FillRRectVGrad(D2D1::RectF(faderX - 2.4f, trackY1, faderX + 2.4f, trackY2), 2.4f, Col(0x03060a), Col(0x0f1822));
    Line(faderX - 1.4f, trackY1 + 2.0f, faderX - 1.4f, trackY2 - 2.0f, Col(0x000000, 0.45f), 1.0f);
    for (float ty = trackY1 + 6; ty < trackY2; ty += 12.0f) {
        Line(faderX + 5.5f, ty, faderX + 9.5f, ty, Col(0x3d536b));
    }
    float capY = trackY2 - (float)(dragVal / 100.0) * trackH;
    D2D1_RECT_F capR = D2D1::RectF(faderX - 14, capY - 7, faderX + 14, capY + 7);
    // ползунок: тень, градиент, верхний блик и нижняя фаска
    FillRRect(D2D1::RectF(capR.left + 0.6f, capR.top + 3.0f, capR.right + 0.6f, capR.bottom + 3.0f), 4.0f, Col(0x000000, 0.38f));
    if (in.muted) FillRRectVGrad(capR, 4.0f, Col(0xa1aebc), Col(0x66727f));
    else FillRRectVGrad(capR, 4.0f, Col(0xf6fafe), Col(0xaab9ca));
    StrokeRRect(capR, 4.0f, Col(0x070b10), 1.0f);
    Line(capR.left + 4.0f, capR.top + 1.35f, capR.right - 4.0f, capR.top + 1.35f, Col(0xffffff, in.muted ? 0.35f : 0.70f), 1.0f);
    Line(capR.left + 4.0f, capR.bottom - 1.35f, capR.right - 4.0f, capR.bottom - 1.35f, Col(0x000000, 0.30f), 1.0f);
    Line(faderX - 8.0f, capY + 0.9f, faderX + 8.0f, capY + 0.9f, Col(0xffffff, 0.35f), 1.2f);
    Line(faderX - 8.0f, capY, faderX + 8.0f, capY, Col(0x2b3a4b), 2.0f);

    // post-fader: основной стерео-метр справа (расчётный)
    double gainAmp = in.muted ? 0.0 : pow(std::max(0.0, std::min(100.0, dragVal)) / 100.0, 4.0);
    double postL = in.meterL * gainAmp;
    double postR = in.meterR * gainAmp;
    float mx = x + w - 31.0f;
    D2D1_RECT_F mlR = D2D1::RectF(mx, trackY1, mx + 9, trackY2);
    D2D1_RECT_F mrR = D2D1::RectF(mx + 12, trackY1, mx + 21, trackY2);
    FillRRectVGrad(mlR, 2.0f, Col(0x070c12), Col(0x1d2b3a)); FillRRectVGrad(mrR, 2.0f, Col(0x070c12), Col(0x1d2b3a));
    DrawLedBar(mlR, postL, false, false);
    DrawLedBar(mrR, postR, false, false);

    // dB-отсчёт
    Text(FmtDb(dragVal), D2D1::RectF(x + 7, faderTop + 139, x + w - 7, faderTop + 155), g_fTinyB, Col(0x9fb3c8));

    // hit-регион фейдера = всё поле фокуса; трек для пересчёта координат — trackY1..trackY2
    D2D1_RECT_F fhTrack = D2D1::RectF(faderX, trackY1, faderX + 1.0f, trackY2);
    AddHit(HIT_FADER, focusR, idx, 0, in.key, fhTrack);

    // ---- Mute (внизу) ----
    if (in.muted) RaisedFace(muteR, 5.0f, Col(0x5c2025), Col(0x341216), Col(0xef4444), 1.2f, true);
    else RaisedFace(muteR, 5.0f, Col(0x223343), Col(0x131d28), Col(0x364b60), 1.0f, true);
    Text(L"MUTE", muteR, g_fSmallB, in.muted ? Col(0xffc0c0) : Col(0x8ea3b8));
    AddHit(HIT_MUTE, muteR, idx, 0, in.key);

    // dim приглушённого
    if (in.muted) {
        // лёгкое затемнение имени уже сделано цветом; дополнительно ничего не перекрываем
    }
}

static void DrawMasterStrip(const Snapshot& snap, int masterIdx, float x, float y, float w, float h) {
    // masterIdx: -1 = Master (M), 0..6 = шина A..G
    const BusState& b = (masterIdx < 0) ? snap.master : snap.buses[masterIdx];
    int busIndex = (masterIdx < 0) ? 0 : (masterIdx + 1);
    wchar_t letter = BUS_LETTERS[busIndex];
    unsigned color = BUS_COLORS[busIndex];
    std::wstring label = BusDisplayLabel(busIndex);

    D2D1_RECT_F card = D2D1::RectF(x, y, x + w, y + h);
    FillRRect(D2D1::RectF(x, y + 2.0f, x + w, y + h + 2.0f), 8.0f, Col(0x000000, 0.22f));
    FillRRectVGrad(card, 8.0f, Col(0x14202b), Col(0x0b1219));
    StrokeRRect(card, 8.0f, Col(color, 0.50f));
    FillRRect(D2D1::RectF(x + 1.5f, y + 1.5f, x + w - 1.5f, y + 4.5f), 2.0f, Col(color));

    // header
    Text(L"MASTER · " + std::wstring(1, letter), D2D1::RectF(x + 7, y + 7, x + w - 34, y + 21), g_fTiny, Col(0x8ea1b5));
    {
        D2D1_RECT_F tr = D2D1::RectF(x + w - 27, y + 8, x + w - 5, y + 20);
        RaisedFace(tr, 3.0f, Col(0x1e384f), Col(0x102030), Col(0x2d4d6b), 1.0f, false);
        Text(L"BUS", tr, g_fTinyB, Col(0x9ecbff));
    }

    // big letter
    D2D1_RECT_F lr = D2D1::RectF(x + (w - 34) / 2, y + 30, x + (w + 34) / 2, y + 64);
    FillRRect(D2D1::RectF(lr.left + 0.5f, lr.top + 2.0f, lr.right + 0.5f, lr.bottom + 2.0f), 8.0f, Col(0x000000, 0.30f));
    FillRRectVGrad(lr, 8.0f, Col(color, 0.28f), Col(color, 0.10f)); StrokeRRect(lr, 8.0f, Col(color, 0.62f));
    Line(lr.left + 8.0f, lr.top + 1.3f, lr.right - 8.0f, lr.top + 1.3f, Col(0xffffff, 0.10f), 1.0f);
    Text(std::wstring(1, letter), lr, g_fBig, Col(color));

    // name
    D2D1_RECT_F nr = D2D1::RectF(x + 7, y + 72, x + w - 7, y + 96);
    InsetField(nr, 5.0f, Col(color, 0.50f));
    Text(label, nr, g_fSmallB, Col(0xf1f6fb));
    AddHit(HIT_BUS_LABEL, nr, 0, busIndex);
    Text(masterIdx < 0 ? Tr(L"master.mix") : Tr(L"master.bus"), D2D1::RectF(x + 7, y + 99, x + w - 7, y + 112), g_fTinyB, Col(color));

    // sendToMaster (только A..G)
    if (masterIdx >= 0) {
        D2D1_RECT_F sr = D2D1::RectF(x + 7, y + 118, x + w - 7, y + 140);
        if (b.sendToMaster) RaisedFace(sr, 5.0f, Col(0x1f425f), Col(0x112337), Col(0x60a5fa), 1.1f, true);
        else RaisedFace(sr, 5.0f, Col(0x223343), Col(0x131d28), Col(0x364b60), 1.0f, true);
        Text(L"→ MASTER", sr, g_fTinyB, b.sendToMaster ? Col(0xcfe4ff) : Col(0x8ea3b8));
        AddHit(HIT_M_SEND, sr, masterIdx, 0);
    }

    // нижняя геометрия — как у входов
    float bottom = y + h;
    D2D1_RECT_F muteR = D2D1::RectF(x + 7, bottom - 8 - 24, x + w - 7, bottom - 8);
    float faderBottom = bottom - 8 - 24 - 6;
    float faderTop = faderBottom - 170.0f;
    double baseVal = b.uiVolume;
    if (g_wheel.active && g_wheel.master && g_wheel.masterIdx == masterIdx && GetTickCount64() <= g_wheel.until) baseVal = g_wheel.value;
    double dragVal = (g_drag.active && g_drag.master && g_drag.masterIdx == masterIdx) ? g_drag.value : baseVal;
    float trackY1 = faderTop + 4.0f;
    float trackY2 = faderTop + 134.0f;
    float trackH = trackY2 - trackY1;

    D2D1_RECT_F focusR = D2D1::RectF(x + 5.0f, faderTop - 4.0f, x + w - 5.0f, faderTop + 158.0f);
    bool focused = (g_drag.active && g_drag.master && g_drag.masterIdx == masterIdx) ||
                   (g_hoverValid && g_hoverHit.type == HIT_M_FADER && g_hoverHit.index == masterIdx);
    if (focused) {
        FillRRect(focusR, 6.0f, Col(0x2dd4bf, 0.09f));
        StrokeRRect(focusR, 6.0f, Col(0x2dd4bf, 0.80f), 1.4f);
    }

    float faderX = x + w * 0.45f;
    FillRRect(D2D1::RectF(faderX - 3.8f, trackY1 - 1.0f, faderX + 3.8f, trackY2 + 1.0f), 3.8f, Col(0x253547));
    FillRRectVGrad(D2D1::RectF(faderX - 2.4f, trackY1, faderX + 2.4f, trackY2), 2.4f, Col(0x03060a), Col(0x0f1822));
    Line(faderX - 1.4f, trackY1 + 2.0f, faderX - 1.4f, trackY2 - 2.0f, Col(0x000000, 0.45f), 1.0f);
    for (float ty = trackY1 + 6; ty < trackY2; ty += 12.0f) Line(faderX + 5.5f, ty, faderX + 9.5f, ty, Col(0x3d536b));
    float capY = trackY2 - (float)(dragVal / 100.0) * trackH;
    D2D1_RECT_F capR = D2D1::RectF(faderX - 14, capY - 7, faderX + 14, capY + 7);
    FillRRect(D2D1::RectF(capR.left + 0.6f, capR.top + 3.0f, capR.right + 0.6f, capR.bottom + 3.0f), 4.0f, Col(0x000000, 0.38f));
    if (b.muted) FillRRectVGrad(capR, 4.0f, Col(0xa1aebc), Col(0x66727f));
    else FillRRectVGrad(capR, 4.0f, Col(0xf4f9ff), Col(0xa4bfdf));
    StrokeRRect(capR, 4.0f, Col(0x070b10), 1.0f);
    Line(capR.left + 4.0f, capR.top + 1.35f, capR.right - 4.0f, capR.top + 1.35f, Col(0xffffff, b.muted ? 0.35f : 0.70f), 1.0f);
    Line(capR.left + 4.0f, capR.bottom - 1.35f, capR.right - 4.0f, capR.bottom - 1.35f, Col(0x000000, 0.30f), 1.0f);
    Line(faderX - 8.0f, capY + 0.9f, faderX + 8.0f, capY + 0.9f, Col(0xffffff, 0.35f), 1.2f);
    Line(faderX - 8.0f, capY, faderX + 8.0f, capY, Col(0x2b3a4b), 2.0f);

    double gainAmp = b.muted ? 0.0 : pow(std::max(0.0, std::min(100.0, dragVal)) / 100.0, 4.0);
    float mx = x + w - 31.0f;
    D2D1_RECT_F mlR = D2D1::RectF(mx, trackY1, mx + 9, trackY2);
    D2D1_RECT_F mrR = D2D1::RectF(mx + 12, trackY1, mx + 21, trackY2);
    FillRRectVGrad(mlR, 2.0f, Col(0x070c12), Col(0x1d2b3a)); FillRRectVGrad(mrR, 2.0f, Col(0x070c12), Col(0x1d2b3a));
    DrawLedBar(mlR, b.meterL * gainAmp, false, false);
    DrawLedBar(mrR, b.meterR * gainAmp, false, false);

    Text(FmtDb(dragVal), D2D1::RectF(x + 7, faderTop + 139, x + w - 7, faderTop + 155), g_fTinyB, Col(0x9fb3c8));

    D2D1_RECT_F fhTrack = D2D1::RectF(faderX, trackY1, faderX + 1.0f, trackY2);
    AddHit(HIT_M_FADER, focusR, masterIdx, 0, L"", fhTrack);

    if (b.muted) RaisedFace(muteR, 5.0f, Col(0x5c2025), Col(0x341216), Col(0xef4444), 1.2f, true);
    else RaisedFace(muteR, 5.0f, Col(0x223343), Col(0x131d28), Col(0x364b60), 1.0f, true);
    Text(L"MUTE", muteR, g_fSmallB, b.muted ? Col(0xffc0c0) : Col(0x8ea3b8));
    AddHit(HIT_M_MUTE, muteR, masterIdx, 0);
}

// ---------------------------------------------------------------------------
// Редактор подключения (LINK)
// ---------------------------------------------------------------------------
static std::wstring* LinkFieldPtr(LinkForm& f, int idx) {
    switch (idx) {
    case 0: return &f.host;
    case 1: return &f.http;
    case 2: return &f.tcp;
    case 3: return &f.login;
    case 4: return &f.pass;
    default: return nullptr;
    }
}

static bool ParsePortW(const std::wstring& s, int& out) {
    if (s.empty() || s.size() > 5) return false;
    long v = 0;
    for (wchar_t c : s) {
        if (c < L'0' || c > L'9') return false;
        v = v * 10 + (c - L'0');
    }
    if (v < 1 || v > 65535) return false;
    out = (int)v;
    return true;
}

static void OpenLinkForm() {
    if (g_edit.active) CommitEdit(true);
    g_drag.active = false;
    g_encDrag.active = false;
    g_scrollDrag = false;
    g_linkForm.open = true;
    g_linkForm.focus = 0;
    g_linkForm.showPass = false;
    g_linkForm.error.clear();
    g_linkForm.host = g_cfg.host;
    g_linkForm.http = std::to_wstring(g_cfg.httpPort);
    g_linkForm.tcp = std::to_wstring(g_cfg.tcpPort);
    g_linkForm.login = g_cfg.login;
    g_linkForm.pass = g_cfg.password;
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void CloseLinkForm() {
    g_linkForm.open = false;
    g_linkForm.error.clear();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void ApplyLinkForm() {
    std::wstring host = TrimLabel(g_linkForm.host);
    std::wstring login = TrimLabel(g_linkForm.login);
    int hp = 0, tp = 0;
    if (host.empty()) { g_linkForm.error = Tr(L"link.err.host"); g_linkForm.focus = 0; return; }
    if (!ParsePortW(g_linkForm.http, hp)) { g_linkForm.error = Tr(L"link.err.http"); g_linkForm.focus = 1; return; }
    if (!ParsePortW(g_linkForm.tcp, tp)) { g_linkForm.error = Tr(L"link.err.tcp"); g_linkForm.focus = 2; return; }
    std::wstring pass = g_linkForm.pass;
    std::wstring oldHost = g_cfg.host;
    int oldHttp = g_cfg.httpPort, oldTcp = g_cfg.tcpPort;
    std::wstring oldLogin = g_cfg.login, oldPass = g_cfg.password;
    bool changed = (host != oldHost || hp != oldHttp || tp != oldTcp || login != oldLogin || pass != oldPass);
    CloseLinkForm();
    if (!changed) {
        LogDev(L"LINK: настройки не изменились");
        return;
    }
    if (g_client) g_client->Stop();
    g_cfg.host = host; g_cfg.httpPort = hp; g_cfg.tcpPort = tp; g_cfg.login = login; g_cfg.password = pass;
    bool saved = SaveConfig(g_cfg);
    Log(L"LINK: подключение изменено -> %ls:%d (TCP %d), логин: %ls, пароль: %ls%ls",
        g_cfg.host.c_str(), g_cfg.httpPort, g_cfg.tcpPort, g_cfg.login.c_str(),
        g_cfg.password.empty() ? L"(пусто)" : L"(задан)", saved ? L"" : L" [ошибка сохранения ini]");
    if (g_client) g_client->Start();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void HandleLinkFormClick(float mx, float my) {
    auto in = [&](const D2D1_RECT_F& r) { return mx >= r.left && mx <= r.right && my >= r.top && my <= r.bottom; };
    for (int i = 0; i < 5; ++i) {
        if (in(g_linkForm.fieldR[i])) {
            g_linkForm.focus = i;
            g_linkForm.error.clear();
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;
        }
    }
    if (in(g_linkForm.showPassR)) { g_linkForm.showPass = !g_linkForm.showPass; InvalidateRect(g_hwnd, nullptr, FALSE); return; }
    if (in(g_linkForm.saveR)) { ApplyLinkForm(); InvalidateRect(g_hwnd, nullptr, FALSE); return; }
    if (in(g_linkForm.cancelR)) { CloseLinkForm(); return; }
    if (!in(g_linkForm.panelR)) CloseLinkForm(); // клик вне панели = отмена
}

static void LinkFormKeyDown(UINT vk) {
    if (vk == VK_ESCAPE) { CloseLinkForm(); return; }
    if (vk == VK_RETURN) { ApplyLinkForm(); InvalidateRect(g_hwnd, nullptr, FALSE); return; }
    if (vk == VK_TAB) {
        bool back = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        g_linkForm.focus = (g_linkForm.focus + (back ? 4 : 1)) % 5;
        g_linkForm.error.clear();
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
    if (vk == VK_DOWN) { g_linkForm.focus = (g_linkForm.focus + 1) % 5; g_linkForm.error.clear(); InvalidateRect(g_hwnd, nullptr, FALSE); return; }
    if (vk == VK_UP) { g_linkForm.focus = (g_linkForm.focus + 4) % 5; g_linkForm.error.clear(); InvalidateRect(g_hwnd, nullptr, FALSE); return; }
    if (vk == VK_BACK) {
        std::wstring* s = LinkFieldPtr(g_linkForm, g_linkForm.focus);
        if (s && !s->empty()) s->pop_back();
        g_linkForm.error.clear();
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
}

static void DrawLinkModal(float W, float H) {
    if (!g_linkForm.open) return;
    FillRect(D2D1::RectF(0, 0, W, H), Col(0x05090e, 0.72f));
    const float pw = 540.0f, ph = 392.0f;
    float px = floor((W - pw) * 0.5f), py = floor((H - ph) * 0.5f);
    D2D1_RECT_F panel = D2D1::RectF(px, py, px + pw, py + ph);
    g_linkForm.panelR = panel;
    FillRRect(D2D1::RectF(px - 4, py - 4, px + pw + 4, py + ph + 4), 14.0f, Col(0x05090e, 0.55f));
    FillRRect(D2D1::RectF(panel.left, panel.top + 4.0f, panel.right, panel.bottom + 4.0f), 12.0f, Col(0x000000, 0.40f));
    FillRRectVGrad(panel, 12.0f, Col(0x162330), Col(0x0d151e));
    StrokeRRect(panel, 12.0f, Col(0x2f4760), 1.3f);
    Text(Tr(L"link.title"), D2D1::RectF(px + 24, py + 16, px + pw - 24, py + 44), g_fBig, Col(0xf1f6fb));
    #ifdef DEMO_BUILD
    Text(Tr(L"demo.link.subtitle"), D2D1::RectF(px + 24, py + 46, px + pw - 24, py + 64), g_fSmall, Col(0x8ea1b5));
#else
    Text(Tr(L"link.subtitle"), D2D1::RectF(px + 24, py + 46, px + pw - 24, py + 64), g_fSmall, Col(0x8ea1b5));
#endif

    const std::wstring labels[5] = { Tr(L"link.host"), Tr(L"link.http"), Tr(L"link.tcp"), Tr(L"link.login"), Tr(L"link.password") };
    float fieldX = px + 150.0f, fieldW = pw - 150.0f - 24.0f;
    float rowY[5] = { py + 84.0f, py + 128.0f, py + 172.0f, py + 216.0f, py + 260.0f };
    for (int i = 0; i < 5; ++i) {
        Text(labels[i], D2D1::RectF(px + 24, rowY[i] + 2, px + 140, rowY[i] + 28), g_fSmall, Col(0xa9bbce));
        D2D1_RECT_F fr = D2D1::RectF(fieldX, rowY[i], fieldX + fieldW, rowY[i] + 30);
        g_linkForm.fieldR[i] = fr;
        bool focused = (g_linkForm.focus == i);
        InsetField(fr, 5.0f, focused ? Col(0x2dd4bf) : Col(0x2f4054), focused ? 1.5f : 1.0f);
        std::wstring val = *LinkFieldPtr(g_linkForm, i);
        if (i == 4 && !g_linkForm.showPass) {
            size_t n = std::min<size_t>(val.size(), 48);
            val.assign(n, L'•');
        }
        Text(val, D2D1::RectF(fr.left + 8, fr.top + 3, fr.right - 8, fr.bottom - 3), g_fEdit, Col(0xf1f6fb));
        if (focused && ((GetTickCount64() / 500) % 2 == 0)) {
            float tw = MeasureTextW(val, g_fEdit);
            float tx = fr.left + 8.0f + std::min(tw, (fr.right - fr.left) - 16.0f);
            Line(tx + 1.0f, fr.top + 8.0f, tx + 1.0f, fr.bottom - 8.0f, Col(0xf1f6fb), 1.4f);
        }
    }
    // «показать пароль»
    {
        D2D1_RECT_F cb = D2D1::RectF(fieldX, py + 300.0f, fieldX + 16.0f, py + 316.0f);
        g_linkForm.showPassR = D2D1::RectF(fieldX - 4.0f, py + 296.0f, fieldX + 180.0f, py + 320.0f);
        FillRRect(cb, 3.0f, g_linkForm.showPass ? Col(0x0f2f2b) : Col(0x0c131b));
        StrokeRRect(cb, 3.0f, g_linkForm.showPass ? Col(0x2dd4bf) : Col(0x3a4a5c), 1.2f);
        if (g_linkForm.showPass) {
            Line(cb.left + 3.0f, cb.top + 8.0f, cb.left + 6.0f, cb.top + 11.0f, Col(0x8ee7da), 1.7f);
            Line(cb.left + 6.0f, cb.top + 11.0f, cb.right - 3.0f, cb.top + 4.0f, Col(0x8ee7da), 1.7f);
        }
        Text(Tr(L"link.showpass"), D2D1::RectF(fieldX + 22.0f, py + 299.0f, fieldX + 180.0f, py + 317.0f), g_fSmall, Col(0x8ea1b5));
    }
    if (!g_linkForm.error.empty()) {
        Text(g_linkForm.error, D2D1::RectF(px + 24, py + 324, px + pw - 24, py + 342), g_fSmall, Col(0xff9a9a));
    }
    // кнопки
    const float bh = 30.0f, cancelW = 110.0f, saveW = 190.0f;
    g_linkForm.cancelR = D2D1::RectF(px + pw - 24.0f - cancelW, py + ph - 46.0f, px + pw - 24.0f, py + ph - 16.0f);
    g_linkForm.saveR = D2D1::RectF(g_linkForm.cancelR.left - 12.0f - saveW, g_linkForm.cancelR.top, g_linkForm.cancelR.left - 12.0f, g_linkForm.cancelR.top + bh);
    RaisedFace(g_linkForm.cancelR, 6.0f, Col(0x223343), Col(0x131d28), Col(0x364b60), 1.0f, true);
    Text(Tr(L"link.cancel"), g_linkForm.cancelR, g_fSmallB, Col(0xa9bbce));
    RaisedFace(g_linkForm.saveR, 6.0f, Col(0x1a5a53), Col(0x0f3936), Col(0x2dd4bf), 1.4f, true);
    Text(Tr(L"link.save"), g_linkForm.saveR, g_fSmallB, Col(0xd8f5f0));
    Text(Tr(L"link.hint"), D2D1::RectF(px + 24, py + ph - 38, g_linkForm.saveR.left - 10, py + ph - 18), g_fTiny, Col(0x6f8398));
}
static void Render() {
    if (!EnsureRenderTarget()) return;
    D2D1_SIZE_F sz = g_rt->GetSize();
    float W = sz.width, H = sz.height;
    if (W < 50.0f || H < 50.0f) return; // свёрнуто/нулевой клиент — не рисуем
    Snapshot snap = g_client ? g_client->GetSnapshot() : Snapshot();
    SyncAppStateWithSnapshot(snap);

    // подсветка фокуса: hit-регионы прошлого кадра + текущая позиция мыши
    g_hoverValid = false;
    if (g_mouseInside && !g_scrollDrag) {
        Hit h = HitAt(g_mouseX, g_mouseY);
        if (h.type != HIT_NONE) { g_hoverHit = h; g_hoverValid = true; }
    }
    g_scrollMax = 0.0f;
    g_scrollThumbW = 0.0f;

    g_hits.clear();

    // если активная шина стала недоступна
    if (g_activeTab >= 0 && g_activeTab <= 6 && !snap.buses[g_activeTab].available) g_activeTab = -1;

    g_rt->BeginDraw();
    g_rt->Clear(Col(0x0b1016));

    // ---------------- Link-бар ----------------
    D2D1_RECT_F topR = D2D1::RectF(10, 8, W - 10, 50);
    FillRRect(topR, 10.0f, Col(0x0f161f));
    StrokeRRect(topR, 10.0f, Col(0x1f2c3a));

    // логотип
    D2D1_RECT_F logoR = D2D1::RectF(20, 17, 44, 41);
    FillRRect(logoR, 7.0f, Col(0x2dd4bf));
    Text(L"vA", logoR, g_fMed, Col(0x06202a));

    Text(L"vMix Audio", D2D1::RectF(54, 11, 160, 29), g_fHead, Col(0xf1f6fb));
    #ifdef DEMO_BUILD
    Text(Tr(L"demo.subtitle"), D2D1::RectF(54, 27, 180, 42), g_fTiny, Col(0x7f93a8));
#else
    Text(Tr(L"app.subtitle"), D2D1::RectF(54, 27, 180, 42), g_fTiny, Col(0x7f93a8));
#endif

    // статус
    float sx = 196.0f;
    FillCircle(sx, 29, 3.8f, snap.connected ? Col(0x34d399) : Col(0xef4444));
    if (snap.connected) {
        int audioCount = 0;
        for (const auto& in : snap.inputs) if (in.hasAudio) ++audioCount;
        int hz = (1000 + g_cfg.pollMs / 2) / std::max(20, g_cfg.pollMs);
#ifdef DEMO_BUILD
        std::wstring st = TrFmt(L"demo.status", (int)snap.inputs.size(), audioCount, hz);
#else
        std::wstring ed = snap.edition.empty() ? L"" : (L" " + snap.edition);
        std::wstring st = TrFmt(L"status.connected", snap.version.c_str(), ed.c_str(), g_cfg.host.c_str(), g_cfg.httpPort,
                                (int)snap.inputs.size(), audioCount, hz);
        if (!g_cfg.password.empty()) st += L" · auth: Basic";
#endif
        Text(st, D2D1::RectF(sx + 10, 15, W - 120, 43), g_fSmall, Col(0xa9bbce));
    } else {
        std::wstring suffix = snap.error.empty() ? L"" : (L" · " + snap.error);
        std::wstring st = TrFmt(L"status.noconn", g_cfg.host.c_str(), g_cfg.httpPort, suffix.c_str());
        Text(st, D2D1::RectF(sx + 10, 15, W - 120, 43), g_fSmall, Col(0xffb4b4));
    }
    // кнопка редактора подключения
    {
        D2D1_RECT_F lb = D2D1::RectF(W - 174, 19, W - 104, 39);
        bool hot = g_hoverValid && g_hoverHit.type == HIT_LINK_OPEN;
        if (hot) RaisedFace(lb, 5.0f, Col(0x26445a), Col(0x142534), Col(0x5d7b99), 1.1f, true);
        else RaisedFace(lb, 5.0f, Col(0x1d2f3e), Col(0x101b26), Col(0x34495e), 1.0f, true);
        Text(L"LINK", lb, g_fTinyB, hot ? Col(0xd8f5f0) : Col(0x9ecbff));
        AddHit(HIT_LINK_OPEN, lb, 0, 0);
    }
    // режим
    {
        D2D1_RECT_F pill = D2D1::RectF(W - 96, 19, W - 20, 39);
        RaisedFace(pill, 5.0f, Col(0x2c2350), Col(0x19142e), Col(0x55458a), 1.0f, true);
#ifdef DEMO_BUILD
        Text(L"DEMO", pill, g_fTinyB, Col(0xc4b5fd));
#else
        Text(L"DIRECT", pill, g_fTinyB, Col(0xc4b5fd));
#endif
    }

    // ---------------- Закладки ----------------
    struct TabDef { int id; std::wstring label; int count; bool bus; unsigned color; bool showCount; };
    std::vector<TabDef> tabs;
    int visibleAudio = 0;
    for (const auto& in : snap.inputs) if (IsInputVisible(in)) ++visibleAudio;
    tabs.push_back({ -1, L"MAIN", visibleAudio, false, 0x2dd4bf, true });
    for (int b = 0; b < 7; ++b) {
        if (!snap.buses[b].available) continue;
        int cnt = 0;
        for (const auto& in : snap.inputs) if (IsInputVisible(in) && in.bus[b + 1]) ++cnt;
        std::wstring lbl(1, (wchar_t)(L'A' + b));
        std::wstring bl = BusDisplayLabel(b + 1);
        if (!bl.empty()) lbl += std::wstring(L" · ") + bl;
        tabs.push_back({ b, lbl, cnt, true, BUS_COLORS[b + 1], true });
    }
    tabs.push_back({ 7, L"SETUP", (int)snap.inputs.size(), false, 0xc084fc, false });

    float tx = 12.0f, ty = 58.0f, th = 30.0f;
    for (const auto& t : tabs) {
        float tw = 34.0f + (float)t.label.size() * 6.5f + (t.bus ? 9.0f : 0.0f) + (t.showCount ? 20.0f : 0.0f);
        if (tw < 58.0f) tw = 58.0f;
        D2D1_RECT_F tr = D2D1::RectF(tx, ty, tx + tw, ty + th);
        bool active = (g_activeTab == t.id);
        if (active) RaisedFace(tr, 6.0f, Col(0x2a4259), Col(0x172738), Col(0x3f6185), 1.1f, true);
        else RaisedFace(tr, 6.0f, Col(0x182634), Col(0x0f1822), Col(0x2a3d50), 1.0f, true);
        if (active) FillRRect(D2D1::RectF(tr.left + 2, tr.top, tr.right - 2, tr.top + 2.5f), 1.0f, Col(t.color));
        float cx = tx + 9.0f;
        if (t.bus) { FillCircle(cx + 2.5f, ty + th / 2, 3.0f, Col(t.color)); cx += 9.0f; }
        float labelRight = tr.right - (t.showCount ? 22.0f : 7.0f);
        Text(t.label, D2D1::RectF(cx, tr.top + 1, labelRight, tr.bottom - 1), g_fSmallB, active ? Col(0xf1f6fb) : Col(0x8ea1b5));
        if (t.showCount) Text(std::to_wstring(t.count), D2D1::RectF(tr.right - 24, tr.top + 1, tr.right - 5, tr.bottom - 1), g_fTinyB, Col(0x7f93a8));
        AddHit(HIT_TAB, tr, t.id, 0);
        tx += tw + 4.0f;
    }

    // ---------------- Нижняя панель: бренд, разработчик, сервис, dev ----------------
    const float FOOTER_H = 38.0f;
    float footerY = H - FOOTER_H - 8.0f;
    {
        D2D1_RECT_F fr = D2D1::RectF(10, footerY, W - 10, footerY + FOOTER_H);
        FillRRect(fr, 8.0f, Col(0x0f161f));
        StrokeRRect(fr, 8.0f, Col(0x1f2c3a));
        float cy = footerY + FOOTER_H / 2.0f;
        float x = fr.left + 10.0f;

        // версия
        D2D1_RECT_F vr = D2D1::RectF(x, cy - 10, x + 48, cy + 10);
        FillRRect(vr, 4.0f, Col(0x14283a)); StrokeRRect(vr, 4.0f, Col(0x2d4d6b));
        Text(std::wstring(L"v") + APP_VERSION, vr, g_fTinyB, Col(0x9ecbff));
        x += 55.0f;

        // лицензия
        std::wstring lic = APP_LICENSE;
        Text(lic, D2D1::RectF(x, cy - 10, x + 100, cy + 10), g_fTiny, Col(0x7f93a8));
        x += MeasureTextW(lic, g_fTiny) + 12.0f;

        // бренд RV (стиль rvicpro: тёмный квадрат, RV, красная REC-точка)
        {
            D2D1_RECT_F bm = D2D1::RectF(x, cy - 11, x + 22, cy + 11);
            FillRRect(bm, 5.0f, Col(0x131722)); StrokeRRect(bm, 5.0f, Col(0x343d52));
            Text(L"RV", D2D1::RectF(bm.left, bm.top - 1, bm.right, bm.bottom - 1), g_fTinyB, Col(0xf1f6fb));
            FillCircle(bm.right - 3.0f, bm.top + 3.5f, 2.0f, Col(0xe5484d));
            x += 28.0f;
        }

        // автор
        std::wstring author = APP_AUTHOR;
        Text(author, D2D1::RectF(x, cy - 10, x + 160, cy + 10), g_fSmall, Col(0xe6eef7));
        x += MeasureTextW(author, g_fSmall) + 8.0f;

        // сайт (кликабельная ссылка)
        float sw = MeasureTextW(APP_SITE_LABEL, g_fSmall);
        Text(APP_SITE_LABEL, D2D1::RectF(x, cy - 10, x + sw + 2, cy + 10), g_fSmall, Col(0x2dd4bf));
        Line(x, cy + 8.0f, x + sw, cy + 8.0f, Col(0x2dd4bf, 0.65f), 1.0f);
        AddHit(HIT_SITE, D2D1::RectF(x - 2, cy - 11, x + sw + 4, cy + 11), 0, 0);
        x += sw + 14.0f;

        // AI-ассистент
        std::wstring ai = TrFmt(L"app.ai", APP_AI_CREDIT);
        Text(ai, D2D1::RectF(x, cy - 10, x + 220, cy + 10), g_fSmall, Col(0x8ea1b5));
        float leftEnd = x + MeasureTextW(ai, g_fSmall);

        // dev-чекбокс справа
        std::wstring devLabel = Tr(L"dev.label");
        float dw = MeasureTextW(devLabel, g_fSmall);
        float dx = fr.right - 12.0f - dw;
        D2D1_RECT_F box = D2D1::RectF(dx - 20.0f, cy - 7.0f, dx - 6.0f, cy + 7.0f);
        FillRRect(box, 3.0f, g_cfg.dev ? Col(0x0f2f2b) : Col(0x0c131b));
        StrokeRRect(box, 3.0f, g_cfg.dev ? Col(0x2dd4bf) : Col(0x3a4a5c), 1.2f);
        if (g_cfg.dev) {
            Line(box.left + 3.0f, cy, box.left + 5.8f, cy + 3.0f, Col(0x8ee7da), 1.8f);
            Line(box.left + 5.8f, cy + 3.0f, box.right - 2.5f, cy - 3.5f, Col(0x8ee7da), 1.8f);
        }
        Text(devLabel, D2D1::RectF(dx, cy - 10, fr.right - 10, cy + 10), g_fSmall, g_cfg.dev ? Col(0xdbe7f3) : Col(0x8ea1b5));
        AddHit(HIT_DEV, D2D1::RectF(dx - 24.0f, cy - 13.0f, fr.right - 6.0f, cy + 13.0f), 0, 0);

        // сервисная зона (резерв под служебную информацию)
        unsigned long long cs = g_client ? g_client->CmdSent() : 0;
        unsigned long long ce = g_client ? g_client->CmdErrors() : 0;
        int pollHz = (1000 + g_cfg.pollMs / 2) / std::max(20, g_cfg.pollMs);
        std::wstring svc = TrFmt(L"service.info", pollHz, (double)snap.lastXmlBytes / 1024.0, cs, ce);
        float svcW = MeasureTextW(svc, g_fTiny);
        float svcX = dx - 24.0f - svcW;
        if (svcX > leftEnd + 12.0f) {
            Text(svc, D2D1::RectF(svcX, cy - 9, svcX + svcW + 2, cy + 9), g_fTiny, ce > 0 ? Col(0xf59e0b) : Col(0x6f8398));
        }
    }
    // ---------------- Содержимое ----------------
    float rackTop = 96.0f;
    float scrollY = footerY - 6.0f - 12.0f;
    float rackBottom = scrollY - 6.0f;

    if (g_activeTab == 7) {
        // SETUP: плитки ВСЕХ входов vMix, галочка visible у аудиовходов
        D2D1_RECT_F p = D2D1::RectF(12, rackTop, W - 12, rackBottom);
        FillRRect(p, 10.0f, Col(0x101923)); StrokeRRect(p, 10.0f, Col(0x223142));

        int totalIn = (int)snap.inputs.size();
        int audioIn = 0, hiddenIn = 0;
        for (const auto& in : snap.inputs) if (in.hasAudio) { ++audioIn; if (!IsInputVisible(in)) ++hiddenIn; }
        int visibleIn = audioIn - hiddenIn;
        Text(L"SETUP", D2D1::RectF(p.left + 20, p.top + 10, p.left + 130, p.top + 42), g_fBig, Col(0xf1f6fb));
        {
            std::wstring s = TrFmt(L"setup.counts", totalIn, audioIn, visibleIn, hiddenIn);
            float tw = MeasureTextW(s, g_fSmall);
            Text(s, D2D1::RectF(p.right - 20.0f - tw, p.top + 18, p.right - 20, p.top + 36), g_fSmall, Col(0xa9bbce));
        }
        Text(Tr(L"setup.hint"), D2D1::RectF(p.left + 20, p.top + 42, p.right - 20, p.top + 62), g_fSmall, Col(0x8ea1b5));

        const float gap = 8.0f, tileH = 70.0f, minTileW = 210.0f;
        float availW = (p.right - 20.0f) - (p.left + 20.0f);
        int cols = (int)floor((availW + gap) / (minTileW + gap));
        if (cols < 3) cols = 3;
        if (cols > 7) cols = 7;
        float tileW = (availW - gap * (cols - 1)) / cols;
        int n = (int)snap.inputs.size();
        int spanCols = std::min(3, cols);
        const int spanRows = 2;
        int rows = spanRows;
        while (rows * cols - spanCols * spanRows < n) ++rows;
        float gridTop = p.top + 72.0f;
        float gridBottom = p.bottom - 10.0f;
        float viewH = gridBottom - gridTop;
        float contentH = rows * tileH + (rows - 1) * gap;
        float maxScroll = std::max(0.0f, contentH - viewH);
        if (g_setupScrollY > maxScroll) g_setupScrollY = maxScroll;
        if (g_setupScrollY < 0.0f) g_setupScrollY = 0.0f;

        std::vector<std::pair<int,int>> cells;
        cells.reserve(n);
        for (int rr = 0; rr < rows && (int)cells.size() < n; ++rr) {
            for (int cc = 0; cc < cols && (int)cells.size() < n; ++cc) {
                if (rr < spanRows && cc < spanCols) continue;
                cells.push_back({ rr, cc });
            }
        }

        g_rt->PushAxisAlignedClip(D2D1::RectF(p.left + 12, gridTop - 4, p.right - 12, gridBottom + 4), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        // ---- Первая неубираемая широкая плитка: тема и язык ----
        {
            float sx1 = p.left + 20.0f;
            float sy1 = gridTop - g_setupScrollY;
            float sx2 = sx1 + spanCols * tileW + (spanCols - 1) * gap;
            float sy2 = sy1 + spanRows * tileH + (spanRows - 1) * gap;
            if (sy2 > gridTop - 8.0f && sy1 < gridBottom + 8.0f) {
                D2D1_RECT_F st = D2D1::RectF(sx1, sy1, sx2, sy2);
                FillRRect(D2D1::RectF(sx1, sy1 + 2.0f, sx2, sy2 + 2.0f), 8.0f, Col(0x000000, 0.22f));
                FillRRectVGrad(st, 8.0f, Col(0x1b2b3b), Col(0x0f1822));
                StrokeRRect(st, 8.0f, Col(0x3a5672), 1.2f);
                Text(Tr(L"setup.settings.title"), D2D1::RectF(sx1 + 14, sy1 + 8, sx2 - 14, sy1 + 26), g_fHdr, Col(0xa9c6e2));

                auto drawChoice = [&](float bx1, float by1, float bw, float bh, const std::wstring& label, bool selected, bool hovered) {
                    D2D1_RECT_F r = D2D1::RectF(bx1, by1, bx1 + bw, by1 + bh);
                    if (selected) RaisedFace(r, 5.0f, Col(0x2c5a55), Col(0x173b38), Col(0x2dd4bf), 1.2f, true);
                    else RaisedFace(r, 5.0f, Col(0x223343), Col(0x131d28), hovered ? Col(0x5d7b99) : Col(0x364b60), 1.0f, true);
                    Text(label, D2D1::RectF(bx1 + 4, by1 + 1, bx1 + bw - 4, by1 + bh - 1), g_fTinyB, selected ? Col(0xd8f5f0) : Col(0xcfe0ef));
                };

                // тема
                float rowThemeY = sy1 + 32.0f;
                Text(Tr(L"setup.theme"), D2D1::RectF(sx1 + 14, rowThemeY, sx1 + 76, rowThemeY + 24), g_fSmall, Col(0xa9bbce));
                float bx = sx1 + 82.0f;
                const float bw = 86.0f, bh = 24.0f;
                bool darkSel = !g_themeLight;
                bool hovDark = g_hoverValid && g_hoverHit.type == HIT_SETUP_THEME && g_hoverHit.param == 0;
                bool hovLight = g_hoverValid && g_hoverHit.type == HIT_SETUP_THEME && g_hoverHit.param == 1;
                drawChoice(bx, rowThemeY, bw, bh, Tr(L"setup.theme.dark"), darkSel, hovDark);
                AddHit(HIT_SETUP_THEME, D2D1::RectF(bx, rowThemeY, bx + bw, rowThemeY + bh), 0, 0);
                bx += bw + 8.0f;
                drawChoice(bx, rowThemeY, bw, bh, Tr(L"setup.theme.light"), !darkSel, hovLight);
                AddHit(HIT_SETUP_THEME, D2D1::RectF(bx, rowThemeY, bx + bw, rowThemeY + bh), 0, 1);

                // язык: кнопки в два ряда
                float langLabelY = sy1 + 66.0f;
                Text(Tr(L"setup.lang"), D2D1::RectF(sx1 + 14, langLabelY, sx1 + 76, langLabelY + 24), g_fSmall, Col(0xa9bbce));
                float lx = sx1 + 82.0f, ly = langLabelY;
                float maxX = sx2 - 14.0f;
                for (const auto& lang : LocLanguages()) {
                    float w = std::max(64.0f, MeasureTextW(lang.display, g_fTinyB) + 22.0f);
                    if (lx + w > maxX && lx > sx1 + 82.5f) { lx = sx1 + 82.0f; ly += 26.0f; }
                    if (ly + 22.0f > sy2 - 6.0f) break;
                    bool sel = (lang.id == LocCurrentId());
                    bool hov = g_hoverValid && g_hoverHit.type == HIT_SETUP_LANG && g_hoverHit.key == lang.id;
                    drawChoice(lx, ly, w, 22.0f, lang.display, sel, hov);
                    AddHit(HIT_SETUP_LANG, D2D1::RectF(lx, ly, lx + w, ly + 22.0f), 0, 0, lang.id);
                    lx += w + 6.0f;
                }
            }
        }

        for (int i = 0; i < n; ++i) {
            const InputState& in = snap.inputs[i];
            int r = cells[i].first, c = cells[i].second;
            float tx1 = p.left + 20.0f + c * (tileW + gap);
            float ty1 = gridTop + r * (tileH + gap) - g_setupScrollY;
            float tx2 = tx1 + tileW, ty2 = ty1 + tileH;
            if (ty2 < gridTop - 6.0f || ty1 > gridBottom + 6.0f) continue;
            D2D1_RECT_F tile = D2D1::RectF(tx1, ty1, tx2, ty2);
            bool hasAudio = in.hasAudio;
            bool vis = hasAudio && IsInputVisible(in);
            bool hovered = hasAudio && g_hoverValid && g_hoverHit.type == HIT_SETUP_TOGGLE && g_hoverHit.key == in.key;
            unsigned baseColor = 0x64748b;
            if (hasAudio) {
                if (in.bus[0]) baseColor = BUS_COLORS[0];
                else for (int b = 1; b <= 7; ++b) if (in.bus[b] && snap.buses[b - 1].available) { baseColor = BUS_COLORS[b]; break; }
            }
            if (!hasAudio) { FillRRectVGrad(tile, 7.0f, Col(0x121b25), Col(0x0c131b)); StrokeRRect(tile, 7.0f, Col(0x1e2c3a)); }
            else if (vis) {
                FillRRect(D2D1::RectF(tile.left, tile.top + 2.0f, tile.right, tile.bottom + 2.0f), 7.0f, Col(0x000000, 0.20f));
                FillRRectVGrad(tile, 7.0f, hovered ? Col(0x223648) : Col(0x1b2c3c), Col(0x111c27));
                StrokeRRect(tile, 7.0f, hovered ? Col(0x2dd4bf, 0.75f) : Col(0x30485f));
            } else {
                FillRRectVGrad(tile, 7.0f, Col(0x131d27), Col(0x0c141c));
                StrokeRRect(tile, 7.0f, hovered ? Col(0x2dd4bf, 0.55f) : Col(0x243547));
            }
            if (hasAudio) FillRRect(D2D1::RectF(tx1 + 1.5f, ty1 + 1.5f, tx2 - 1.5f, ty1 + 4.0f), 1.5f, Col(baseColor, vis ? 0.9f : 0.35f));

            std::wstring hdr = L"#" + std::wstring(in.number < 10 ? L"0" : L"") + std::to_wstring(in.number) + L" · " + UpperAscii(in.type);
            Text(hdr, D2D1::RectF(tx1 + 10, ty1 + 8, tx2 - 44, ty1 + 21), g_fTiny, hasAudio ? Col(0x8ea1b5) : Col(0x5b6b7d));
            Text(in.title, D2D1::RectF(tx1 + 10, ty1 + 21, tx2 - 44, ty1 + 53), g_fTile,
                 !hasAudio ? Col(0x687a8c) : (vis ? Col(0xf1f6fb) : Col(0x8ea1b5)));

            if (hasAudio) {
                float bx = tx1 + 10.0f;
                for (int b = 0; b < 8; ++b) {
                    if (!in.bus[b]) continue;
                    if (b > 0 && !snap.buses[b - 1].available) continue;
                    D2D1_RECT_F br = D2D1::RectF(bx, ty1 + 53.0f, bx + 14.0f, ty1 + 65.0f);
                    FillRRect(br, 3.0f, Col(BUS_COLORS[b], vis ? 0.20f : 0.10f));
                    StrokeRRect(br, 3.0f, Col(BUS_COLORS[b], vis ? 0.65f : 0.35f));
                    Text(std::wstring(1, BUS_LETTERS[b]), br, g_fTinyB, Col(BUS_COLORS[b], vis ? 1.0f : 0.55f));
                    bx += 17.0f;
                }
            }

            float cbx = tx2 - 32.0f, cby = ty1 + (tileH - 18.0f) / 2.0f;
            D2D1_RECT_F box = D2D1::RectF(cbx, cby, cbx + 18.0f, cby + 18.0f);
            if (!hasAudio) {
                FillRRect(box, 4.0f, Col(0x0c131b)); StrokeRRect(box, 4.0f, Col(0x1c2834));
                Line(cbx + 5.0f, cby + 9.0f, cbx + 13.0f, cby + 9.0f, Col(0x3a4a5c), 1.6f);
                Text(Tr(L"setup.no_audio"), D2D1::RectF(tx1 + tileW * 0.45f, ty1 + 52, tx2 - 10, ty1 + 66), g_fTiny, Col(0x55677a));
            } else {
                if (vis) {
                    FillRRect(box, 4.0f, Col(0x0f2f2b)); StrokeRRect(box, 4.0f, Col(0x2dd4bf), 1.4f);
                    Line(cbx + 4.0f, cby + 9.5f, cbx + 7.6f, cby + 13.2f, Col(0x8ee7da), 2.0f);
                    Line(cbx + 7.6f, cby + 13.2f, cbx + 14.2f, cby + 5.4f, Col(0x8ee7da), 2.0f);
                } else {
                    FillRRect(box, 4.0f, Col(0x0c131b)); StrokeRRect(box, 4.0f, Col(0x3a4a5c), 1.2f);
                }
                AddHit(HIT_SETUP_TOGGLE, tile, 0, 0, in.key);
                // Кнопка MONO: ручная пометка моно-входа (vMix не отдаёт каналы; BAL -> плашка MONO)
                bool isMono = InputIsMono(in);
                D2D1_RECT_F monoR = D2D1::RectF(tx2 - 52.0f, ty1 + 51.0f, tx2 - 10.0f, ty1 + 65.0f);
                bool mHov = g_hoverValid && g_hoverHit.type == HIT_SETUP_MONO && g_hoverHit.key == in.key;
                if (isMono) {
                    RaisedFace(monoR, 3.0f, Col(0x5a4318), Col(0x32250c), mHov ? Col(0xffd996) : Col(0xf59e0b), 1.0f, false);
                    Text(L"MONO", monoR, g_fTinyB, Col(0xffd996));
                } else {
                    RaisedFace(monoR, 3.0f, Col(0x1c2a37), Col(0x101922), mHov ? Col(0x5d7b99) : Col(0x34495e), 1.0f, false);
                    Text(L"MONO", monoR, g_fTinyB, mHov ? Col(0xcfe4ff) : Col(0x7f93a8));
                }
                AddHit(HIT_SETUP_MONO, monoR, 0, 0, in.key);
            }
        }
        g_rt->PopAxisAlignedClip();

        if (n == 0) {
            Text(snap.connected ? Tr(L"setup.no_vmix_inputs") : Tr(L"setup.no_connection"), D2D1::RectF(p.left + 20, gridTop + 20, p.right - 20, gridTop + 60), g_fName, Col(0x8ea1b5));
        }
        if (maxScroll > 0.0f) {
            D2D1_RECT_F vt = D2D1::RectF(p.right - 9, gridTop, p.right - 5, gridBottom);
            FillRRect(vt, 2.0f, Col(0x162230));
            float frac = viewH / std::max(viewH, contentH);
            float th = std::max(24.0f, (vt.bottom - vt.top) * frac);
            float ty = vt.top + (g_setupScrollY / maxScroll) * ((vt.bottom - vt.top) - th);
            FillRRect(D2D1::RectF(vt.left, ty, vt.right, ty + th), 2.0f, Col(0x35506a));
        }
        DrawLinkModal(W, H);
        HRESULT hr2 = g_rt->EndDraw();
        if (hr2 == D2DERR_RECREATE_TARGET) DiscardRenderTarget();
        return;
    }

    // список входов для активной закладки
    std::vector<int> list;
    for (int i = 0; i < (int)snap.inputs.size(); ++i) {
        const InputState& in = snap.inputs[i];
        if (!IsInputVisible(in)) continue;
        if (g_activeTab == -1) list.push_back(i);
        else if (g_activeTab >= 0 && g_activeTab <= 6) {
            if (in.bus[g_activeTab + 1]) list.push_back(i);
        }
    }
    // мастер-линейки
    std::vector<int> masters;
    if (g_activeTab == -1) {
        for (int b = 0; b < 7; ++b) {
            if (snap.buses[b].available && snap.buses[b].sendToMaster) masters.push_back(b);
        }
        masters.push_back(-1); // Master
    } else {
        masters.push_back(g_activeTab);
    }

    const float SW = 96.0f, SGAP = 7.0f, MGAP = 10.0f;
    int nIn = (int)list.size();
    int nM = (int)masters.size();
    float contentW = nIn > 0 ? (nIn * SW + (nIn - 1) * SGAP) : 0.0f;
    float masterW = nM > 0 ? (nM * SW + (nM - 1) * SGAP) : 0.0f;
    const float rackLeft = 12.0f, rackRight = W - 12.0f;
    float mastersX = rackRight - masterW; // мастер-линейки всегда прижаты к правому краю
    float inputRight = mastersX - (nM > 0 ? MGAP : 0.0f);
    float inputW = std::max(0.0f, inputRight - rackLeft);
    float maxScroll = std::max(0.0f, contentW - inputW);
    if (g_scrollX > maxScroll) g_scrollX = maxScroll;
    if (g_scrollX < 0.0f) g_scrollX = 0.0f;

    float stripTop = rackTop + 2.0f;
    float stripH = std::max(480.0f, rackBottom - stripTop - 2.0f);

    // входы — в своей области слева, с клипом (не заезжают под мастер-линейки)
    g_rt->PushAxisAlignedClip(D2D1::RectF(10.0f, rackTop, std::max(10.0f, inputRight), rackBottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    {
        float x = rackLeft - g_scrollX;
        int slot = 0;
        for (int idx : list) {
            float sx1 = x + slot * (SW + SGAP);
            if (sx1 + SW >= 8.0f && sx1 <= inputRight + 2.0f) DrawInputStrip(snap, idx, sx1, stripTop, SW, stripH);
            ++slot;
        }
    }
    g_rt->PopAxisAlignedClip();

    // мастер-линейки — фиксированно справа; Master в MAIN всегда крайний справа
    {
        int slot = 0;
        for (int m : masters) {
            float sx1 = mastersX + slot * (SW + SGAP);
            DrawMasterStrip(snap, m, sx1, stripTop, SW, stripH);
            ++slot;
        }
    }

    if (nIn == 0) {
        if (!snap.connected) {
            std::wstring msg = Tr(L"main.no_data") + L"\n" + (snap.error.empty() ? Tr(L"main.check_config") : snap.error) + L"\n" + g_cfg.configPath;
            Text(msg, D2D1::RectF(40, rackTop + 60, std::max(240.0f, inputRight - 20.0f), rackTop + 200), g_fName, Col(0xffb4b4));
        } else if (g_activeTab >= 0 && g_activeTab <= 6) {
            std::wstring bl = BusDisplayLabel(g_activeTab + 1);
            std::wstring bn = bl.empty() ? std::wstring(1, (wchar_t)(L'A' + g_activeTab)) : bl;
            std::wstring msg = TrFmt(L"bus.empty", bn.c_str());
            Text(msg, D2D1::RectF(rackLeft + 20, rackTop + 60, std::max(rackLeft + 240, inputRight - 10), rackTop + 160), g_fName, Col(0x8ea1b5));
        } else {
            Text(Tr(L"main.empty"), D2D1::RectF(rackLeft + 20, rackTop + 60, std::max(rackLeft + 240, inputRight - 10), rackTop + 160), g_fName, Col(0x8ea1b5));
        }
    }

    // ---------------- Горизонтальная полоса прокрутки (над подвалом) ----------------
    g_scrollMax = maxScroll;
    g_scrollThumbW = 0.0f;
    {
        D2D1_RECT_F tr = D2D1::RectF(12.0f, scrollY, W - 12.0f, scrollY + 12.0f);
        g_scrollTrack = tr;
        FillRRect(tr, 6.0f, Col(0x0f161f));
        StrokeRRect(tr, 6.0f, Col(0x1f2c3a));
        if (maxScroll > 0.0f) {
            float trackW = (tr.right - tr.left) - 4.0f;
            float visibleFrac = inputW / std::max(std::max(1.0f, inputW), contentW);
            float thumbW = std::max(42.0f, trackW * visibleFrac);
            float thumbX = tr.left + 2.0f + (g_scrollX / maxScroll) * std::max(0.0f, trackW - thumbW);
            g_scrollThumbW = thumbW;
            bool hot = g_scrollDrag || (g_hoverValid && g_hoverHit.type == HIT_SCROLLBAR);
            D2D1_RECT_F th = D2D1::RectF(thumbX, tr.top + 2.0f, thumbX + thumbW, tr.bottom - 2.0f);
            FillRRect(th, 4.0f, hot ? Col(0x5d7b99) : Col(0x35506a));
            if (hot) StrokeRRect(th, 4.0f, Col(0x8ee7da, 0.7f));
            AddHit(HIT_SCROLLBAR, tr, 0, 0, L"", tr);
        }
    }

    // ---------------- Редактор подписи (всплывающее поле) ----------------
    if (g_edit.active) {
        D2D1_RECT_F er = g_edit.rect;
        FillRRect(D2D1::RectF(er.left - 2, er.top - 2, er.right + 2, er.bottom + 2), 8.0f, Col(0x0b1016));
        FillRRect(er, 6.0f, Col(0x0c131b));
        StrokeRRect(er, 6.0f, Col(0x2dd4bf), 1.6f);
        if (g_edit.text.empty()) {
            std::wstring hint = (g_edit.kind == EDIT_BUS_LABEL)
                ? Tr(L"edit.hint.bus")
                : Tr(L"edit.hint.input");
            Text(hint, D2D1::RectF(er.left + 9, er.top + 2, er.right - 8, er.bottom - 2), g_fSmall, Col(0x5f7186));
        } else {
            Text(g_edit.text, D2D1::RectF(er.left + 9, er.top + 2, er.right - 8, er.bottom - 2), g_fEdit, Col(0xf1f6fb));
        }
        float tw = MeasureTextW(g_edit.text, g_fEdit);
        float tx = er.left + 9.0f + std::min(tw, (er.right - er.left) - 18.0f);
        if ((GetTickCount64() / 500) % 2 == 0) Line(tx + 1.0f, er.top + 7.0f, tx + 1.0f, er.bottom - 7.0f, Col(0xf1f6fb), 1.4f);
    }

    DrawLinkModal(W, H);
    HRESULT hr = g_rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) DiscardRenderTarget();
}

// ---------------------------------------------------------------------------
// Действия
// ---------------------------------------------------------------------------
static std::wstring LetterForBus(int b) {
    return std::wstring(1, BUS_LETTERS[b]);
}

static std::wstring VolumeInt(double v) {
    int iv = (int)floor(std::max(0.0, std::min(100.0, v)) + 0.5);
    return std::to_wstring(iv);
}

static void SendInputVolume(const std::wstring& key, double v) {
    g_client->Command(L"SetVolume Input=" + key + L"&Value=" + VolumeInt(v));
}

static void SendMasterVolume(int masterIdx, double v) {
    std::wstring val = VolumeInt(v);
    if (masterIdx < 0) g_client->Command(L"SetMasterVolume Value=" + val);
    else g_client->Command(L"SetBus" + LetterForBus(masterIdx + 1) + L"Volume Value=" + val);
}
// vMix SetGain принимает только целые 0..24 (дробные => Invalid Parameters)
static void SendGain(const std::wstring& key, int db) {
    db = std::max(0, std::min(24, db));
    g_client->Command(L"SetGain Input=" + key + L"&Value=" + std::to_wstring(db));
}

// vMix SetBalance принимает -1..1 (дробные, точка); -1 = лево, +1 = право
static void SendBalance(const std::wstring& key, double bal) {
    bal = BalanceClamp(bal);
    wchar_t buf[32];
    swprintf(buf, 32, L"%.2f", bal);
    g_client->Command(L"SetBalance Input=" + key + L"&Value=" + buf);
}

static void UpdateScrollFromMouse(float mx) {
    if (!g_scrollDrag || g_scrollMax <= 0.0f || g_scrollThumbW <= 0.0f) return;
    float trackW = g_scrollTrack.right - g_scrollTrack.left;
    float usable = trackW - g_scrollThumbW - 4.0f;
    if (usable <= 0.0f) { g_scrollX = 0.0f; return; }
    float pos = mx - (g_scrollTrack.left + 2.0f) - g_scrollThumbW / 2.0f;
    float k = std::max(0.0f, std::min(1.0f, pos / usable));
    g_scrollX = k * g_scrollMax;
}

static void OnLButtonDown(float mx, float my) {
    if (g_linkForm.open) { HandleLinkFormClick(mx, my); return; }
    if (!g_client) return;
    if (g_edit.active) {
        bool inside = mx >= g_edit.rect.left && mx <= g_edit.rect.right && my >= g_edit.rect.top && my <= g_edit.rect.bottom;
        if (inside) return;
        CommitEdit(true);
    }
    Snapshot snap = g_client->GetSnapshot();

    // ищем hit с конца (сначала верхние)
    const Hit* hit = nullptr;
    for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it) {
        if (mx >= it->rect.left && mx <= it->rect.right && my >= it->rect.top && my <= it->rect.bottom) { hit = &(*it); break; }
    }
    if (!hit) return;

    switch (hit->type) {
    case HIT_TAB:
        g_activeTab = hit->index;
        g_scrollX = 0.0f;
        if (g_activeTab == 7) {
            LocRefresh(g_cfg.exeDir, g_state.lang);
            if (g_state.lang != LocCurrentId()) {
                g_state.lang = LocCurrentId();
                g_state.dirty = true;
                if (SaveAppState(g_state)) g_state.dirty = false;
            }
        }
        InvalidateRect(g_hwnd, nullptr, FALSE);
        break;
    case HIT_MUTE: {
        const InputState* in = FindInputByKey(snap, hit->key);
        if (in) g_client->Command((in->muted ? L"AudioOn Input=" : L"AudioOff Input=") + in->key);
        break;
    }
    case HIT_SOLO: {
        const InputState* in = FindInputByKey(snap, hit->key);
        if (in) g_client->Command((in->solo ? L"SoloOff Input=" : L"SoloOn Input=") + in->key);
        break;
    }
    case HIT_BUS: {
        const InputState* in = FindInputByKey(snap, hit->key);
        if (!in) break;
        int b = hit->param;
        bool avail = (b == 0) || snap.buses[b - 1].available;
        if (!avail) break;
        std::wstring cmd = in->bus[b] ? L"AudioBusOff Input=" : L"AudioBusOn Input=";
        cmd += in->key + L"&Value=" + LetterForBus(b);
        g_client->Command(cmd);
        break;
    }
    case HIT_GAIN:
    case HIT_BALANCE: {
        const InputState* in = FindInputByKey(snap, hit->key);
        if (!in) break;
        int kind = (hit->type == HIT_GAIN) ? 0 : 1;
        double cur = (kind == 0) ? (double)GainInt(in->gainDb) : BalanceClamp(in->balance);
        if (g_encOvr.active && g_encOvr.kind == kind && g_encOvr.key == in->key && GetTickCount64() <= g_encOvr.until) cur = g_encOvr.value;
        ULONGLONG now = GetTickCount64();
        // двойной клик по энкодеру: Gain -> 0 dB, Balance -> центр
        if (g_lastEncClickType == hit->type && g_lastEncClickKey == in->key && now - g_lastEncClickTime <= 350) {
            g_lastEncClickType = HIT_NONE; g_lastEncClickTime = 0;
            double resetVal = 0.0;
            g_encOvr.active = true; g_encOvr.kind = kind; g_encOvr.key = in->key;
            g_encOvr.value = resetVal; g_encOvr.until = now + 350;
            g_encDrag.active = false;
            if (kind == 0) SendGain(in->key, 0); else SendBalance(in->key, 0.0);
            LogDev(L"ENC: #%02d '%ls' %ls сброшен в 0", in->number, in->title.c_str(), kind == 0 ? L"GAIN" : L"BAL");
            break;
        }
        g_lastEncClickType = hit->type; g_lastEncClickKey = in->key; g_lastEncClickTime = now;
        g_encDrag.active = true; g_encDrag.kind = kind; g_encDrag.key = in->key;
        g_encDrag.startVal = cur; g_encDrag.startY = my; g_encDrag.value = cur; g_encDrag.lastSend = now;
        break;
    }
    case HIT_FADER: {
        const InputState* in = FindInputByKey(snap, hit->key);
        if (!in) break;
        g_drag.active = true; g_drag.master = false; g_drag.key = hit->key; g_drag.masterIdx = -1;
        g_drag.track = hit->track; g_drag.value = floor(in->uiVolume + 0.5); g_drag.lastSend = GetTickCount64();
        SendInputVolume(in->key, g_drag.value);
        break;
    }
    case HIT_M_SEND: {
        int mi = hit->index;
        if (mi < 0 || mi > 6) break;
        const BusState& b = snap.buses[mi];
        std::wstring letter = LetterForBus(mi + 1);
        g_client->Command((b.sendToMaster ? L"BusXSendToMasterOff Value=" : L"BusXSendToMasterOn Value=") + letter);
        break;
    }
    case HIT_M_MUTE: {
        int mi = hit->index;
        if (mi < 0) g_client->Command(snap.master.muted ? L"MasterAudioOn" : L"MasterAudioOff");
        else {
            const BusState& b = snap.buses[mi];
            std::wstring letter = LetterForBus(mi + 1);
            g_client->Command((b.muted ? L"BusXAudioOn Value=" : L"BusXAudioOff Value=") + letter);
        }
        break;
    }
    case HIT_M_FADER: {
        int mi = hit->index;
        const BusState& b = (mi < 0) ? snap.master : snap.buses[mi];
        g_drag.active = true; g_drag.master = true; g_drag.masterIdx = mi; g_drag.key.clear();
        g_drag.track = hit->track; g_drag.value = floor(b.uiVolume + 0.5); g_drag.lastSend = GetTickCount64();
        SendMasterVolume(mi, g_drag.value);
        break;
    }
    case HIT_SCROLLBAR: {
        g_scrollDrag = true;
        g_scrollTrack = hit->track;
        UpdateScrollFromMouse(mx);
        break;
    }
    case HIT_NAME_EDIT: {
        const InputState* in = FindInputByKey(snap, hit->key);
        if (!in) break;
        StartEditAt(EDIT_INPUT_NAME, in->key, -1, InputDisplayName(*in), hit->rect);
        break;
    }
    case HIT_BUS_LABEL: {
        int b = hit->param;
        if (b < 0 || b > 7) break;
        StartEditAt(EDIT_BUS_LABEL, L"", b, BusDisplayLabel(b), hit->rect);
        break;
    }
    case HIT_SETUP_MONO: {
        const InputState* in = FindInputByKey(snap, hit->key);
        if (!in || !in->hasAudio) break;
        auto it = g_state.inputs.find(in->key);
        if (it == g_state.inputs.end()) {
            InputPref pref; pref.visible = true;
            it = g_state.inputs.emplace(in->key, pref).first;
        }
        bool newMono = !it->second.mono;
        it->second.mono = newMono;
        if (newMono && g_encDrag.active && g_encDrag.kind == 1 && g_encDrag.key == in->key) g_encDrag.active = false;
        g_state.dirty = true;
        if (SaveAppState(g_state)) g_state.dirty = false;
        else Log(L"Не удалось сохранить состояние: %ls", g_state.path.c_str());
        if (newMono && fabs(in->balance) > 0.004) {
            // при пометке моно уводим BAL в центр, чтобы не оставалось ненулевого значения
            g_client->Command(L"SetBalance Input=" + in->key + L"&Value=0.00");
            g_encOvr.active = true; g_encOvr.kind = 1; g_encOvr.key = in->key; g_encOvr.value = 0.0; g_encOvr.until = GetTickCount64() + 350;
        }
        LogDev(L"SETUP: #%02d '%ls' MONO=%d", in->number, in->title.c_str(), newMono ? 1 : 0);
        break;
    }
    case HIT_SETUP_TOGGLE: {
        const InputState* in = FindInputByKey(snap, hit->key);
        if (!in || !in->hasAudio) break;
        auto it = g_state.inputs.find(in->key);
        if (it == g_state.inputs.end()) {
            InputPref pref; pref.visible = false;
            it = g_state.inputs.emplace(in->key, pref).first;
        }
        bool newVis = !it->second.visible;
        it->second.visible = newVis;
        g_state.dirty = true;
        if (SaveAppState(g_state)) g_state.dirty = false;
        else Log(L"Не удалось сохранить состояние: %ls", g_state.path.c_str());
        if (!newVis) {
            g_enforcedHidden.insert(in->key);
            g_client->Command(L"AudioOff Input=" + in->key);
            g_client->Command(L"SoloOff Input=" + in->key);
            g_client->Command(L"AudioAutoOff Input=" + in->key);
            LogDev(L"SETUP: #%02d '%ls' скрыт -> AudioOff + SoloOff + AudioAutoOff (шины сохранены)", in->number, in->title.c_str());
        } else {
            g_enforcedHidden.erase(in->key);
            // возвращаем в пульт безопасно: AudioOn не отправляем, вход остаётся Muted
            if (!in->muted) g_client->Command(L"AudioOff Input=" + in->key);
            if (in->solo) g_client->Command(L"SoloOff Input=" + in->key);
            LogDev(L"SETUP: #%02d '%ls' показан (AudioOn не отправляется, остаётся Muted)", in->number, in->title.c_str());
        }
        break;
    }
    case HIT_SETUP_THEME: {
        bool wantLight = (hit->param == 1);
        if (g_themeLight != wantLight) {
            g_themeLight = wantLight;
            g_state.theme = g_themeLight ? L"light" : L"dark";
            g_state.dirty = true;
            if (SaveAppState(g_state)) g_state.dirty = false;
            else Log(L"Не удалось сохранить состояние: %ls", g_state.path.c_str());
            ClearGradientCaches();
            InvalidateRect(g_hwnd, nullptr, FALSE);
        }
        break;
    }
    case HIT_SETUP_LANG: {
        std::wstring id = hit->key;
        if (id != LocCurrentId()) {
            bool ok = LocSetLanguage(id);
            if (!ok) { LocRefresh(g_cfg.exeDir, g_state.lang); ok = LocSetLanguage(id); }
            g_state.lang = LocCurrentId();
            g_state.dirty = true;
            if (SaveAppState(g_state)) g_state.dirty = false;
            else Log(L"Не удалось сохранить состояние: %ls", g_state.path.c_str());
            LogDev(L"LOC: язык -> %ls (%ls)", g_state.lang.c_str(), ok ? L"ok" : L"fallback");
            InvalidateRect(g_hwnd, nullptr, FALSE);
        }
        break;
    }
    case HIT_LINK_OPEN:
        OpenLinkForm();
        break;
    case HIT_DEV: {
        g_cfg.dev = !g_cfg.dev;
        bool saved = SaveConfig(g_cfg);
        Log(L"Режим разработчика: %ls%ls", g_cfg.dev ? L"включён" : L"выключен", saved ? L"" : L" (ошибка сохранения ini)");
        break;
    }
    case HIT_SITE: {
        ShellExecuteW(nullptr, L"open", APP_SITE_URL, nullptr, nullptr, SW_SHOWNORMAL);
        LogDev(L"Открыт сайт: %ls", APP_SITE_URL);
        break;
    }
    default: break;    }
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void OnMouseMove(float mx, float my) {
    if (g_linkForm.open) return;
    g_mouseX = mx; g_mouseY = my;
    if (g_scrollDrag) {
        UpdateScrollFromMouse(mx);
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
    if (g_encDrag.active && g_client) {
        float dy = g_encDrag.startY - my; // вверх = увеличить
        double nv = g_encDrag.value;
        if (g_encDrag.kind == 0) {
            double v = g_encDrag.startVal + (double)dy * (24.0 / 150.0);
            v = std::max(0.0, std::min(24.0, floor(v + 0.5)));
            nv = v;
        } else {
            double v = g_encDrag.startVal + (double)dy * (2.0 / 140.0);
            nv = BalanceClamp(v);
        }
        if (nv != g_encDrag.value) {
            g_encDrag.value = nv;
            ULONGLONG now = GetTickCount64();
            if (now - g_encDrag.lastSend >= 45) {
                g_encDrag.lastSend = now;
                if (g_encDrag.kind == 0) SendGain(g_encDrag.key, (int)nv);
                else SendBalance(g_encDrag.key, nv);
            }
        }
    }
    if (g_drag.active && g_client) {
        float h = g_drag.track.bottom - g_drag.track.top;
        if (h >= 1.0f) {
            double v = (1.0 - (my - g_drag.track.top) / h) * 100.0;
            v = std::max(0.0, std::min(100.0, v));
            v = floor(v + 0.5);
            if (v != g_drag.value) {
                g_drag.value = v;
                ULONGLONG now = GetTickCount64();
                if (now - g_drag.lastSend >= 45) {
                    g_drag.lastSend = now;
                    if (g_drag.master) SendMasterVolume(g_drag.masterIdx, v);
                    else SendInputVolume(g_drag.key, v);
                }
            }
        }
    }
    // перерисовка нужна и без перетаскивания — для подсветки поля фокуса под курсором
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void OnLButtonUp(float, float) {
    if (g_linkForm.open) return;
    if (g_scrollDrag) {
        g_scrollDrag = false;
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
    if (g_encDrag.active) {
        if (g_encDrag.value != g_encDrag.startVal) {
            if (g_encDrag.kind == 0) SendGain(g_encDrag.key, (int)g_encDrag.value);
            else SendBalance(g_encDrag.key, g_encDrag.value);
            g_encOvr.active = true; g_encOvr.kind = g_encDrag.kind; g_encOvr.key = g_encDrag.key;
            g_encOvr.value = g_encDrag.value; g_encOvr.until = GetTickCount64() + 350;
        }
        g_encDrag.active = false;
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
    if (!g_drag.active) return;
    if (g_drag.master) SendMasterVolume(g_drag.masterIdx, g_drag.value);
    else SendInputVolume(g_drag.key, g_drag.value);
    g_drag.active = false;
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// Окно
// ---------------------------------------------------------------------------
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE: {
        UINT nw = LOWORD(lp), nh = HIWORD(lp);
        if (g_rt && nw > 0 && nh > 0) g_rt->Resize(D2D1::SizeU(nw, nh));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (g_drag.active || g_encDrag.active || g_scrollDrag) {
            g_drag.active = false;
            g_encDrag.active = false;
            g_scrollDrag = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_DPICHANGED: {
        UINT newDpi = HIWORD(wp);
        if (newDpi >= 48) g_uiScale = (float)newDpi / 96.0f;
        if (g_rt) g_rt->SetDpi(96.0f * g_uiScale, 96.0f * g_uiScale);
        RECT* sug = (RECT*)lp;
        if (sug) SetWindowPos(hwnd, nullptr, sug->left, sug->top, sug->right - sug->left, sug->bottom - sug->top, SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        Render();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        if (!g_mouseTrack) {
            TRACKMOUSEEVENT tme = {};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            g_mouseTrack = true;
        }
        g_mouseInside = true;
        OnMouseMove((float)(short)LOWORD(lp) / g_uiScale, (float)(short)HIWORD(lp) / g_uiScale);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_mouseTrack = false;
        g_mouseInside = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (g_linkForm.open) {
                float mx = (float)pt.x / g_uiScale, my = (float)pt.y / g_uiScale;
                auto in = [&](const D2D1_RECT_F& r) { return mx >= r.left && mx <= r.right && my >= r.top && my <= r.bottom; };
                LPCWSTR lid = IDC_ARROW;
                for (int i = 0; i < 5; ++i) if (in(g_linkForm.fieldR[i])) { lid = IDC_IBEAM; break; }
                if (lid == IDC_ARROW && (in(g_linkForm.showPassR) || in(g_linkForm.saveR) || in(g_linkForm.cancelR))) lid = IDC_HAND;
                SetCursor(LoadCursorW(nullptr, lid));
                return TRUE;
            }
            Hit h = HitAt((float)pt.x / g_uiScale, (float)pt.y / g_uiScale);
            LPCWSTR id = IDC_ARROW;
            if (h.type == HIT_FADER || h.type == HIT_M_FADER || h.type == HIT_GAIN || h.type == HIT_BALANCE) id = IDC_SIZENS;
            else if (h.type == HIT_NAME_EDIT || h.type == HIT_BUS_LABEL) id = IDC_IBEAM;
            else if (h.type == HIT_SCROLLBAR || h.type == HIT_TAB || h.type == HIT_DEV || h.type == HIT_SITE ||
                     h.type == HIT_MUTE || h.type == HIT_SOLO || h.type == HIT_BUS || h.type == HIT_M_MUTE || h.type == HIT_M_SEND || h.type == HIT_SETUP_TOGGLE || h.type == HIT_SETUP_MONO || h.type == HIT_LINK_OPEN || h.type == HIT_SETUP_THEME || h.type == HIT_SETUP_LANG) id = IDC_HAND;
            SetCursor(LoadCursorW(nullptr, id));
            return TRUE;
        }
        break;
    case WM_CHAR:
        if (g_linkForm.open) {
            wchar_t ch = (wchar_t)wp;
            if (ch >= 32 && ch != 127) {
                int f = g_linkForm.focus;
                std::wstring* s = LinkFieldPtr(g_linkForm, f);
                if (s) {
                    size_t maxLen = (f == 1 || f == 2) ? 5 : (f == 3 ? 64 : 128);
                    bool ok = true;
                    if (f == 1 || f == 2) ok = (ch >= L'0' && ch <= L'9');
                    if (ok && s->size() < maxLen) {
                        s->push_back(ch);
                        g_linkForm.error.clear();
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                }
            }
            return 0;
        }
        if (g_edit.active) {
            wchar_t ch = (wchar_t)wp;
            if (ch >= 32 && ch != 127 && g_edit.text.size() < 64) {
                g_edit.text.push_back(ch);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        break;
    case WM_KEYDOWN: {
        if (g_linkForm.open) {
            LinkFormKeyDown((UINT)wp);
            return 0;
        }
        if (g_edit.active) {
            if (wp == VK_RETURN) { CommitEdit(true); return 0; }
            if (wp == VK_ESCAPE) { CommitEdit(false); return 0; }
            if (wp == VK_BACK) {
                if (!g_edit.text.empty()) { g_edit.text.pop_back(); InvalidateRect(hwnd, nullptr, FALSE); }
                return 0;
            }
            return 0;
        }
        if (g_activeTab == 7) {
            bool ch = false;
            if (wp == VK_UP) { g_setupScrollY -= 80.0f; ch = true; }
            else if (wp == VK_DOWN) { g_setupScrollY += 80.0f; ch = true; }
            else if (wp == VK_PRIOR) { g_setupScrollY -= 520.0f; ch = true; }
            else if (wp == VK_NEXT) { g_setupScrollY += 520.0f; ch = true; }
            else if (wp == VK_HOME) { g_setupScrollY = 0.0f; ch = true; }
            else if (wp == VK_END) { g_setupScrollY = 100000.0f; ch = true; }
            if (ch) {
                if (g_setupScrollY < 0.0f) g_setupScrollY = 0.0f;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        float step = 103.0f;
        bool changed = false;
        if (wp == VK_LEFT) { g_scrollX -= step; changed = true; }
        else if (wp == VK_RIGHT) { g_scrollX += step; changed = true; }
        else if (wp == VK_HOME) { g_scrollX = 0.0f; changed = true; }
        else if (wp == VK_END) { g_scrollX = g_scrollMax; changed = true; }
        else if (wp == VK_PRIOR) { g_scrollX -= 600.0f; changed = true; }
        else if (wp == VK_NEXT) { g_scrollX += 600.0f; changed = true; }
        if (changed) {
            if (g_scrollX < 0.0f) g_scrollX = 0.0f;
            if (g_scrollX > g_scrollMax) g_scrollX = g_scrollMax;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;
    }
    case WM_LBUTTONDOWN:
        SetCapture(hwnd);
        OnLButtonDown((float)(short)LOWORD(lp) / g_uiScale, (float)(short)HIWORD(lp) / g_uiScale);
        return 0;
    case WM_LBUTTONUP:
        OnLButtonUp((float)(short)LOWORD(lp) / g_uiScale, (float)(short)HIWORD(lp) / g_uiScale);
        ReleaseCapture();
        return 0;
    case WM_MOUSEWHEEL: {
        if (g_linkForm.open) return 0;
        if (g_edit.active) return 0;
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        ScreenToClient(hwnd, &pt);
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        int notches = delta / WHEEL_DELTA;
        if (notches == 0) notches = (delta > 0 ? 1 : -1);
        bool shift = (LOWORD(wp) & MK_SHIFT) != 0;
        if (g_activeTab == 7) {
            g_setupScrollY -= (float)notches * 80.0f;
            if (g_setupScrollY < 0.0f) g_setupScrollY = 0.0f;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        Hit h = HitAt((float)pt.x / g_uiScale, (float)pt.y / g_uiScale);
        bool handled = false;
        if (!shift && g_client && (h.type == HIT_GAIN || h.type == HIT_BALANCE)) {
            Snapshot snap = g_client->GetSnapshot();
            const InputState* in = FindInputByKey(snap, h.key);
            if (in) {
                handled = true;
                ULONGLONG now = GetTickCount64();
                int kind = (h.type == HIT_GAIN) ? 0 : 1;
                if (kind == 0) {
                    int cur = GainInt(in->gainDb);
                    if (g_encOvr.active && g_encOvr.kind == 0 && g_encOvr.key == in->key && now <= g_encOvr.until) cur = (int)floor(g_encOvr.value + 0.5);
                    int nv = std::max(0, std::min(24, cur + notches));
                    if (nv != cur) {
                        g_encOvr.active = true; g_encOvr.kind = 0; g_encOvr.key = in->key;
                        g_encOvr.value = nv; g_encOvr.until = now + 350;
                        SendGain(in->key, nv);
                    }
                } else {
                    double cur = BalanceClamp(in->balance);
                    if (g_encOvr.active && g_encOvr.kind == 1 && g_encOvr.key == in->key && now <= g_encOvr.until) cur = g_encOvr.value;
                    double nv = BalanceClamp(cur + (double)notches * 0.05);
                    if (fabs(nv - cur) > 1e-6) {
                        g_encOvr.active = true; g_encOvr.kind = 1; g_encOvr.key = in->key;
                        g_encOvr.value = nv; g_encOvr.until = now + 350;
                        SendBalance(in->key, nv);
                    }
                }
            }
        }
        if (!handled && !shift && g_client && (h.type == HIT_FADER || h.type == HIT_M_FADER)) {
            Snapshot snap = g_client->GetSnapshot();
            ULONGLONG now = GetTickCount64();
            if (h.type == HIT_FADER) {
                const InputState* in = FindInputByKey(snap, h.key);
                if (in) {
                    handled = true;
                    double cur = in->uiVolume;
                    if (g_wheel.active && !g_wheel.master && g_wheel.key == in->key && now <= g_wheel.until) cur = g_wheel.value;
                    double nv = std::max(0.0, std::min(100.0, floor(cur + 0.5) + notches));
                    if (nv != cur) {
                        g_wheel.active = true; g_wheel.master = false; g_wheel.key = in->key;
                        g_wheel.value = nv; g_wheel.until = now + 350;
                        SendInputVolume(in->key, nv);
                    }
                }
            } else {
                int mi = h.index;
                const BusState& b = (mi < 0) ? snap.master : snap.buses[mi];
                handled = true;
                double cur = b.uiVolume;
                if (g_wheel.active && g_wheel.master && g_wheel.masterIdx == mi && now <= g_wheel.until) cur = g_wheel.value;
                double nv = std::max(0.0, std::min(100.0, floor(cur + 0.5) + notches));
                if (nv != cur) {
                    g_wheel.active = true; g_wheel.master = true; g_wheel.masterIdx = mi;
                    g_wheel.value = nv; g_wheel.until = now + 350;
                    SendMasterVolume(mi, nv);
                }
            }
        }
        if (!handled) {
            g_scrollX -= (float)notches * 110.0f;
            if (g_scrollX < 0.0f) g_scrollX = 0.0f;
            if (g_scrollX > g_scrollMax) g_scrollX = g_scrollMax;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lp;
        mmi->ptMinTrackSize.x = (LONG)(1180 * g_uiScale);
        mmi->ptMinTrackSize.y = (LONG)(760 * g_uiScale);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nShow) {
    // Один экземпляр на сессию Windows: второй запуск будит уже открытое окно
    HANDLE singleMutex = CreateMutexW(nullptr, TRUE, APP_MUTEX_NAME);
    if (singleMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(singleMutex);
        HWND existing = FindWindowW(kWndClass, nullptr);
        if (existing) {
            if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        return 0;
    }
    // DPI awareness (per-monitor v2); интерфейс рисуем в DIP, RT масштабируется DPI
    typedef BOOL (WINAPI *PFN_SetProcessDpiAwarenessContext)(HANDLE);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto fn = (PFN_SetProcessDpiAwarenessContext)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (fn) fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        else SetProcessDPIAware();
    }
    {
        float sc = 1.0f;
        typedef UINT (WINAPI *PFN_GetDpiForSystem)();
        if (user32) {
            auto gdfs = (PFN_GetDpiForSystem)GetProcAddress(user32, "GetDpiForSystem");
            if (gdfs) {
                UINT dpi = gdfs();
                if (dpi >= 48) sc = (float)dpi / 96.0f;
            } else {
                HDC hdc = GetDC(nullptr);
                int dpi = GetDeviceCaps(hdc, LOGPIXELSX);
                ReleaseDC(nullptr, hdc);
                if (dpi >= 48) sc = (float)dpi / 96.0f;
            }
        }
        g_uiScale = sc;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    LoadConfig(g_cfg);
    Log(L"=== %ls %ls запущен ===", APP_NAME, APP_VERSION);
    Log(L"Конфиг: %ls; vMix %ls:%d (HTTP), %d (TCP); логин: %ls; пароль: %ls",
        g_cfg.configPath.c_str(), g_cfg.host.c_str(), g_cfg.httpPort, g_cfg.tcpPort,
        g_cfg.login.c_str(), g_cfg.password.empty() ? L"(пусто)" : L"(задан)");
    std::wstring statePath = g_cfg.exeDir + L"\\" APP_DATA_PREFIX L".state";
    g_state.path = statePath;
    DeleteFileW((statePath + L".tmp").c_str()); // остаток от прерванной записи
    bool stateExisted = LoadAppState(g_state, statePath);
    Log(L"Состояние: %ls (%ls, записей: %zu)", g_state.path.c_str(),
        stateExisted ? L"загружено" : L"новый файл", g_state.inputs.size());
    g_themeLight = (g_state.theme == L"light");
    LocInit(g_cfg.exeDir, g_state.lang);
    if (g_state.lang != LocCurrentId()) g_state.lang = LocCurrentId();
    Log(L"UI: тема=%ls, язык=%ls", g_state.theme.c_str(), g_state.lang.c_str());

    if (!CreateResources()) {
        MessageBoxW(nullptr, Tr(L"err.d2d").c_str(), kAppTitle, MB_ICONERROR);
        CoUninitialize();
        if (singleMutex) CloseHandle(singleMutex);
        return 1;
    }

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = kWndClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    HBRUSH bgBrush = CreateSolidBrush(RGB(11, 16, 22));
    wc.hbrBackground = bgBrush;
    RegisterClassW(&wc);

    // стартовый размер 1600×930 DIP, но не больше рабочей области монитора
    int clientW = (int)(1600.0f * g_uiScale + 0.5f);
    int clientH = (int)(930.0f * g_uiScale + 0.5f);
    RECT wa = {};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
        int maxW = (int)(wa.right - wa.left) - 40;
        int maxH = (int)(wa.bottom - wa.top) - 80;
        if (maxW > 400 && clientW > maxW) clientW = maxW;
        if (maxH > 300 && clientH > maxH) clientH = maxH;
    }
    RECT wr = { 0, 0, clientW, clientH };
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    std::wstring winTitle = std::wstring(APP_NAME) + L" " + APP_VERSION;
    g_hwnd = CreateWindowExW(0, kWndClass, winTitle.c_str(), WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
                             nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) {
        MessageBoxW(nullptr, Tr(L"err.window").c_str(), kAppTitle, MB_ICONERROR);
        UnregisterClassW(kWndClass, hInst);
        DeleteObject(bgBrush);
        CoUninitialize();
        if (singleMutex) CloseHandle(singleMutex);
        return 1;
    }
    if (user32) {
        typedef UINT (WINAPI *PFN_GetDpiForWindow)(HWND);
        auto gdfw = (PFN_GetDpiForWindow)GetProcAddress(user32, "GetDpiForWindow");
        if (gdfw) {
            UINT dpi = gdfw(g_hwnd);
            if (dpi >= 48) g_uiScale = (float)dpi / 96.0f;
        }
    }
    Log(L"DPI: %.0f%% (scale %.2f), окно %dx%d физ. пикс.", g_uiScale * 100.0f, g_uiScale, wr.right - wr.left, wr.bottom - wr.top);

    VmixClient client;
    g_client = &client;
    client.Start();
    SetTimer(g_hwnd, 1, 50, nullptr);
    ShowWindow(g_hwnd, nShow);
    UpdateWindow(g_hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    client.Stop();
    g_client = nullptr;
    Log(L"=== VMixAudioConsole завершён ===");
    DiscardRenderTarget();
    SafeRelease(g_d2d);
    SafeRelease(g_dw);
    SafeRelease(g_fTiny); SafeRelease(g_fTinyB); SafeRelease(g_fSmall); SafeRelease(g_fSmallB);
    SafeRelease(g_fMed); SafeRelease(g_fName); SafeRelease(g_fBig); SafeRelease(g_fHead); SafeRelease(g_fTile); SafeRelease(g_fEdit); SafeRelease(g_fHdr);
    UnregisterClassW(kWndClass, hInst);
    DeleteObject(bgBrush);
    if (singleMutex) CloseHandle(singleMutex);
    CoUninitialize();
    return 0;
}
