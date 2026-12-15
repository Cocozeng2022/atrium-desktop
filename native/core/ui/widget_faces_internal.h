// Shared internal palette and weather face entry points between widget_faces.cpp and widget_weather_face.cpp.
#pragma once

#include "ui/kit.h"
#include "ui/widget_faces.h"

#include <utility>

namespace atrium {

// What the weather's symbols are drawn over: light ink (clear glass, a sky), dark ink (bright
// glass: grey clouds, a gold moon), or the dimmed glass, where everything is white.
enum class WidgetInk { Light, Dark, Mono };

// The colours of a widget: its ink, and macOS's accents.
struct WidgetPal {
    D2D1_COLOR_F text, sub, faint, face, red, orange, green, track, blue; // blue: the calendar's accent
    D2D1_COLOR_F onAccent;  // ink on an accent's disc (today, a done reminder)
    D2D1_COLOR_F nightFace; // the world clock's faces where it is night
    WidgetInk icon;
};

inline D2D1_COLOR_F WidgetRgba(uint32_t rgb, float a) { return D2D1::ColorF(rgb, a); }
inline D2D1_COLOR_F WidgetAlpha(D2D1_COLOR_F c, float a) { return D2D1::ColorF(c.r, c.g, c.b, c.a * a); }

inline Theme WidgetTheme(const WidgetPal& p)
{
    Theme t = Theme::For(p.icon == WidgetInk::Dark);
    t.text = p.text;
    t.subtext = p.sub;
    t.faint = p.faint;
    t.track = p.track;
    t.accent = p.blue;
    t.accentText = p.onAccent;
    return t;
}

void PaintWeatherFace(Canvas& c, WidgetSize size, const WidgetWorld& world, const WidgetPal& p, float fw, float fh);
void PaintMusicFace(Canvas& c, WidgetSize size, const WidgetWorld& world, const WidgetPal& p, float fw, float fh, std::vector<WidgetHit>& hits);
void PaintShelfFace(Canvas& c, WidgetKind kind, WidgetSize size, WidgetContent& content, const WidgetWorld& world, const WidgetPal& p, float fw, float fh,
                    std::vector<WidgetHit>& hits);
std::pair<uint32_t, uint32_t> WeatherSkyFace(const Weather& w);

} // namespace atrium
