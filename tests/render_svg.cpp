// SPDX-License-Identifier: GPL-3.0-or-later
// Renders the overlay to SVG (a recording stand-in for the host's overlay table), so the layout can
// be looked at without the game. Writes one .svg per scene; rasterise with rsvg-convert.
#include "overlay.h"
#include "pengvin_mod.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

namespace {

std::ostringstream g_svg;
float g_w = 1920, g_h = 1080;

std::string Rgb(float r, float g, float b) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "rgb(%d,%d,%d)", static_cast<int>(std::lround(r * 255)),
                  static_cast<int>(std::lround(g * 255)), static_cast<int>(std::lround(b * 255)));
    return buf;
}

std::string Esc(pengvin_utf8_t t) {
    std::string out;
    for (size_t i = 0; i < t.len; ++i) {
        const char c = static_cast<char>(t.data[i]);
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

void Shape(uintptr_t, float x, float y, float w, float h, float r, float g, float b, float a, float radius) {
    g_svg << "<rect x=\"" << x << "\" y=\"" << y << "\" width=\"" << w << "\" height=\"" << h << "\" rx=\"" << radius
          << "\" fill=\"" << Rgb(r, g, b) << "\" fill-opacity=\"" << a << "\"/>\n";
}

void Outline(uintptr_t, float x, float y, float w, float h, float r, float g, float b, float a, float radius, float thick) {
    g_svg << "<rect x=\"" << x + thick / 2 << "\" y=\"" << y + thick / 2 << "\" width=\"" << w - thick << "\" height=\""
          << h - thick << "\" rx=\"" << radius << "\" fill=\"none\" stroke=\"" << Rgb(r, g, b) << "\" stroke-opacity=\"" << a
          << "\" stroke-width=\"" << thick << "\"/>\n";
}

void Line(uintptr_t, float x0, float y0, float x1, float y1, float r, float g, float b, float a, float thick) {
    g_svg << "<line x1=\"" << x0 << "\" y1=\"" << y0 << "\" x2=\"" << x1 << "\" y2=\"" << y1 << "\" stroke=\"" << Rgb(r, g, b)
          << "\" stroke-opacity=\"" << a << "\" stroke-width=\"" << thick << "\"/>\n";
}

void Circle(uintptr_t, float cx, float cy, float rad, float r, float g, float b, float a, float thick) {
    g_svg << "<circle cx=\"" << cx << "\" cy=\"" << cy << "\" r=\"" << rad << "\" ";
    if (thick <= 0) {
        g_svg << "fill=\"" << Rgb(r, g, b) << "\" fill-opacity=\"" << a << "\"/>\n";
    } else {
        g_svg << "fill=\"none\" stroke=\"" << Rgb(r, g, b) << "\" stroke-opacity=\"" << a << "\" stroke-width=\"" << thick << "\"/>\n";
    }
}

void Triangle(uintptr_t, float x0, float y0, float x1, float y1, float x2, float y2, float r, float g, float b, float a) {
    g_svg << "<polygon points=\"" << x0 << "," << y0 << " " << x1 << "," << y1 << " " << x2 << "," << y2 << "\" fill=\""
          << Rgb(r, g, b) << "\" fill-opacity=\"" << a << "\"/>\n";
}

void Text(uintptr_t, float x, float y, pengvin_utf8_t text, float scale, float r, float g, float b, float a, int32_t align) {
    const float px = scale * 16.0f;
    const char* anchor = align == 1 ? "middle" : align == 2 ? "end" : "start";
    g_svg << "<text x=\"" << x << "\" y=\"" << y + px * 0.85f << "\" font-family=\"DejaVu Sans Mono\" font-size=\"" << px
          << "\" text-anchor=\"" << anchor << "\" fill=\"" << Rgb(r, g, b) << "\" fill-opacity=\"" << a << "\">" << Esc(text)
          << "</text>\n";
}

// Monospace estimate: 0.6 em per character, one line tall.
void Measure(uintptr_t, pengvin_utf8_t text, float scale, float* w, float* h) {
    size_t chars = 0;
    for (size_t i = 0; i < text.len; ++i) {
        if ((text.data[i] & 0xC0) != 0x80) ++chars;  // count UTF-8 code points
    }
    *w = static_cast<float>(chars) * 0.6f * scale * 16.0f;
    *h = scale * 16.0f;
}


void Grad(uintptr_t, float x, float y, float w, float h, const float (*corners)[4]) {
    float r = 0, g = 0, b = 0, a = 0;
    for (int i = 0; i < 4; ++i) {
        r += corners[i][0];
        g += corners[i][1];
        b += corners[i][2];
        a += corners[i][3];
    }
    Shape(0, x, y, w, h, r / 4, g / 4, b / 4, a / 4, 0);
}

void Begin() {
    g_svg.str("");
    g_svg << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1920\" height=\"1080\" viewBox=\"0 0 1920 1080\">\n"
          << "<defs><linearGradient id=\"bg\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"1\"><stop offset=\"0\" stop-color=\"#2a3a5a\"/>"
          << "<stop offset=\"1\" stop-color=\"#0b0f1c\"/></linearGradient></defs>\n"
          << "<rect width=\"1920\" height=\"1080\" fill=\"url(#bg)\"/>\n";
}

void Write(const char* path) {
    g_svg << "</svg>\n";
    std::ofstream(path) << g_svg.str();
}

pengvin_overlay_t MakeSurface() {
    pengvin_overlay_t s{};
    s.size = sizeof(s);
    s.width = g_w;
    s.height = g_h;
    s.rect = Shape;
    s.outline = Outline;
    s.line = Line;
    s.text = Text;
    s.measure = Measure;
    s.circle = Circle;
    s.triangle = Triangle;
    s.rect_gradient = Grad;
    return s;
}

} // namespace

int main(int argc, char** argv) {
    const char* dir = argc > 1 ? argv[1] : "/tmp/render";
    vd::OverlayState base;
    base.opacity = 0.88f;
    base.dash.feed = vd::FeedState::Live;
    base.dash.sample.speedKmh = 72.4f;
    base.dash.sample.gear = 3;
    base.dash.sample.rpm = 0.58f;
    base.dash.sample.latG = 0.35f;
    base.dash.sample.lonG = -0.2f;
    base.dash.now = 12.0;
    base.dash.timer.Update(0.0f, 0.0, 100.0f);
    base.dash.timer.Update(5.0f, 1.0, 100.0f);
    base.dash.timer.Update(100.0f, 4.82, 100.0f);
    base.dash.timer.Update(0.0f, 6.0, 100.0f);
    base.dash.timer.Update(0.0f, 6.1, 100.0f);
    base.nowMs = 10000;


    vd::radio::Status radioOn;
    radioOn.state = vd::radio::State::Playing;
    radioOn.source = "Nightride FM - Nightride";
    radioOn.detail = "synthwave";
    radioOn.title = "LIVE STREAM";
    radioOn.isStream = true;
    radioOn.volume = 0.6f;
    radioOn.index = 0;
    radioOn.count = 9;
    radioOn.changeTick = 9500;
    for (size_t i = 0; i < vd::kBands; ++i) {
        radioOn.bands[i] = 0.2f + 0.7f * std::fabs(std::sin(0.6 * static_cast<double>(i)));
    }

    pengvin_overlay_t surface = MakeSurface();

    // Scene 1: driving, radio off, banner for a station change just now.
    {
        vd::OverlayState st = base;
        vd::radio::Status r = radioOn;
        st.radio = r;
        st.panelOpen = false;
        st.spotifyTrack = "";
        Begin();
        vd::DrawOverlay(surface, st);
        Write((std::string(dir) + "/scene_dash_banner.svg").c_str());
    }
    // Scene 2: panel open, playing a stream, volume and spectrum.
    {
        vd::OverlayState st = base;
        st.panelOpen = true;
        st.radio = radioOn;
        Begin();
        vd::DrawOverlay(surface, st);
        Write((std::string(dir) + "/scene_radio_panel.svg").c_str());
    }
    // Scene 3: Spotify tuned and playing; dash shows the row.
    {
        vd::OverlayState st = base;
        st.panelOpen = true;
        vd::radio::Status r = radioOn;
        r.isSpotify = true;
        r.isStream = true;
        r.source = "Spotify";
        r.detail = "";
        r.title = "Kavinsky - Nightcall";
        r.index = 8;
        st.radio = r;
        st.spotifyTrack = r.title;
        st.spotifyRunning = true;
        Begin();
        vd::DrawOverlay(surface, st);
        Write((std::string(dir) + "/scene_spotify.svg").c_str());
    }
    std::printf("wrote 3 scenes to %s\n", dir);
    return 0;
}
