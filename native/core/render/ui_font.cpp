#include "render/ui_font.h"

#include "log.h"
#include "win32_path.h"

#include <windows.h>

#include <winrt/base.h>

#include <algorithm>
#include <mutex>

namespace atrium {

namespace {

struct Face {
    winrt::com_ptr<IDWriteFontCollection> collection; // null: the system's fonts
    winrt::com_ptr<IDWriteTypography> tabular;
};

std::once_flag g_faceOnce;
Face g_face;

const Face& TheFace()
{
    std::call_once(g_faceOnce, [] {
        wchar_t exe[MAX_PATH * 2] = {};
        GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
        std::wstring base = exe;
        base = base.substr(0, base.find_last_of(L'\\') + 1);
        // The package keeps one copy, with the settings app; a development build has its own.
        std::wstring dir;
        for (const wchar_t* sub : {L"Settings\\Fonts\\", L"Fonts\\"})
            if (GetFileAttributesW((base + sub + L"MiSans-Medium.otf").c_str()) != INVALID_FILE_ATTRIBUTES) {
                dir = base + sub;
                break;
            }
        if (dir.empty()) {
            Log(L"font: no MiSans next to the core, using Segoe UI");
            return;
        }
        winrt::com_ptr<IDWriteFactory5> dw;
        winrt::com_ptr<IDWriteFontSetBuilder1> builder;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5), reinterpret_cast<IUnknown**>(dw.put()))) ||
            FAILED(dw->CreateFontSetBuilder(builder.put())))
            return;
        for (const wchar_t* name : {L"MiSans-Medium.otf", L"MiSans-Demibold.otf", L"MiSans-Semibold.otf"}) {
            winrt::com_ptr<IDWriteFontFile> file;
            if (FAILED(dw->CreateFontFileReference((dir + name).c_str(), nullptr, file.put())) || FAILED(builder->AddFontFile(file.get()))) {
                Log(L"font: %s unreadable in %s, using Segoe UI", name, dir.c_str());
                return;
            }
        }
        winrt::com_ptr<IDWriteFontSet> set;
        winrt::com_ptr<IDWriteFontCollection1> collection;
        if (FAILED(builder->CreateFontSet(set.put())) || FAILED(dw->CreateFontCollectionFromFontSet(set.get(), collection.put())))
            return;
        UINT32 index = 0;
        BOOL exists = FALSE;
        collection->FindFamilyName(L"MiSans", &index, &exists);
        if (!exists)
            return;
        winrt::com_ptr<IDWriteTypography> tabular;
        if (SUCCEEDED(dw->CreateTypography(tabular.put())))
            tabular->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
        g_face.collection = collection;
        g_face.tabular = tabular;
        Log(L"font: MiSans");
    });
    return g_face;
}

} // namespace

void ShutdownUiFont()
{
    g_face.collection = nullptr;
    g_face.tabular = nullptr;
}

HRESULT UiTextFormat(IDWriteFactory* dw, float px, DWRITE_FONT_WEIGHT weight, IDWriteTextFormat** out)
{
    if (!dw || !out)
        return E_POINTER;
    const Face& face = TheFace();
    if (!face.collection)
        return dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"", out);
    DWRITE_FONT_WEIGHT w = weight <= DWRITE_FONT_WEIGHT_NORMAL ? DWRITE_FONT_WEIGHT(380) :
                           weight <= DWRITE_FONT_WEIGHT_MEDIUM ? DWRITE_FONT_WEIGHT(450) :
                                                                 DWRITE_FONT_WEIGHT(520);
    return dw->CreateTextFormat(L"MiSans", face.collection.get(), w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"zh-cn", out);
}

HRESULT UiTextLayout(IDWriteFactory* dw, const std::wstring& s, IDWriteTextFormat* f, float width, float height, IDWriteTextLayout** out)
{
    if (!dw || !f || !out)
        return E_POINTER;
    const Face& face = TheFace();
    const bool hasIsolate = face.collection && std::ranges::any_of(s, [](wchar_t ch) { return ch >= 0x2060 && ch <= 0x2069; });
    const std::wstring stripped = hasIsolate ? StripInvisibleUiChars(s) : std::wstring{};
    const std::wstring& rendered = hasIsolate ? stripped : s;
    HRESULT hr = dw->CreateTextLayout(rendered.c_str(), UINT32(rendered.size()), f, width, height, out);
    if (SUCCEEDED(hr) && face.tabular)
        (*out)->SetTypography(face.tabular.get(), {0, UINT32(rendered.size())});
    return hr;
}

float MeasureUiText(IDWriteFactory* dw, const std::wstring& s, float px, DWRITE_FONT_WEIGHT weight)
{
    if (!dw)
        return px * float(s.size()) * 0.6f;
    winrt::com_ptr<IDWriteTextFormat> f;
    winrt::com_ptr<IDWriteTextLayout> layout;
    if (FAILED(UiTextFormat(dw, px, weight, f.put())) || FAILED(UiTextLayout(dw, s, f.get(), 100000, 1000, layout.put())))
        return px * float(s.size()) * 0.6f;
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

void DrawUiText(ID2D1RenderTarget* rt, IDWriteFactory* dw, const std::wstring& s, IDWriteTextFormat* f, D2D1_RECT_F r, ID2D1Brush* b,
                D2D1_DRAW_TEXT_OPTIONS options)
{
    if (!rt || !dw || !f || !b)
        return;
    const Face& face = TheFace();
    const bool hasIsolate = face.collection && std::ranges::any_of(s, [](wchar_t ch) { return ch >= 0x2060 && ch <= 0x2069; });
    const std::wstring stripped = hasIsolate ? StripInvisibleUiChars(s) : std::wstring{};
    const std::wstring& rendered = hasIsolate ? stripped : s;
    bool digits = std::ranges::any_of(rendered, [](wchar_t c) { return c >= L'0' && c <= L'9'; });
    winrt::com_ptr<IDWriteTextLayout> layout;
    if (!digits || !face.tabular || FAILED(UiTextLayout(dw, rendered, f, r.right - r.left, r.bottom - r.top, layout.put()))) {
        rt->DrawText(rendered.c_str(), UINT32(rendered.size()), f, r, b, options);
        return;
    }
    const bool clip = (options & D2D1_DRAW_TEXT_OPTIONS_CLIP) != 0;
    if (clip)
        rt->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt->DrawTextLayout(D2D1::Point2F(r.left, r.top), layout.get(), b, options);
    if (clip)
        rt->PopAxisAlignedClip();
}

} // namespace atrium
