#include "ui/control_center.h"

#include "bar_edge.h"
#include "fusion.h"
#include "peripheral.h"
#include "localization.h"
#include "render/wifi_glyph.h"
#include "ui/control_layout.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace atrium {

namespace {

using control::kGap;
using control::kPad;
using control::kRowH;
using control::kTopH;
using control::kW;

D2D1_COLOR_F Alpha(D2D1_COLOR_F c, float a) { return D2D1::ColorF(c.r, c.g, c.b, c.a * a); }

// Draw the DawnUI-inspired 12-part dial as round-ended chords. The last
// segment can be partially lit. A missing reading has no live segments.
void DeviceDial(Canvas& c, float cx, float cy, float radius, float percent, D2D1_COLOR_F ink, D2D1_COLOR_F off)
{
    constexpr float turn = std::numbers::pi_v<float> / 180.f;
    constexpr float size = 18.f;
    for (int i = 0; i < 12; ++i) {
        const float angle = (-84.f + 30.f * i) * turn;
        const float x = cx + radius * std::cos(angle), y = cy + radius * std::sin(angle);
        const float dx = cx + radius * std::cos(angle + size * turn) - x;
        const float dy = cy + radius * std::sin(angle + size * turn) - y;
        const float fill = std::clamp(percent * 0.12f - i, 0.f, 1.f);
        if (fill < 1) c.Capsule(x, y, x + dx, y + dy, off, 2.3f);
        if (fill > 0) c.Capsule(x, y, x + dx * fill, y + dy * fill, ink, 2.3f);
    }
}

void VolumeMeter(Canvas& c, const Theme& t, D2D1_RECT_F r, int level, bool muted, float hover)
{
    const float h = r.bottom - r.top;
    const auto meter = fusion_meter(r.left, r.right, r.top + h * .5f, h, level);
    for (const auto& bar : meter.bars) {
        const float w = std::min(bar.right - bar.left, bar.bottom - bar.top);
        if (w <= 0) continue;
        const float x = (bar.left + bar.right) * 0.5f;
        const auto ink = bar.fill > 0 && !muted ? Alpha(t.accent, .5f + .5f * bar.fill)
            : Alpha(t.text, (bar.fill > 0 ? .30f : .12f) + .06f * hover);
        c.Capsule(x, bar.top + w * .5f, x, bar.bottom - w * .5f, ink, w);
    }
}

// Signal as the bar's three-step Wi-Fi symbol, in the 18 DIP from x.
void Bars(Canvas& c, float x, float cy, int signal, D2D1_COLOR_F ink) { c.WifiFan(x + 8, cy, 12, WifiSteps(signal), ink); }

// Win+P's pictures: two screens, which of them shows the desktop and how.
void ModePicture(Canvas& c, ProjectionMode m, float cx, float cy, D2D1_COLOR_F ink)
{
    const float sw = 17, sh = 12, gap = m == ProjectionMode::Extend ? 0.f : 5.f;
    const D2D1_RECT_F a = D2D1::RectF(cx - gap / 2 - sw, cy - sh / 2, cx - gap / 2, cy + sh / 2);
    const D2D1_RECT_F b = D2D1::RectF(cx + gap / 2, cy - sh / 2, cx + gap / 2 + sw, cy + sh / 2);
    const D2D1_COLOR_F off = Alpha(ink, 0.35f);
    switch (m) {
    case ProjectionMode::Internal:
        c.Fill(a, 2.5f, ink);
        c.Stroke(b, 2.5f, off, 1.2f);
        break;
    case ProjectionMode::External:
        c.Stroke(a, 2.5f, off, 1.2f);
        c.Fill(b, 2.5f, ink);
        break;
    case ProjectionMode::Clone:
        c.Fill(a, 2.5f, ink);
        c.Fill(b, 2.5f, ink);
        break;
    default: // extend: one desktop over both
        c.Fill(D2D1::RectF(a.left - 3, a.top, b.right + 3, b.bottom), 2.5f, ink);
        break;
    }
}

} // namespace

float ControlCenter::Hover(Canvas& c, const std::wstring& id, bool on)
{
    auto& f = hoverAnim_[id];
    const float v = f.Step(on, c.now);
    if (f.moving)
        c.Continue();
    return v;
}

void ControlCenter::PaintPage(Canvas& c, const Theme& t, Page page)
{
    if (page == Page::Main) {
        PaintMain(c, t);
        return;
    }
    const D2D1_RECT_F card = D2D1::RectF(0, 0, kW, HeightOf(page));
    if (c.panel)
        c.Fill(card, radius_, t.panel);
    if (page == Page::Wifi)
        PaintWifi(c, t, card);
    else if (page == Page::Bluetooth)
        PaintBluetooth(c, t, card);
    else if (page == Page::Sound) {
        // Opaque surfaces don't share the wallpaper's contrast map.
        const bool opaque = Devices().mode || c.panel;
        decltype(c.ink.dark) saved;
        if (opaque) saved.swap(c.ink.dark);
        PaintSound(c, t, card);
        if (opaque) saved.swap(c.ink.dark);
    }
    else
        PaintCast(c, t, card);
}

std::vector<ShapeDip> ControlCenter::BuildMorphShapes(D2D1_RECT_F card, float e) const
{
    // One piece of glass melting from the main page's pieces (k 0) into the card (k 1): the gaps close,
    // inner corners square up, outer corners round into the card's, and a smooth union bridges the gaps.
    const float k = fromPage_ == Page::Main ? e : 1 - e;
    const float mainH = MainHeight(), sy = shownH_ / mainH, g = kGap / 2 * k;
    ShapeDip m{card, radius_};
    m.melt = 22 * std::sin(std::numbers::pi_v<float> * k);
    m.partMix = k * k * (3 - 2 * k); // the seams fade as the parts become the card
    for (const ShapeDip& piece : MainShapes()) {
        const D2D1_RECT_F r = piece.rect;
        const bool atL = r.left<0.5f, atT = r.top<0.5f, atR = r.right> kW - 0.5f, atB = r.bottom> mainH - 0.5f;
        const float ql = atL ? r.left : r.left - g, qt = card.top + (atT ? r.top : r.top - g) * sy;
        const float qr = atR ? r.right : r.right + g, qb = card.top + (atB ? r.bottom : r.bottom + g) * sy;
        const D2D1_RECT_F q = D2D1::RectF(ql, qt, qr, qb);
        auto corner = [&](bool outer) { return piece.radius + ((outer ? radius_ : 0.f) - piece.radius) * k; };
        m.parts.push_back({q, {corner(atL && atT), corner(atR && atT), corner(atR && atB), corner(atL && atB)}});
    }
    return {std::move(m)};
}

// The glass stands on the window's bottom; its height glides to the page's.
// Between the main page and another, the main page's pieces of glass melt
// into one (or come out of it) while one page fades into the other.
void ControlCenter::Paint(Canvas& c)
{
    const Theme& t = c.theme;
    const float winH = winH_ = WinH(c.scale);
    const float target = HeightOf(page_);
    if (target != std::min(toH_, winH)) {
        fromH_ = std::min(shownH_, winH);
        toH_ = target;
        heightMs_ = c.now;
    }
    const float he = !Devices().reduce && heightMs_ > 0 ? motion::EaseOut(float((c.now - heightMs_) / kPageMs)) : 1.f;
    shownH_ = std::min(fromH_ + (toH_ - fromH_) * he, winH);
    const float e = pageDir_ ? motion::EaseOut(float((c.now - pageMs_) / kPageMs)) : 1.f;
    if (he < 1 || e < 1)
        c.Continue();
    const bool morph = e < 1 && fromPage_ != page_ && (fromPage_ == Page::Main || page_ == Page::Main);
    const D2D1_RECT_F card = EdgeOf(bar_) == BarEdge::Top ? D2D1::RectF(0, 0, kW, shownH_) : D2D1::RectF(0, winH - shownH_, kW, winH);
    cardTop_ = card.top;

    std::vector<ShapeDip> shapes;
    if (morph) {
        shapes = BuildMorphShapes(card, e);
    } else if (page_ == Page::Main) {
        for (ShapeDip piece : MainShapes()) {
            piece.rect.top += card.top;
            piece.rect.bottom += card.top;
            shapes.push_back(piece);
        }
    } else {
        shapes.push_back({card, radius_});
    }

    // The content hangs from the glass's top, clipped to it while it changes size.
    c.Clip(card);
    if (morph) {
        // The old page goes quickly; the new one comes once it has.
        c.BeginGroup(1 - motion::EaseOut(std::min(1.f, e / 0.4f)), 1, kW / 2, card.top, -float(pageDir_) * 18 * e, card.top);
        PaintPage(c, t, fromPage_);
        c.EndGroup();
    }
    hits_.clear();
    const float in = morph ? motion::EaseOut(std::clamp((e - 0.18f) / 0.82f, 0.f, 1.f)) : e;
    c.BeginGroup(in, 1, kW / 2, card.top, float(pageDir_) * 18 * (1 - e), card.top);
    PaintPage(c, t, page_);
    c.EndGroup();
    c.Unclip();
    surface_.SetShapes(shapes, he < 1 || e < 1);

    // At rest, clicks outside the glass reach what is under it.
    surface_.SetRegion(he >= 1 && e >= 1 ? card : D2D1_RECT_F{});
}

void ControlCenter::Switch(Canvas& c, const Theme& t, D2D1_RECT_F r, bool on, float hv)
{
    const float hh = (r.bottom - r.top) / 2;
    c.Fill(r, hh, on ? t.accent : Alpha(t.text, 0.22f + 0.08f * hv));
    const float x = on ? r.right - hh : r.left + hh, cy = (r.top + r.bottom) / 2;
    c.Circle(x, cy + 0.5f, hh - 2, D2D1::ColorF(0, 0, 0, 0.12f));
    c.Circle(x, cy, hh - 2.5f, D2D1::ColorF(1, 1, 1, 0.98f));
}

void ControlCenter::PaintMainConnections(Canvas& c, const Theme& t, D2D1_RECT_F conn, float modR)
{
    auto row = [&](int i, const std::wstring& id, const wchar_t* glyph, const std::wstring& title, const std::wstring& sub, bool on, bool avail) {
        // The row's plate sits 6 DIP in from every side of the module it borders, concentric with its corners;
        // the two plates sit 4 DIP apart.
        constexpr float kInset = 6, kBetween = 4;
        const float rh = (kTopH - 2 * kInset - kBetween) / 2, y0 = conn.top + kInset + float(i) * (rh + kBetween), cy = y0 + rh / 2;
        const std::wstring page = id + L"-page";
        const D2D1_RECT_F text = D2D1::RectF(conn.left + kInset, y0, conn.right - kInset, y0 + rh);
        const float th = Hover(c, page, hover_ == page);
        if (th > 0.001f || pressed_ == page)
            c.Fill(text, std::max(modR - kInset, 4.f), pressed_ == page ? t.press : Alpha(t.hover, th));
        hits_.push_back({text, page});
        const D2D1_RECT_F disc = D2D1::RectF(conn.left + 14, cy - 18, conn.left + 50, cy + 18);
        const float dh = Hover(c, id, hover_ == id);
        c.Circle((disc.left + disc.right) / 2, cy, 18, on ? t.accent : Alpha(t.text, 0.16f + 0.08f * dh));
        const bool halo = c.halo;
        c.halo = false;
        const D2D1_COLOR_F mark = on ? D2D1::ColorF(1, 1, 1, 0.98f) : avail ? t.text : t.faint;
        if (id == L"wifi")
            c.WifiFan((disc.left + disc.right) / 2, cy, 13, 3, mark);
        else
            c.Glyph(glyph, disc, 15, mark);
        c.halo = halo;
        if (avail)
            hits_.push_back({disc, id});
        c.Text(title, D2D1::RectF(disc.right + 10, cy - 18, conn.right - 10, cy), 13.5f, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(sub, D2D1::RectF(disc.right + 10, cy, conn.right - 10, cy + 18), 11.5f, t.subtext);
    };
    const std::wstring wifiSub = WifiTileSubtitle(status_, radiosRead_, radios_.wifiPresent, radios_.wifiOn, private_);
    const bool wifiOn = radiosRead_ ? radios_.wifiOn : status_.wifi && status_.connected;
    row(0, L"wifi", L"\uE701", L"Wi-Fi", wifiSub, wifiOn, !radiosRead_ || radios_.wifiPresent);
    const int connected = int(std::count_if(devices_.begin(), devices_.end(), [](const BluetoothDevice& d) { return d.connected; }));
    const std::wstring btSub = !radiosRead_       ? L"…" :
                               !radios_.btPresent ? Tr(L"Unavailable") :
                               !radios_.btOn      ? Tr(L"Off") :
                               connected          ? TrFormat(L"%d devices connected", connected) :
                                                    Tr(L"On");
    row(1, L"bt", L"\uE702", Tr(L"Bluetooth"), btSub, radios_.btOn, radios_.btPresent);
}

void ControlCenter::PaintMainBattery(Canvas& c, const Theme& t, D2D1_RECT_F batt, float modR)
{
    const float bh = Hover(c, L"battery", hover_ == L"battery");
    if (bh > 0.001f || pressed_ == L"battery")
        c.Fill(batt, modR, pressed_ == L"battery" ? t.press : Alpha(t.hover, bh));
    const float cx = batt.left + 32, cy = (batt.top + batt.bottom) / 2;
    if (status_.battery) {
        const int pct = std::clamp(status_.batteryPercent, 0, 100);
        const D2D1_COLOR_F level = status_.charging ? D2D1::ColorF(0x30D158) : pct <= 20 ? D2D1::ColorF(0xFF453A) : t.text;
        c.Arc(cx, cy, 15, -90, 270, Alpha(t.text, 0.18f), 4);
        c.Arc(cx, cy, 15, -90, -90 + 360.f * float(pct) / 100.f, level, 4);
        if (status_.charging)
            c.Glyph(L"\uE945", D2D1::RectF(cx - 12, cy - 12, cx + 12, cy + 12), 11, t.text);
        const std::wstring state = status_.charging            ? (pct >= 100 ? Tr(L"Fully charged") : Tr(L"Charging")) :
                                   status_.batteryMinutes >= 0 ? (status_.batteryMinutes >= 60 ? TrFormat(L"%d hours left", status_.batteryMinutes / 60) :
                                                                                                 TrFormat(L"%d minutes left", status_.batteryMinutes)) :
                                                                 std::wstring(Tr(L"On battery"));
        c.Text(std::to_wstring(pct) + L"%", D2D1::RectF(cx + 24, cy - 18, batt.right - 8, cy + 1), 15, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(state, D2D1::RectF(cx + 24, cy + 1, batt.right - 8, cy + 18), 11.5f, t.subtext);
    } else {
        c.Circle(cx, cy, 16, Alpha(t.text, 0.16f));
        c.Glyph(L"\uE945", D2D1::RectF(cx - 14, cy - 14, cx + 14, cy + 14), 13, t.text);
        c.Text(Tr(L"Power"), D2D1::RectF(cx + 24, cy - 18, batt.right - 8, cy + 1), 13.5f, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(Tr(L"Plugged in"), D2D1::RectF(cx + 24, cy + 1, batt.right - 8, cy + 18), 11.5f, t.subtext);
    }
    hits_.push_back({batt, L"battery"});
}

void ControlCenter::PaintMainCast(Canvas& c, const Theme& t, D2D1_RECT_F cast, float modR)
{
    const float ch = Hover(c, L"cast", hover_ == L"cast");
    if (ch > 0.001f || pressed_ == L"cast")
        c.Fill(cast, modR, pressed_ == L"cast" ? t.press : Alpha(t.hover, ch));
    const float cx = cast.left + 32, cy = (cast.top + cast.bottom) / 2;
    c.Circle(cx, cy, 16, Alpha(t.text, 0.16f));
    c.Glyph(L"\uE7F4", D2D1::RectF(cx - 14, cy - 14, cx + 14, cy + 14), 13, t.text);
    c.Text(Tr(L"Cast"), D2D1::RectF(cx + 24, cy - 18, cast.right - 8, cy + 1), 13.5f, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Text(projecting_.empty() ? Tr(L"Wireless display") : Tr(L"Connected"), D2D1::RectF(cx + 24, cy + 1, cast.right - 8, cy + 18), 11.5f,
           projecting_.empty() ? t.subtext : t.accent);
    hits_.push_back({cast, L"cast"});
}

void ControlCenter::PaintMain(Canvas& c, const Theme& t)
{
    const float colW = (kW - kGap) / 2;
    const D2D1_RECT_F conn = D2D1::RectF(0, 0, colW, kTopH);
    const D2D1_RECT_F batt = D2D1::RectF(colW + kGap, 0, kW, (kTopH - kGap) / 2);
    const D2D1_RECT_F cast = D2D1::RectF(colW + kGap, batt.bottom + kGap, kW, kTopH);
    float y = kTopH + kGap + ModulesHeight();
    const D2D1_RECT_F bright = D2D1::RectF(0, y, kW, y + kSliderH);
    y = bright.bottom + kGap;
    const D2D1_RECT_F sound = D2D1::RectF(0, y, kW, y + kSliderH);
    const float modR = std::min(radius_, 22.f);
    if (c.panel)
        for (const ShapeDip& s : MainShapes())
            c.Fill(s.rect, s.radius, t.panel);

    PaintMainConnections(c, t, conn, modR);
    PaintMainBattery(c, t, batt, modR);
    PaintMainCast(c, t, cast, modR);
    PaintModules(c, t);

    const std::wstring brightText = CanSetBrightness() ? std::to_wstring(brightness_) + L"%" : brightness_ == -1 ? Tr(L"Not adjustable") : std::wstring();
    PaintSlider(c, t, bright, L"bright", Tr(L"Displays"), L"\uE706", std::max(brightness_, 0), false, brightText, brightTrack_, CanSetBrightness());
    const std::wstring level = !status_.audio ? Tr(L"No output device") : status_.muted ? Tr(L"Muted") : std::to_wstring(status_.volume) + L"%";
    const wchar_t* g = !status_.audio || status_.muted ? L"\uE74F" : status_.volume < 34 ? L"\uE993" : status_.volume < 67 ? L"\uE994" : L"\uE995";
    PaintSlider(c, t, sound, L"slider", Tr(L"Sound"), g, status_.audio ? status_.volume : 0, status_.muted, level, volumeTrack_);
}

void ControlCenter::PaintSlider(Canvas& c, const Theme& t, D2D1_RECT_F card, const std::wstring& id, const std::wstring& title, const std::wstring& glyph,
                                int value, bool dim, const std::wstring& right, D2D1_RECT_F& track, bool enabled)
{
    if (!enabled) { // greyed out: the title and the empty track faint, the symbol at its start, nothing to press
        c.Text(title, D2D1::RectF(card.left + kPad, card.top + 8, card.right - 130, card.top + 28), 12.5f, Alpha(t.text, 0.4f), DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(right, D2D1::RectF(card.right - 130, card.top + 8, card.right - kPad, card.top + 28), 11.5f, Alpha(t.text, 0.4f), DWRITE_FONT_WEIGHT_NORMAL, 2);
        track = D2D1::RectF(card.left + kPad, card.top + 34, card.right - kPad, card.top + 58);
        const float th = track.bottom - track.top;
        c.Fill(track, th / 2, Alpha(t.text, 0.08f));
        c.Glyph(glyph, D2D1::RectF(track.left + 2, track.top, track.left + th + 2, track.bottom), 11, Alpha(t.text, 0.35f));
        return;
    }
    c.Text(title, D2D1::RectF(card.left + kPad, card.top + 8, card.right - 130, card.top + 28), 12.5f, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    // The sound opens its page (the output device, each app) from the chevron or the title.
    const bool more = id == L"slider";
    c.Text(right, D2D1::RectF(card.right - 130, card.top + 8, card.right - kPad - (more ? 30 : 0), card.top + 28), 11.5f, t.subtext, DWRITE_FONT_WEIGHT_NORMAL,
           2);
    if (more) {
        const D2D1_RECT_F chev = D2D1::RectF(card.right - kPad - 24, card.top + 6, card.right - kPad, card.top + 30);
        const float mh = Hover(c, L"sound-page", hover_ == L"sound-page");
        c.Fill(chev, 12, pressed_ == L"sound-page" ? t.press : Alpha(t.text, 0.08f + 0.08f * mh));
        c.Glyph(L"\uE76C", chev, 9.5f, t.text);
        hits_.push_back({D2D1::RectF(card.left, card.top, card.right, card.top + 30), L"sound-page"});
    }
    if (more) {
        const D2D1_RECT_F icon = D2D1::RectF(card.left+kPad-1,card.top+32,card.left+kPad+27,card.top+60);
        c.Fill(icon, 10, dim ? Alpha(t.text,.12f) : Alpha(t.accent,.16f));
        c.Glyph(glyph,icon,14,dim ? t.subtext : t.accent);
        hits_.push_back({icon,L"mute"});
        track = D2D1::RectF(icon.right+10,card.top+35,card.right-kPad,card.top+57);
        VolumeMeter(c,t,track,value,dim,Hover(c,id,hover_==id || dragging_==id));
        hits_.push_back({D2D1::RectF(track.left-5,track.top-4,track.right+4,track.bottom+5),id});
        return;
    }
    // Keep brightness continuous.
    track = D2D1::RectF(card.left + kPad, card.top + 34, card.right - kPad, card.top + 58);
    const float th = track.bottom - track.top, r = th / 2;
    const float hv = Hover(c, id, hover_ == id || dragging_ == id);
    c.Fill(track, r, Alpha(t.text, 0.14f + 0.04f * hv));
    const float k = float(std::clamp(value, 0, 100)) / 100.f;
    const D2D1_RECT_F fill = D2D1::RectF(track.left, track.top, track.left + th + (track.right - track.left - th) * k, track.bottom);
    c.Fill(fill, r, dim ? Alpha(t.text, 0.45f) : Alpha(t.text, 0.9f));
    const bool halo = c.halo;
    c.halo = false;
    // The symbol sits on the fill: the local glass's side of the ink.
    const bool darkFill = c.DarkAt(fill) >= 0.5f;
    const D2D1_COLOR_F onFill = darkFill ? D2D1::ColorF(1, 1, 1, 0.97f) : D2D1::ColorF(0.07f, 0.07f, 0.09f, 0.97f);
    const D2D1_RECT_F g = D2D1::RectF(track.left + 2, track.top, track.left + th + 2, track.bottom);
    c.Glyph(glyph, g, 11, onFill);
    c.halo = halo;
    hits_.push_back({D2D1::RectF(track.left - 4, track.top - 8, track.right + 4, track.bottom + 8), id});
}

float ControlCenter::PaintHeader(Canvas& c, const Theme& t, D2D1_RECT_F card, const std::wstring& title, bool on, const std::wstring& toggleId)
{
    const float cy = card.top + kHeader / 2;
    const D2D1_RECT_F back = D2D1::RectF(card.left + 12, cy - 16, card.left + 44, cy + 16);
    const float bh = Hover(c, L"back", hover_ == L"back");
    c.Fill(back, 16, pressed_ == L"back" ? t.press : Alpha(t.hover, 0.5f + 0.5f * bh));
    c.Glyph(L"\uE76B", back, 11, t.text);
    hits_.push_back({back, L"back"});
    c.Text(title, D2D1::RectF(back.right + 10, cy - 12, card.right - 120, cy + 12), 15, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Line(card.left + kPad + 4, card.top + kHeader, card.right - kPad - 4, card.top + kHeader, t.divider);
    if (toggleId.empty())
        return card.right - kPad;
    const D2D1_RECT_F sw = D2D1::RectF(card.right - kPad - 6 - 44, cy - 13, card.right - kPad - 6, cy + 13);
    Switch(c, t, sw, on, Hover(c, toggleId, hover_ == toggleId));
    hits_.push_back({sw, toggleId});
    return sw.left;
}

void ControlCenter::PaintWifiRow(Canvas& c, const Theme& t, const WifiNetwork& n, int idx, float w, float y)
{
    const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kRowH - 2);
    const std::wstring id = L"net:" + std::to_wstring(idx), disId = L"disconnect:" + std::to_wstring(idx);
    const float hv = Hover(c, id, hover_ == id || (hover_ == disId && n.connected));
    if (hv > 0.001f)
        c.Fill(row, (row.bottom - row.top) / 2, Alpha(pressed_ == id ? t.press : t.hover, hv));
    const float cy = (row.top + row.bottom) / 2;
    Bars(c, row.left + 16, cy, n.signal, n.connected ? t.accent : t.text);
    const std::wstring ssid = private_ ? L"Wi-Fi " + std::to_wstring(idx + 1) : n.ssid;
    c.Text(ssid, D2D1::RectF(row.left + 44, row.top, row.right - 110, row.bottom), 14, t.text,
           n.connected ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    const float right = row.right - 12;
    if (n.secured)
        c.Glyph(L"\uE72E", D2D1::RectF(row.right - 112, row.top, row.right - 92, row.bottom), 11, t.faint);
    if (n.connected && hv > 0.05f) {
        const std::wstring label = Tr(L"Disconnect");
        const float bw = c.TextWidth(label, 12) + 24;
        const D2D1_RECT_F b = D2D1::RectF(right - bw, cy - 14, right, cy + 14);
        c.BeginGroup(hv, 1, (b.left + b.right) / 2, cy);
        c.Fill(b, 14, Alpha(hover_ == disId ? t.press : t.hover, 1.4f));
        c.Text(label, b, 12, t.text, DWRITE_FONT_WEIGHT_NORMAL, 1);
        c.EndGroup();
        hits_.push_back({b, disId});
    } else if (n.connected) {
        c.Text(Tr(L"Connected"), D2D1::RectF(right - 80, row.top, right, row.bottom), 12, t.accent, DWRITE_FONT_WEIGHT_SEMI_BOLD, 2);
    } else if (hv > 0.05f) {
        c.Text(n.profile.empty() && n.secured ? Tr(L"Enter password…") : Tr(L"Connect"), D2D1::RectF(right - 90, row.top, right, row.bottom), 12,
               Alpha(t.subtext, hv), DWRITE_FONT_WEIGHT_NORMAL, 2);
    }
    hits_.push_back({row, id});
}

void ControlCenter::PaintWifi(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    const float w = card.right - card.left;
    const float swLeft = PaintHeader(c, t, card, L"Wi-Fi", radios_.wifiOn, L"wifi");
    if (radios_.wifiOn) {
        const D2D1_RECT_F rescan = D2D1::RectF(swLeft - 42, card.top + kHeader / 2 - 15, swLeft - 12, card.top + kHeader / 2 + 15);
        const float rh = Hover(c, L"rescan", hover_ == L"rescan");
        if (rh > 0.001f)
            c.Fill(rescan, 15, Alpha(t.hover, rh));
        c.Glyph(scanning_ ? L"\uE895" : L"\uE72C", rescan, 12, t.subtext);
        hits_.push_back({rescan, L"rescan"});
    }
    float y = card.top + kHeader;
    const bool on = !radiosRead_ || radios_.wifiOn;
    if (!on || networks_.empty())
        PaintWifiEmpty(c, t, w, y);
    const bool showLocPrompt = on && scanned_ && wifiListAccessDenied_ && !networks_.empty();
    const int maxAvail = std::clamp(int((card.bottom - y - kFooter - 6) / kRowH), 1, kMaxRows);
    const int maxRows = showLocPrompt ? std::max(0, maxAvail - 2) : maxAvail;
    for (int i = 0; on && i < maxRows && i < int(networks_.size()); ++i) {
        PaintWifiRow(c, t, networks_[size_t(i)], i, w, y);
        y += kRowH;
    }
    if (showLocPrompt)
        PaintWifiLocationPrompt(c, t, w, y);
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    Link(c, t, L"netsettings", Tr(L"Network & Internet settings"), kPad - 4, w / 2 + 20, y, 0);
    Link(c, t, L"netlist", Tr(L"More Wi-Fi networks"), w / 2 + 28, w - kPad + 4, y, 2);
}

void ControlCenter::PaintBluetooth(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    const float w = card.right - card.left;
    PaintHeader(c, t, card, Tr(L"Bluetooth"), radios_.btOn, L"bt");
    float y = card.top + kHeader;
    auto message = [&](const wchar_t* text) {
        c.Text(text, D2D1::RectF(kPad, y, w - kPad, y + kRowH), 13, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 1);
        y += kRowH;
    };
    if (radiosRead_ && !radios_.btPresent)
        message(Tr(L"This PC has no Bluetooth"));
    else if (!radios_.btOn)
        message(Tr(L"Bluetooth is off"));
    else if (devices_.empty())
        message(devicesRead_ ? Tr(L"No paired devices") : Tr(L"Reading devices…"));
    const int maxRows = std::clamp(int((card.bottom - y - kFooter - 6) / kRowH), 1, kMaxRows);
    for (int i = 0; radios_.btOn && i < maxRows && i < int(devices_.size()); ++i) {
        const BluetoothDevice& d = devices_[size_t(i)];
        const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kRowH - 2);
        const std::wstring id = L"bt:" + std::to_wstring(i);
        const float hv = Hover(c, id, hover_ == id);
        if (hv > 0.001f)
            c.Fill(row, (row.bottom - row.top) / 2, Alpha(pressed_ == id ? t.press : t.hover, hv));
        const float cy = (row.top + row.bottom) / 2;
        const D2D1_RECT_F disc = D2D1::RectF(row.left + 8, cy - 14, row.left + 36, cy + 14);
        c.Circle((disc.left + disc.right) / 2, cy, 14, d.connected ? t.accent : Alpha(t.text, 0.14f));
        const bool halo = c.halo;
        c.halo = false;
        c.Glyph(L"\uE702", disc, 12, d.connected ? D2D1::ColorF(1, 1, 1, 0.98f) : t.text);
        c.halo = halo;
        const std::wstring name = private_ ? TrFormat(L"Bluetooth device %d", i + 1) : d.name;
        c.Text(name, D2D1::RectF(disc.right + 10, row.top, row.right - 80, row.bottom), 13.5f, t.text,
               d.connected ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        c.Text(d.connected ? Tr(L"Connected") : Tr(L"Not connected"), D2D1::RectF(row.right - 80, row.top, row.right - 12, row.bottom), 12,
               d.connected ? t.accent : t.faint, d.connected ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, 2);
        hits_.push_back({row, id});
        y += kRowH;
    }
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    Link(c, t, L"btsettings", Tr(L"Bluetooth & devices settings"), kPad - 4, w / 2 + 40, y, 0);
}

void ControlCenter::Link(Canvas& c, const Theme& t, const std::wstring& id, const std::wstring& label, float left, float right, float y, int align)
{
    const D2D1_RECT_F b = D2D1::RectF(left, y + 9, right, y + kFooter - 3);
    const float hv = Hover(c, id, hover_ == id);
    if (hv > 0.001f)
        c.Fill(b, (b.bottom - b.top) / 2, Alpha(t.hover, hv));
    c.Text(label, D2D1::RectF(b.left + 12, b.top, b.right - 12, b.bottom), 12.5f, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, align);
    hits_.push_back({b, id});
}

void ControlCenter::PaintSoundOutputRow(Canvas& c, const Theme& t, const AudioOutput& o, int idx, float w, float y)
{
    const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kRowH - 2);
    const std::wstring id = L"out:" + std::to_wstring(idx);
    const float hv = Hover(c, id, hover_ == id);
    if (o.isDefault || hv > 0.001f)
        c.Fill(row, 12, o.isDefault ? Alpha(t.accent, .11f + .07f*hv) : Alpha(pressed_ == id ? t.press : t.hover, hv));
    const float cy = (row.top + row.bottom) / 2;
    const D2D1_RECT_F disc = D2D1::RectF(row.left + 8, cy - 14, row.left + 36, cy + 14);
    c.Fill(disc, 9, o.isDefault ? t.accent : Alpha(t.text, 0.065f));
    const wchar_t* g = audioTab_ == 1 ? L"\uE720" : o.kind == AudioOutput::Headphones ? L"\uE7F6" : o.kind == AudioOutput::Display ? L"\uE7F4" : L"\uE767";
    const bool halo = c.halo;
    c.halo = false;
    const D2D1_COLOR_F activeGlyph = D2D1::ColorF(t.light ? 0xffffff : 0x122431);
    c.Glyph(g, disc, 12, o.isDefault ? activeGlyph : t.text);
    c.halo = halo;
    const float right = row.right - (o.isDefault ? 36 : 12);
    if (o.adapter.empty()) {
        c.Text(o.name, D2D1::RectF(disc.right + 10, row.top, right, row.bottom), 13.5f, t.text,
               o.isDefault ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    } else {
        c.Text(o.name, D2D1::RectF(disc.right + 10, cy - 17, right, cy + 1), 13, t.text,
               o.isDefault ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        c.Text(o.adapter, D2D1::RectF(disc.right + 10, cy, right, cy + 16), 11, t.subtext);
    }
    if (o.isDefault)
        c.Glyph(L"\uE73E", D2D1::RectF(row.right - 34, row.top, row.right - 10, row.bottom), 13, t.accent);
    hits_.push_back({row, id});
}

void ControlCenter::PaintSoundAppRow(Canvas& c, const Theme& t, const AudioApp& a, int idx, float w, float y)
{
    const std::wstring sid = L"app:" + std::to_wstring(idx), mid = L"amute:" + std::to_wstring(idx);
    const float cy = y + kAppRowH / 2;
    // The icon mutes the app; dimmed with a struck speaker when muted.
    const D2D1_RECT_F icon = D2D1::RectF(kPad, cy - 13, kPad + 26, cy + 13);
    const float ih = Hover(c, mid, hover_ == mid);
    if (ih > 0.001f || pressed_ == mid)
        c.Fill(D2D1::RectF(icon.left - 4, icon.top - 4, icon.right + 4, icon.bottom + 4), 9, pressed_ == mid ? t.press : Alpha(t.hover, ih));
    if (!a.icon.Empty())
        c.Image(L"audio:" + a.key, a.icon, icon, a.muted ? 0.4f : 1.f);
    else
        c.Glyph(a.key == L"#system" ? L"\uE767" : L"\uE71D", icon, 14, a.muted ? t.faint : t.text);
    if (a.muted) {
        const D2D1_RECT_F badge = D2D1::RectF(icon.right - 10, icon.bottom - 10, icon.right + 4, icon.bottom + 4);
        const bool darkBadge = c.DarkAt(badge) >= 0.5f;
        c.Circle((badge.left + badge.right) / 2, (badge.top + badge.bottom) / 2, 7,
                 darkBadge ? D2D1::ColorF(1, 1, 1, 0.97f) : D2D1::ColorF(0.1f, 0.1f, 0.12f, 0.97f));
        c.Glyph(L"\uE74F", badge, 7.5f, t.text);
    }
    hits_.push_back({D2D1::RectF(icon.left - 4, icon.top - 4, icon.right + 4, icon.bottom + 4), mid});
    const float left = icon.right + 12;
    c.Text(a.name, D2D1::RectF(left, cy - 21, w - kPad - 44, cy - 3), 12.5f, a.active ? t.text : t.subtext,
           a.active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    c.Text(a.muted ? Tr(L"Muted") : std::to_wstring(a.volume) + L"%", D2D1::RectF(w - kPad - 60, cy - 21, w - kPad, cy - 3), 11, t.subtext,
           DWRITE_FONT_WEIGHT_NORMAL, 2);
    // Leave the same drag area and tap-to-mute target as the device page.
    const float knob = 7, ty = cy + 9;
    const D2D1_RECT_F track = D2D1::RectF(left + knob, ty - 2, w - kPad - knob, ty + 2);
    const float hv = Hover(c, sid, hover_ == sid || dragging_ == sid);
    VolumeMeter(c,t,D2D1::RectF(track.left,ty-8,track.right,ty+8),a.volume,a.muted,hv);
    appTracks_[size_t(idx)] = track;
    hits_.push_back({D2D1::RectF(track.left - 4, track.top - 8, track.right + 4, track.bottom + 8), sid});
}

// The same accent links the segmented meters, selected output and active DPI.
void ControlCenter::PaintSound(Canvas& c, const Theme& original, D2D1_RECT_F card)
{
    const auto& d=Devices();
    Theme t=d.mode?Theme::For(d.mode==1):original;
    constexpr unsigned day[]={0x087c61,0x215ed8,0x006abc,0xa84c19,0x107374};
    constexpr unsigned night[]={0x5be3b4,0x93bcff,0x65c5ff,0xffb17b,0x66dad9};
    t.accent=D2D1::ColorF((t.light ? day : night)[d.theme]);
    const D2D1_COLOR_F contrast=D2D1::ColorF(t.light ? 0xffffff : 0x122431);
    if(d.mode || c.panel)
        c.Fill(card,radius_,D2D1::ColorF(t.light ? 0xf2f5f7 : 0x191d23));
    const float w = card.right - card.left;
    const auto back = D2D1::RectF(14,15,42,43);
    c.Fill(back,10,Alpha(t.text,hover_==L"back"?.13f:.06f));
    c.Glyph(L"\uE76B",back,11,t.text);
    hits_.push_back({back,L"back"});
    c.Text(L"音频与外设", D2D1::RectF(52,11,w-112,47),16,t.text,DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const auto refresh = D2D1::RectF(w-104,14,w-kPad,44);
    if(hover_==L"poll-devices")c.Fill(refresh,11,Alpha(t.accent,.12f));
    c.Glyph(L"\uE72C",D2D1::RectF(refresh.left+2,14,refresh.left+26,44),12,t.accent);
    c.Text(L"刷新电量",D2D1::RectF(refresh.left+30,14,refresh.right,44),12,t.accent,DWRITE_FONT_WEIGHT_SEMI_BOLD);
    hits_.push_back({refresh,L"poll-devices"});
    float y = card.top + kHeader;
    auto button = [&](const std::wstring& id, const std::wstring& label, D2D1_RECT_F r, bool selected = false) {
        float h = Hover(c, id, hover_ == id);
        c.Fill(r, 9, selected ? t.accent : Alpha(t.text, pressed_==id?.16f:.06f+.06f*h));
        c.Text(label, r, 12.5f, selected ? contrast : t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
        hits_.push_back({r, id});
    };
    auto visible=d.Visible();
    if(visible.size()>4)visible.resize(4);
    const bool grid=d.layout==2;
    const float tile=grid?(w-2*kPad-8)/2:w-2*kPad;
    for(int j=0;j<int(visible.size());++j){
        int i=visible[j];
        float x=kPad+(grid?float(j%2)*(tile+8):0),top=y+(grid?float(j/2)*54:float(j)*46);
        unsigned code=d.inventory.rows[i].code;
        const auto bounds=D2D1::RectF(x,top,x+tile,top+(grid?48:42));
        auto name=L"peripheral:"+std::to_wstring(i);
        if(onPeripheral)hits_.push_back({bounds,name});
        const auto wash=D2D1::ColorF(t.light?0xffffff:0x343c47);
        c.Fill(bounds,14,Alpha(wash,code?.90f:.46f));
        const float hv=onPeripheral?Hover(c,name,hover_==name):0.f;
        c.Stroke(bounds,14,hv>.01f?Alpha(t.accent,hv*.70f):Alpha(t.text,.055f));
        if(hv>.01f)c.Fill(bounds,14,Alpha(t.accent,hv*.06f));
        float p=code?float((code&127)-1):0;
        auto ink=!code?t.subtext:p<=d.Threshold(i)?D2D1::ColorF(t.light?0xc74b21:0xff996b):t.accent;
        const float cy=top+(grid?24.f:d.layout==1?18.f:21.f);
        if(d.layout!=1)DeviceDial(c,x+24,cy,15.f,p,ink,Alpha(t.text,.14f));
        c.Glyph(d.inventory.Icon(i), D2D1::RectF(x+8,cy-15,x+40,cy+15), d.layout==1?17.f:13.f,ink);
        const float font=d.large?14.f:12.5f;
        if(grid){
            c.Text(d.CompactName(i),D2D1::RectF(x+48,top+5,x+tile-9,top+23),font,code?t.text:t.subtext,DWRITE_FONT_WEIGHT_SEMI_BOLD);
            auto label=code ? std::to_wstring(int(p))+((code&128)?L"%  充电中":L"%") : std::wstring(L"暂无读数");
            // A Bluetooth controller may expose only a tier, never a percentage.
            const auto& device=d.inventory.rows[i];
            if(!code && device.kind==3 && std::wstring_view(device.provider)==L"XInput · 档位估算"){
                constexpr std::wstring_view prefix=L"蓝牙 · ";
                std::wstring_view link=device.transport;
                if(link.starts_with(prefix))label=link.substr(prefix.size());
            }
            c.Text(label,D2D1::RectF(x+48,top+23,x+tile-5,top+43),font-.5f,ink,DWRITE_FONT_WEIGHT_SEMI_BOLD);
        }else{
            std::wstring caption=d.Name(i);
            if(d.inventory.rows[i].dpi && !d.quickDpi){
                c.Text(std::to_wstring(d.inventory.rows[i].dpi)+L" DPI",D2D1::RectF(x+48,top+18,x+tile-95,top+34),10.5f,t.subtext);
            }
            c.Text(caption,D2D1::RectF(x+48,top+1,x+tile-72,(d.inventory.rows[i].dpi && !d.quickDpi)?top+19:2*cy-top-1),font,t.text,DWRITE_FONT_WEIGHT_SEMI_BOLD);
            c.Text(code?std::to_wstring(int(p))+((code&128)?L"% ⚡":L"%"):L"—",D2D1::RectF(x+tile-72,cy-12,x+tile-14,cy+12),font,ink,DWRITE_FONT_WEIGHT_SEMI_BOLD,2);
        }
        if(code && d.layout==1){
            const float step=(tile-60)/24;
            for(int n=0;n<24;++n){
                float left=x+48+n*step;
                c.Capsule(left+2,top+36,left+step-3,top+36,p*.24f>n?ink:Alpha(t.text,.12f),3);
            }
        }
    }
    if(visible.empty())c.Text(d.inventory.count?L"设备已隐藏，可在外设设置中恢复":(fusion_status()&1)?L"正在识别外设…":L"尚未检测到可显示的外设",D2D1::RectF(kPad,y,w-kPad,y+46),13,t.subtext,DWRITE_FONT_WEIGHT_NORMAL,1);
    const int count=std::max(1,int(visible.size()));
    y+=grid?4.f+54.f*float((count+1)/2):4.f+46.f*float(count);
    if(d.batteryOnly)return;
    if(d.QuickMouse()>=0){
        const unsigned current=d.inventory.rows[d.QuickMouse()].dpi;
        const std::wstring caption=dpiBusy_?L"正在校验鼠标…":
            dpiError_==1?L"未读到鼠标，请唤醒后同步":
            dpiError_==2?L"DPI 已变化，请重新同步":
            dpiError_==3?L"鼠标不支持该档位":
            dpiError_==5?L"设备忙，请稍后重试":
            dpiError_?L"未确认切换，请同步或检查档位":
            current?L"鼠标 · "+std::to_wstring(current)+L" DPI":L"鼠标 DPI · 等待连接";
        c.Text(caption,D2D1::RectF(kPad+3,y,w-kPad-50,y+21),12,t.subtext);
        const auto sync=D2D1::RectF(w-kPad-48,y,w-kPad,y+21);
        if(hover_==L"dpi:0")c.Fill(sync,7,Alpha(t.accent,.1f));
        c.Text(L"同步",sync,12,t.accent,DWRITE_FONT_WEIGHT_SEMI_BOLD,1);
        hits_.push_back({sync,L"dpi:0"});
        const float gap=4,step=(w-2*kPad+gap)/float(d.dpi.size());
        for(size_t i=0;i<d.dpi.size();i++){
            const auto value=std::to_wstring(d.dpi[i]);
            float x=kPad+float(i)*step;
            button(L"dpi:"+value,value,D2D1::RectF(x,y+24,x+step-gap,y+50),current==unsigned(d.dpi[i]));
        }
        y+=52;
    }
    if(d.switches || HasHeadset()){
        const wchar_t* labels[]={L"扬声器",L"耳机",L"麦克风"};
        const wchar_t* icons[]={L"\uE767",L"\uE7F6",L"\uE720"};
        for(int n=0;n<3;++n){
            float x=kPad+106*n;
            auto id=L"bound:"+std::to_wstring(n+1);
            auto r=D2D1::RectF(x,y+7,x+100,y+36);
            c.Fill(r,9,Alpha(t.accent,hover_==id?.17f:.075f));
            c.Glyph(icons[n],D2D1::RectF(x+12,y+7,x+37,y+36),14,t.accent);
            c.Text(labels[n],D2D1::RectF(x+42,y+7,x+100,y+36),12,t.accent,DWRITE_FONT_WEIGHT_SEMI_BOLD);
            hits_.push_back({r,id});
        }
        y+=38;
    }
    const wchar_t* tabs[] = {L"播放设备", L"麦克风", L"混音器"};
    const float step = (w - kPad*2 + 6)/3;
    for (unsigned i=0; i<3; ++i) {
        float x = kPad + float(i)*step;
        auto id=L"tab:" + std::to_wstring(i);
        auto r=D2D1::RectF(x,y+6,x+step-6,y+39);
        bool active=audioTab_==i;
        c.Text(tabs[i],r,13,active?t.accent:hover_==id?t.text:t.subtext,active?DWRITE_FONT_WEIGHT_SEMI_BOLD:DWRITE_FONT_WEIGHT_NORMAL,1);
        if(active)c.Capsule(x+34,y+39,x+step-40,y+39,t.accent,3);
        hits_.push_back({r,id});
    }
    y += 44;
    appTracks_.clear();
    if (audioTab_ == 2) {
        appTracks_.assign(apps_.size(), D2D1_RECT_F{});
        if (apps_.empty()) c.Text(Tr(L"No apps are playing sound"), D2D1::RectF(kPad,y,w-kPad,y+90),13,t.subtext,DWRITE_FONT_WEIGHT_NORMAL,1);
        for (int i=0; i<kMaxApps && i<int(apps_.size()); ++i)
            PaintSoundAppRow(c,t,apps_[size_t(i)],i,w,y+float(i)*kAppRowH);
    } else {
        const bool mic = audioTab_ == 1;
        const auto& items = mic ? inputs_ : outputs_;
        if (items.empty()) c.Text(audioRead_ ? L"无可用设备" : L"正在读取…", D2D1::RectF(kPad,y,w-kPad,y+65),13,t.subtext,DWRITE_FONT_WEIGHT_NORMAL,1);
        for (int i=0; i<kMaxOutputs && i<int(items.size()); ++i)
            PaintSoundOutputRow(c,t,items[size_t(i)],i,w,y+float(i)*kRowH);
        const float row = y + 185;
        const int volume = mic ? micLevel_ : status_.audio ? status_.volume : -1;
        const bool muted = mic ? micMuted_ : status_.muted;
        if (volume >= 0) {
            const auto mute=D2D1::RectF(kPad,row,kPad+34,row+32);
            const auto mark=muted?D2D1::ColorF(t.light?0xc04531:0xff9782):t.accent;
            const wchar_t* symbol=mic?L"\uE720":muted?L"\uE74F":volume<34?L"\uE993":volume<67?L"\uE994":L"\uE995";
            const wchar_t* mid=mic?L"mic-toggle":L"mute";
            c.Fill(mute,10,Alpha(mark,hover_==mid?.23f:.12f));
            c.Glyph(symbol,mute,16,mark);
            if(mic && muted)c.Capsule(kPad+9,row+8,kPad+25,row+24,mark,2);
            hits_.push_back({mute,mid});
            button(mic ? L"mic-down" : L"vol-down", L"−", D2D1::RectF(55,row,85,row+32));
            const wchar_t* sid=mic?L"mic-slider":L"slider";
            volumeTrack_=D2D1::RectF(94,row+5,w-107,row+27);
            VolumeMeter(c,t,volumeTrack_,volume,muted,Hover(c,sid,hover_==sid||dragging_==sid));
            hits_.push_back({D2D1::RectF(90,row-1,w-103,row+33),sid});
            c.Text(muted?L"静音":std::to_wstring(volume)+L"%",D2D1::RectF(w-104,row,w-49,row+32),13,muted?mark:t.text,DWRITE_FONT_WEIGHT_SEMI_BOLD,1);
            button(mic ? L"mic-up" : L"vol-up", L"+", D2D1::RectF(w-44,row,w-kPad,row+32));
        }
        c.Text(audioFailed_ ? L"未能切换，请检查设备连接" : mic ? L"Ctrl + Alt + I   循环切换麦克风" : L"Ctrl + Alt + O   循环切换播放设备",
               D2D1::RectF(kPad,row+35,w-kPad,row+60),11.5f,t.subtext,DWRITE_FONT_WEIGHT_NORMAL,1);
    }
    y += 250;
    if(d.apps) {
        if(audioTab_!=2){
            appTracks_.assign(apps_.size(),D2D1_RECT_F{});
            int rows=0;
            for(int i=0;i<int(apps_.size()) && rows<2;++i) if(apps_[size_t(i)].active && apps_[size_t(i)].key!=L"#system"){
                PaintSoundAppRow(c,t,apps_[size_t(i)],i,w,y+float(rows)*kAppRowH);
                ++rows;
            }
            if(!rows)c.Text(L"暂无正在发声的应用",D2D1::RectF(kPad,y,w-kPad,y+64),13,t.subtext,DWRITE_FONT_WEIGHT_NORMAL,1);
        }
        y+=100;
    }
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    Link(c, t, L"soundsettings", Tr(L"More sound settings"), kPad - 4, w / 2 + 10, y, 0);
    Link(c, t, L"mixer", Tr(L"Volume mixer settings"), w / 2 + 18, w - kPad + 4, y, 2);
}

void ControlCenter::PaintCastDisplayRow(Canvas& c, const Theme& t, const WirelessDisplay& d, int idx, float w, float y)
{
    const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kRowH - 2);
    const std::wstring id = L"disp:" + std::to_wstring(idx);
    const bool on = d.id == projecting_, busy = d.id == connecting_;
    const float hv = Hover(c, id, hover_ == id || (hover_ == L"castoff" && on));
    if (hv > 0.001f)
        c.Fill(row, (row.bottom - row.top) / 2, Alpha(pressed_ == id ? t.press : t.hover, hv));
    const float cy = (row.top + row.bottom) / 2;
    const D2D1_RECT_F disc = D2D1::RectF(row.left + 8, cy - 14, row.left + 36, cy + 14);
    c.Circle((disc.left + disc.right) / 2, cy, 14, on ? t.accent : Alpha(t.text, 0.14f));
    const bool halo = c.halo;
    c.halo = false;
    c.Glyph(L"\uE7F4", disc, 12, on ? D2D1::ColorF(1, 1, 1, 0.98f) : t.text);
    c.halo = halo;
    const std::wstring name = private_ ? TrFormat(L"Wireless display %d", idx + 1) : d.name;
    c.Text(name, D2D1::RectF(disc.right + 10, row.top, row.right - 96, row.bottom), 13.5f, t.text,
           on ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    const float r = row.right - 12;
    if (busy) {
        c.Text(Tr(L"Connecting…"), D2D1::RectF(r - 90, row.top, r, row.bottom), 12, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 2);
    } else if (on && hv > 0.05f) {
        const std::wstring label = Tr(L"Disconnect");
        const float bw = c.TextWidth(label, 12) + 24;
        const D2D1_RECT_F b = D2D1::RectF(r - bw, cy - 14, r, cy + 14);
        c.BeginGroup(hv, 1, (b.left + b.right) / 2, cy);
        c.Fill(b, 14, Alpha(hover_ == L"castoff" ? t.press : t.hover, 1.4f));
        c.Text(label, b, 12, t.text, DWRITE_FONT_WEIGHT_NORMAL, 1);
        c.EndGroup();
        hits_.push_back({b, L"castoff"});
    } else if (on) {
        c.Text(Tr(L"Connected"), D2D1::RectF(r - 80, row.top, r, row.bottom), 12, t.accent, DWRITE_FONT_WEIGHT_SEMI_BOLD, 2);
    } else if (hv > 0.05f) {
        c.Text(Tr(L"Connect"), D2D1::RectF(r - 80, row.top, r, row.bottom), 12, Alpha(t.subtext, hv), DWRITE_FONT_WEIGHT_NORMAL, 2);
    }
    hits_.push_back({row, id});
}

void ControlCenter::PaintCastModes(Canvas& c, const Theme& t, float w, float y)
{
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    c.Text(Tr(L"Projection mode"), D2D1::RectF(kPad, y + 8, w - kPad, y + kSection), 12, t.subtext, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (monitors_ < 2)
        c.Text(Tr(L"Only one display is connected"), D2D1::RectF(kPad, y + 8, w - kPad, y + kSection), 11, t.faint, DWRITE_FONT_WEIGHT_NORMAL, 2);
    y += kSection;
    const ProjectionMode modes[4] = {ProjectionMode::Internal, ProjectionMode::Clone, ProjectionMode::Extend, ProjectionMode::External};
    const wchar_t* labels[4] = {Tr(L"PC screen only"), Tr(L"Duplicate"), Tr(L"Extend"), Tr(L"Second screen only")};
    const float tg = 8, tw = (w - 2 * kPad - 3 * tg) / 4;
    for (int i = 0; i < 4; ++i) {
        const D2D1_RECT_F tile = D2D1::RectF(kPad + float(i) * (tw + tg), y + 4, kPad + float(i) * (tw + tg) + tw, y + kModeH - 8);
        const bool cur = modes[i] == mode_, usable = monitors_ >= 2 || cur;
        const std::wstring id = L"mode:" + std::to_wstring(i);
        const float hv = usable ? Hover(c, id, hover_ == id) : 0.f;
        c.Fill(tile, 14, cur ? t.accent : pressed_ == id ? t.press : Alpha(t.text, 0.07f + 0.07f * hv));
        const D2D1_COLOR_F ink = cur ? D2D1::ColorF(1, 1, 1, 0.98f) : usable ? t.text : Alpha(t.text, 0.42f);
        const bool halo = c.halo;
        c.halo = !cur;
        ModePicture(c, modes[i], (tile.left + tile.right) / 2, tile.top + 22, ink);
        c.Text(labels[i], D2D1::RectF(tile.left + 2, tile.top + 36, tile.right - 2, tile.bottom - 4), 11, ink,
               cur ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, 1);
        c.halo = halo;
        if (usable && !cur)
            hits_.push_back({tile, id});
    }
}

// Casting, after the Windows taskbar's cast panel: the wireless displays in
// range, then Win+P's projection modes.
void ControlCenter::PaintCast(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    const float w = card.right - card.left;
    const float right = PaintHeader(c, t, card, Tr(L"Cast"), false, L"");
    const bool searching = finder_.Searching();
    const D2D1_RECT_F rescan = D2D1::RectF(right - 30, card.top + kHeader / 2 - 15, right, card.top + kHeader / 2 + 15);
    const float rh = Hover(c, L"castscan", hover_ == L"castscan");
    if (rh > 0.001f)
        c.Fill(rescan, 15, Alpha(t.hover, rh));
    c.Glyph(searching ? L"\uE895" : L"\uE72C", rescan, 12, t.subtext);
    hits_.push_back({rescan, L"castscan"});

    float y = card.top + kHeader;
    if (displays_.empty()) {
        c.Text(searching ? Tr(L"Searching for wireless displays…") : Tr(L"No wireless displays found"), D2D1::RectF(kPad, y, w - kPad, y + kRowH), 13,
               t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 1);
        y += kRowH;
    }
    const int maxDisplays = std::clamp(int((card.bottom - y - kSection - kModeH - kFooter - 6) / kRowH), 1, kMaxDisplays);
    for (int i = 0; i < maxDisplays && i < int(displays_.size()); ++i) {
        PaintCastDisplayRow(c, t, displays_[size_t(i)], i, w, y);
        y += kRowH;
    }
    PaintCastModes(c, t, w, y);
    y += kSection + kModeH;
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    Link(c, t, L"castproject", Tr(L"Project to this PC"), kPad - 4, w / 2 + 10, y, 0);
    Link(c, t, L"castpanel", Tr(L"System cast panel"), w / 2 + 18, w - kPad + 4, y, 2);
}

} // namespace atrium
