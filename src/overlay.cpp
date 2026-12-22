// SPDX-License-Identifier: GPL-3.0-or-later
// The dash and radio panel, drawn with the pengvin overlay primitives. The layout follows the
// Windows build; the sizes are in pixels at a 1080p reference and scale with the output height.
#include "overlay.h"

#include "host.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace vd {
namespace {

// The host's default text is taken as this many pixels for scale = 1.
constexpr float kBasePx = 16.0f;
constexpr uint64_t kBannerMs = 5000;

// Palette, 0xRRGGBBAA. Sky, magenta and gold are the ViceSuite colours.
constexpr uint32_t kSky = 0x29C2FFFF;
constexpr uint32_t kMagenta = 0xFF2A85FF;
constexpr uint32_t kMagentaLine = 0xFF2A85EB;
constexpr uint32_t kMagentaGlow = 0xFF2A8537;
constexpr uint32_t kGold = 0xFFB02EFF;
constexpr uint32_t kCrimson = 0xFF2E63FF;
constexpr uint32_t kLavender = 0xA79BB8FF;
constexpr uint32_t kTitleWhite = 0xFFF0F8FF;
constexpr uint32_t kSubtitle = 0xD5B4E0FF;
constexpr uint32_t kTrack = 0x221634C8;
constexpr uint32_t kFooter = 0x120C20EB;
constexpr uint32_t kFooterRule = 0xFF2E935A;
constexpr uint32_t kDarkFill = 0x140E26DC;
constexpr uint32_t kRedlineZone = 0x6E123EC8;
constexpr uint32_t kBannerGrey = 0xA79BB8BE;

uint32_t WithAlpha(uint32_t rgba, float opacity) {
    const uint32_t a = static_cast<uint32_t>(std::lround(std::clamp(opacity, 0.0f, 1.0f) * 255.0f));
    return (rgba & 0xFFFFFF00u) | a;
}

uint32_t WithAlphaScaled(uint32_t rgba, float factor) {
    const uint32_t a = static_cast<uint32_t>(std::lround(std::clamp(factor, 0.0f, 1.0f) * static_cast<float>(rgba & 0xFF)));
    return (rgba & 0xFFFFFF00u) | a;
}

uint32_t Lerp(uint32_t a, uint32_t b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    uint32_t out = 0;
    for (int shift = 24; shift >= 0; shift -= 8) {
        const float x = static_cast<float>((a >> shift) & 0xFF);
        const float y = static_cast<float>((b >> shift) & 0xFF);
        out |= static_cast<uint32_t>(std::lround(x + (y - x) * t)) << shift;
    }
    return out;
}

// Thin wrapper over the overlay table. Every call is in pixels of the output.
struct Painter {
    const pengvin_overlay_t* o = nullptr;
    float s = 1.0f;

    static void Unpack(uint32_t c, float f[4]) {
        f[0] = static_cast<float>((c >> 24) & 0xFF) / 255.0f;
        f[1] = static_cast<float>((c >> 16) & 0xFF) / 255.0f;
        f[2] = static_cast<float>((c >> 8) & 0xFF) / 255.0f;
        f[3] = static_cast<float>(c & 0xFF) / 255.0f;
    }

    void Rect(float x, float y, float w, float h, uint32_t c, float radius = 0.0f) const {
        float f[4];
        Unpack(c, f);
        o->rect(o->ctx, x, y, w, h, f[0], f[1], f[2], f[3], radius);
    }

    void Outline(float x, float y, float w, float h, uint32_t c, float radius, float thickness) const {
        float f[4];
        Unpack(c, f);
        o->outline(o->ctx, x, y, w, h, f[0], f[1], f[2], f[3], radius, thickness);
    }

    void Line(float x0, float y0, float x1, float y1, uint32_t c, float thickness) const {
        float f[4];
        Unpack(c, f);
        o->line(o->ctx, x0, y0, x1, y1, f[0], f[1], f[2], f[3], thickness);
    }

    // thickness <= 0 fills the circle.
    void Circle(float cx, float cy, float r, uint32_t c, float thickness = 0.0f) const {
        float f[4];
        Unpack(c, f);
        o->circle(o->ctx, cx, cy, r, f[0], f[1], f[2], f[3], thickness);
    }

    void Tri(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c) const {
        float f[4];
        Unpack(c, f);
        o->triangle(o->ctx, x0, y0, x1, y1, x2, y2, f[0], f[1], f[2], f[3]);
    }

    // Corners are top-left, top-right, bottom-right, bottom-left.
    void Gradient(float x, float y, float w, float h, uint32_t tl, uint32_t tr, uint32_t br, uint32_t bl) const {
        float corners[4][4];
        Unpack(tl, corners[0]);
        Unpack(tr, corners[1]);
        Unpack(br, corners[2]);
        Unpack(bl, corners[3]);
        o->rect_gradient(o->ctx, x, y, w, h, corners);
    }

    // align: 0 left, 1 centre, 2 right.
    void Text(float x, float y, const std::string& text, float px, uint32_t c, int align = 0) const {
        if (text.empty()) {
            return;
        }
        float f[4];
        Unpack(c, f);
        o->text(o->ctx, x, y, Utf8(text), px / kBasePx, f[0], f[1], f[2], f[3], align);
    }

    float Width(const std::string& text, float px) const {
        float w = 0.0f;
        float h = 0.0f;
        if (!text.empty()) {
            o->measure(o->ctx, Utf8(text), px / kBasePx, &w, &h);
        }
        return w;
    }

    float Height(const std::string& text, float px) const {
        const std::string sample = text.empty() ? std::string("A") : text;
        float w = 0.0f;
        float h = 0.0f;
        o->measure(o->ctx, Utf8(sample), px / kBasePx, &w, &h);
        return h;
    }
};

// Cuts text with "..." to fit width, never splitting a UTF-8 sequence.
std::string Ellipsize(const Painter& p, float px, float width, std::string text) {
    if (p.Width(text, px) <= width) {
        return text;
    }
    while (!text.empty() && p.Width(text + "...", px) > width) {
        text.pop_back();
        while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) {
            text.pop_back();
        }
        if (!text.empty() && static_cast<unsigned char>(text.back()) >= 0xC0) {
            text.pop_back();
        }
    }
    return text.empty() ? std::string() : text + "...";
}

// A panel's geometry and the scale it was laid out at.
struct Frame {
    float x = 0, y = 0, w = 0, h = 0;
    float x0 = 0, x1 = 0, bodyTop = 0, footerTop = 0;
    float s = 1.0f;
    float opacity = 0.88f;
    bool footer = true;
};

// Window + header strip + footer, in the ViceMon-style panel look.
Frame BeginPanel(const Painter& p, float x, float y, float width, float bodyH, float footerH, const char* title,
                 const char* subtitle, float opacity) {
    Frame f;
    f.s = p.s;
    f.opacity = opacity;
    f.footer = footerH > 0.0f;
    const float headerH = 26.0f * p.s;
    f.x = x;
    f.y = y;
    f.w = width * p.s;
    f.h = headerH + bodyH * p.s + footerH * p.s;
    f.x0 = x + 14.0f * p.s;
    f.x1 = x + f.w - 14.0f * p.s;
    f.bodyTop = y + headerH;
    f.footerTop = y + f.h - footerH * p.s;

    p.Rect(x, y, f.w, f.h, WithAlpha(0x0A0D18FF, opacity), 4.0f * p.s);
    p.Gradient(x, y, f.w, headerH, 0x6E123EBE, 0x0E1222A0, 0x0A0D18A0, 0x561034BE);
    p.Line(x, y + headerH, x + f.w, y + headerH, 0xFF2A85AF, p.s);

    const float cy = y + headerH * 0.5f;
    p.Tri(f.x0, cy - 6.0f * p.s, f.x0 + 10.0f * p.s, cy, f.x0, cy + 6.0f * p.s, kSky);
    p.Tri(f.x0 + 5.0f * p.s, cy - 6.0f * p.s, f.x0 + 15.0f * p.s, cy, f.x0 + 5.0f * p.s, cy + 6.0f * p.s, kMagenta);
    const float tx = f.x0 + 22.0f * p.s;
    const float titlePx = 17.0f * p.s;
    p.Text(tx, cy - p.Height(title, titlePx) * 0.5f, title, titlePx, kTitleWhite);
    const float subPx = 14.0f * p.s;
    p.Text(tx + p.Width(title, titlePx) + 5.0f * p.s, cy - p.Height(subtitle, subPx) * 0.5f, subtitle, subPx, kSubtitle);

    if (f.footer) {
        p.Rect(x, f.footerTop, f.w, footerH * p.s, kFooter, 4.0f * p.s);
        p.Line(x, f.footerTop, x + f.w, f.footerTop, kFooterRule, p.s);
    }
    return f;
}

void EndPanel(const Painter& p, const Frame& f, const char* legend) {
    if (f.footer) {
        const float innerW = f.x1 - f.x0;
        if (legend) {
            const float px = 12.5f * p.s;
            p.Text(f.x0, f.footerTop + 4.0f * p.s, Ellipsize(p, px, innerW, legend), px, kLavender);
        }
        const float px = 11.0f * p.s;
        p.Text(f.x0, f.footerTop + 20.0f * p.s, Ellipsize(p, px, innerW, vd::pev::kBanner), px, kBannerGrey);
    }
    p.Outline(f.x - 0.5f * p.s, f.y - 0.5f * p.s, f.w + p.s, f.h + p.s, kMagentaGlow, 4.0f * p.s, 3.0f * p.s);
    p.Outline(f.x, f.y, f.w, f.h, kMagentaLine, 4.0f * p.s, p.s);
}

// A [ LABEL ] pill whose right edge is at rightX, vertically centred on cy.
float PillWidth(const Painter& p, const std::string& label) {
    return p.Width(label, 12.5f * p.s) + 14.0f * p.s;
}

void Pill(const Painter& p, float rightX, float cy, const std::string& label, uint32_t col, uint32_t fill = 0) {
    const float fs = 12.5f * p.s;
    const float tw = p.Width(label, fs);
    const float th = p.Height(label, fs);
    const float x0 = rightX - tw - 14.0f * p.s;
    const float y0 = cy - th * 0.5f - 3.0f * p.s;
    const float h = th + 6.0f * p.s;
    p.Rect(x0, y0, tw + 14.0f * p.s, h, fill ? fill : WithAlphaScaled(col, 48.0f / 255.0f), 3.0f * p.s);
    p.Outline(x0, y0, tw + 14.0f * p.s, h, col, 3.0f * p.s, p.s);
    p.Text(x0 + 7.0f * p.s, y0 + 3.0f * p.s, label, fs, col);
}

struct FeedBadge {
    const char* text;
    uint32_t col;
};

FeedBadge DashBadge(FeedState s) {
    switch (s) {
        case FeedState::Live: return { "[ LIVE ]", kSky };
        case FeedState::OnFoot: return { "[ ON FOOT ]", kLavender };
        case FeedState::NoSignal: return { "[ NO SIGNAL ]", kCrimson };
        case FeedState::Demo:
        default: return { "[ DEMO ]", kGold };
    }
}

constexpr float kDashW = 372.0f;
constexpr float kDashBody = 112.0f;
constexpr float kDashSpotifyRow = 18.0f;
constexpr float kRadioW = 404.0f;
constexpr float kRadioBody = 118.0f;
constexpr float kFooterH = 36.0f;

void DrawDash(const Painter& p, const OverlayState& st, float x, float bottom, float& outRight) {
    const DashView& d = st.dash;
    const bool spotifyRow = st.radio.isSpotify && st.radio.state != radio::State::Off;
    const float body = kDashBody + (spotifyRow ? kDashSpotifyRow : 0.0f);
    const float h = (26.0f + body + kFooterH) * p.s;
    const float y = bottom - h;
    Frame f = BeginPanel(p, x, y, kDashW, body, kFooterH, "VICEDRIVE", "// DIGITAL DASH", st.opacity);
    outRight = x + f.w;
    const bool mph = st.units == Units::Mph;

    const FeedBadge fb = DashBadge(d.feed);
    Pill(p, f.x1, f.y + 13.0f * p.s, fb.text, fb.col);

    // G meter on the right, beside the speed row and the RPM bar.
    const float gr = 31.0f * p.s;
    const float gcx = f.x1 - gr;
    const float gcy = f.bodyTop + 8.0f * p.s + gr;
    p.Circle(gcx, gcy, gr, kDarkFill);
    p.Circle(gcx, gcy, gr, WithAlpha(kSky, 150.0f / 255.0f), 1.2f * p.s);
    p.Circle(gcx, gcy, gr * 0.5f, WithAlpha(kSky, 70.0f / 255.0f), p.s);
    p.Line(gcx - gr, gcy, gcx + gr, gcy, WithAlpha(kSky, 60.0f / 255.0f), p.s);
    p.Line(gcx, gcy - gr, gcx, gcy + gr, WithAlpha(kSky, 60.0f / 255.0f), p.s);
    constexpr float kFullScaleG = 1.5f;
    float dx = d.sample.latG / kFullScaleG;
    float dy = d.sample.lonG / kFullScaleG;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len > 1.0f) {
        dx /= len;
        dy /= len;
    }
    const float dotX = gcx + dx * (gr - 4.0f * p.s);
    const float dotY = gcy + dy * (gr - 4.0f * p.s);
    p.Circle(dotX, dotY, 7.0f * p.s, WithAlpha(kMagenta, 55.0f / 255.0f));
    p.Circle(dotX, dotY, 4.0f * p.s, kMagenta);
    char gbuf[24];
    std::snprintf(gbuf, sizeof(gbuf), "%.2fG", std::sqrt(d.sample.latG * d.sample.latG + d.sample.lonG * d.sample.lonG));
    const float gpx = 12.0f * p.s;
    p.Text(gcx, gcy + gr + 3.0f * p.s, gbuf, gpx, kLavender, 1);

    // Speed: big magenta digits, unit beside them.
    const float speed = mph ? d.sample.speedKmh / kKmhPerMph : d.sample.speedKmh;
    char sbuf[8];
    std::snprintf(sbuf, sizeof(sbuf), "%3d", static_cast<int>(std::lround(std::min(speed, 999.0f))));
    const float big = 44.0f * p.s;
    const float rowY = f.bodyTop + 4.0f * p.s;
    p.Text(f.x0 + 1.5f * p.s, rowY + 1.5f * p.s, sbuf, big, WithAlpha(0x000000FF, 200.0f / 255.0f));
    p.Text(f.x0, rowY, sbuf, big, kMagenta);
    const float speedW = p.Width("000", big);
    p.Text(f.x0 + speedW + 6.0f * p.s, rowY + 10.0f * p.s, mph ? "MPH" : "KM/H", 13.0f * p.s, kSky);

    // Gear box.
    const float gbX = f.x0 + speedW + 58.0f * p.s;
    const float gbS = 46.0f * p.s;
    const float gbY = rowY + 4.0f * p.s;
    p.Rect(gbX, gbY, gbS, gbS, kDarkFill, 4.0f * p.s);
    p.Outline(gbX, gbY, gbS, gbS, kSky, 4.0f * p.s, 1.5f * p.s);
    std::string gear = "N";
    if (d.sample.gear < 0) {
        gear = "R";
    } else if (d.sample.gear > 0) {
        gear = std::to_string(std::min(d.sample.gear, 9));
    }
    const float gfs = 36.0f * p.s;
    const float gw = p.Width(gear, gfs);
    const float gh = p.Height(gear, gfs);
    p.Text(gbX + (gbS - gw) * 0.5f, gbY + (gbS - gh) * 0.5f, gear, gfs, d.sample.gear < 0 ? kMagenta : kTitleWhite);
    p.Text(gbX - 30.0f * p.s, gbY + 30.0f * p.s, "GEAR", 11.0f * p.s, kLavender);

    // RPM bar: 24 segments, sky to magenta, the redline blinks.
    const float barY = f.bodyTop + 64.0f * p.s;
    const float barX1 = gcx - gr - 14.0f * p.s;
    p.Text(f.x0, barY - 1.0f * p.s, "RPM", 11.0f * p.s, kLavender);
    const float segX0 = f.x0 + 28.0f * p.s;
    constexpr int kSegs = 24;
    const float pitch = (barX1 - segX0) / kSegs;
    const int lit = static_cast<int>(std::lround(std::clamp(d.sample.rpm, 0.0f, 1.0f) * kSegs));
    const bool blink = d.sample.rpm > 0.92f && std::fmod(d.now, 0.2) < 0.1;
    for (int i = 0; i < kSegs; ++i) {
        const float t = static_cast<float>(i) / (kSegs - 1);
        uint32_t col = kTrack;
        if (i < lit) {
            col = blink ? kTitleWhite : Lerp(kSky, kMagenta, t);
        } else if (t > 0.88f) {
            col = kRedlineZone;
        }
        const float sx = segX0 + pitch * static_cast<float>(i);
        p.Rect(sx, barY, pitch - 2.0f * p.s, 12.0f * p.s, col, p.s);
    }

    // 0-100 km/h (or 0-60 mph) timer, with the best time.
    const float ty = f.bodyTop + 86.0f * p.s;
    const float lpx = 14.0f * p.s;
    const std::string label = mph ? "0-60 MPH" : "0-100 KM/H";
    p.Text(f.x0, ty, label, lpx, kLavender);
    char tbuf[48];
    uint32_t tcol = kSky;
    switch (d.timer.GetState()) {
        case LaunchTimer::State::Running:
            std::snprintf(tbuf, sizeof(tbuf), "%.2f s", d.timer.Elapsed(d.now));
            tcol = kMagenta;
            break;
        case LaunchTimer::State::Armed:
            std::snprintf(tbuf, sizeof(tbuf), "READY");
            break;
        default:
            if (d.timer.Last() > 0.0) {
                std::snprintf(tbuf, sizeof(tbuf), "%.2f s", d.timer.Last());
                tcol = kTitleWhite;
            } else {
                std::snprintf(tbuf, sizeof(tbuf), "--");
                tcol = kLavender;
            }
            break;
    }
    p.Text(f.x0 + p.Width(label, lpx) + 10.0f * p.s, ty - 1.0f * p.s, tbuf, 15.0f * p.s, tcol);
    if (d.timer.Best() > 0.0) {
        char best[32];
        std::snprintf(best, sizeof(best), "BEST %.2f", d.timer.Best());
        p.Text(barX1, ty, best, lpx, kGold, 2);
    }

    // Spotify: what the car radio is playing.
    if (spotifyRow) {
        const float ry = f.bodyTop + (kDashBody - 4.0f) * p.s;
        const std::string tag = "[ SPOTIFY ]";
        const float pw = PillWidth(p, tag);
        Pill(p, f.x0 + pw, ry + 8.0f * p.s, tag, kSky, WithAlpha(kMagenta, 80.0f / 255.0f));
        const float ts = 14.0f * p.s;
        const std::string text = Ellipsize(p, ts, f.x1 - f.x0 - pw - 10.0f * p.s, st.spotifyTrack);
        p.Text(f.x0 + pw + 10.0f * p.s, ry + 8.0f * p.s - p.Height("A", ts) * 0.5f, text, ts, kTitleWhite);
    }
    EndPanel(p, f, nullptr);
}

const char* StateBadge(radio::State s, bool spotify) {
    switch (s) {
        case radio::State::Playing: return spotify ? "[ SPOTIFY ]" : "[ PLAYING ]";
        case radio::State::Paused: return "[ PAUSED ]";
        case radio::State::Connecting: return "[ CONNECTING ]";
        case radio::State::Error: return "[ ERROR ]";
        case radio::State::Off:
        default: return "[ OFF ]";
    }
}

uint32_t StateColour(radio::State s) {
    switch (s) {
        case radio::State::Playing: return kSky;
        case radio::State::Connecting: return kGold;
        case radio::State::Error: return kCrimson;
        default: return kLavender;
    }
}

void DrawRadioPanel(const Painter& p, const OverlayState& st, float x, float bottom) {
    const radio::Status& r = st.radio;
    const float h = (26.0f + kRadioBody + kFooterH) * p.s;
    const float y = bottom - h;
    Frame f = BeginPanel(p, x, y, kRadioW, kRadioBody, kFooterH, "CAR RADIO", "// TUNER", st.opacity);

    const std::string badge = StateBadge(r.state, r.isSpotify);
    Pill(p, f.x1, f.y + 13.0f * p.s, badge, StateColour(r.state));

    const float sm = 11.0f * p.s;
    const std::string index = "SOURCE " + std::to_string(r.index + 1) + "/" + std::to_string(std::max(r.count, 1));
    p.Text(f.x0, f.bodyTop + 4.0f * p.s, index, sm, kLavender);

    const float nameW = f.x1 - f.x0;
    const float namePx = 20.0f * p.s;
    p.Text(f.x0, f.bodyTop + 18.0f * p.s, Ellipsize(p, namePx, nameW, r.source), namePx, kSky);

    const float dpx = 13.0f * p.s;
    p.Text(f.x0, f.bodyTop + 42.0f * p.s, Ellipsize(p, dpx, nameW, r.detail), dpx, kLavender);

    const float tpx = 14.0f * p.s;
    std::string title = r.title;
    uint32_t tcol = kTitleWhite;
    if (r.state == radio::State::Error) {
        title = r.error;
        tcol = kGold;
    } else if (r.state == radio::State::Paused) {
        tcol = kLavender;
    }
    p.Text(f.x0, f.bodyTop + 58.0f * p.s, Ellipsize(p, tpx, nameW, title), tpx, tcol);

    // Spectrum: 16 log-spaced bands, sky to magenta.
    const float specTop = f.bodyTop + 76.0f * p.s;
    const float specH = 24.0f * p.s;
    const float gap = 3.0f * p.s;
    const float bw = (nameW - gap * (static_cast<float>(vd::kBands) - 1.0f)) / static_cast<float>(vd::kBands);
    for (size_t i = 0; i < vd::kBands; ++i) {
        const float level = std::clamp(r.bands[i], 0.0f, 1.0f);
        const float bh = std::max(2.0f * p.s, level * specH);
        const float bx = f.x0 + static_cast<float>(i) * (bw + gap);
        p.Rect(bx, specTop + specH - bh, bw, bh, Lerp(kSky, kMagenta, static_cast<float>(i) / 15.0f), p.s);
    }

    // Volume: 20 segments, or MUTED.
    const float volY = f.bodyTop + 104.0f * p.s;
    p.Text(f.x0, volY, "VOL", sm, kLavender);
    const float segX0 = f.x0 + 34.0f * p.s;
    const float segX1 = f.x1 - 56.0f * p.s;
    constexpr int kVolSegs = 20;
    const float vpitch = (segX1 - segX0) / kVolSegs;
    const int lit = static_cast<int>(std::lround(std::clamp(r.volume, 0.0f, 1.0f) * kVolSegs));
    for (int i = 0; i < kVolSegs; ++i) {
        const uint32_t col = (!r.muted && i < lit) ? Lerp(kSky, kMagenta, static_cast<float>(i) / (kVolSegs - 1)) : kTrack;
        p.Rect(segX0 + vpitch * static_cast<float>(i), volY, vpitch - 2.0f * p.s, 10.0f * p.s, col, p.s);
    }
    if (r.muted) {
        Pill(p, f.x1, volY + 5.0f * p.s, "[ MUTED ]", kGold);
    } else {
        char pct[12];
        std::snprintf(pct, sizeof(pct), "%d%%", static_cast<int>(std::lround(r.volume * 100.0f)));
        p.Text(f.x1, volY, pct, sm, kLavender, 2);
    }

    EndPanel(p, f, "[ ]  SOURCE    , .  VOLUME    \\  MUTE    '  POWER");
}

void DrawBanner(const Painter& p, const OverlayState& st, float x, float bottom) {
    const radio::Status& r = st.radio;
    const float body = 52.0f;
    const float h = (26.0f + body) * p.s;
    const float y = bottom - h;
    Frame f = BeginPanel(p, x, y, kDashW, body, 0.0f, "NOW PLAYING", "// RADIO", st.opacity);
    const float px = 14.0f * p.s;
    const std::string line = r.isSpotify ? st.spotifyTrack : r.title;
    p.Text(f.x0, f.bodyTop + 8.0f * p.s, Ellipsize(p, 15.0f * p.s, f.x1 - f.x0, r.source), 15.0f * p.s, kSky);
    p.Text(f.x0, f.bodyTop + 28.0f * p.s, Ellipsize(p, px, f.x1 - f.x0, line), px, kTitleWhite);
    EndPanel(p, f, nullptr);
}

} // namespace

void DrawOverlay(const pengvin_overlay_t& surface, const OverlayState& st) {
    if (!surface.rect || !surface.text || !surface.measure) {
        return;
    }
    const float W = surface.width;
    const float H = surface.height;
    if (!(W > 0.0f) || !(H > 0.0f)) {
        return;
    }
    Painter p;
    p.o = &surface;
    p.s = std::clamp(H / 1080.0f, 0.5f, 3.0f);
    const float margin = 24.0f * p.s;
    const float bottom = H - margin;
    const float left = margin;

    float right = left;
    if (st.showDash) {
        DrawDash(p, st, left, bottom, right);
    }
    const float panelX = st.showDash ? right + 12.0f * p.s : left;
    if (st.panelOpen) {
        DrawRadioPanel(p, st, panelX, bottom);
    } else if (st.radio.state != radio::State::Off && st.nowMs - st.radio.changeTick < kBannerMs) {
        DrawBanner(p, st, panelX, bottom);
    }
}

} // namespace vd
