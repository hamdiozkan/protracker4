#include "pt4_graphics.h"
#include "pt4_assets_data.h"
#include <algorithm>
#include <cstring>
#include <cmath>

PT4Graphics::PT4Graphics() {
    m_buffer.assign(PT4_SCREEN_WIDTH * PT4_SCREEN_HEIGHT, 0);

    m_uiPalette[0] = PT4Colors::Black;
    m_uiPalette[1] = PT4Colors::White;
    m_uiPalette[2] = PT4Colors::MidGrey;
    m_uiPalette[3] = PT4Colors::Blue;
    m_patternBg = PT4Colors::DarkBlue;

    std::memset(&m_bmi, 0, sizeof(m_bmi));
    m_bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    m_bmi.bmiHeader.biWidth = PT4_SCREEN_WIDTH;
    m_bmi.bmiHeader.biHeight = -PT4_SCREEN_HEIGHT; // Top-down DIB
    m_bmi.bmiHeader.biPlanes = 1;
    m_bmi.bmiHeader.biBitCount = 32;
    m_bmi.bmiHeader.biCompression = BI_RGB;
}

PT4Graphics::~PT4Graphics() {
}

void PT4Graphics::clear(uint32_t color) {
    for (int i = 0; i < PT4_SCREEN_WIDTH * PT4_SCREEN_HEIGHT; ++i) {
        m_buffer[i] = color;
    }
}

void PT4Graphics::setPixel(int x, int y, uint32_t color) {
    if (x >= 0 && x < PT4_SCREEN_WIDTH && y >= 0 && y < PT4_SCREEN_HEIGHT) {
        m_buffer[y * PT4_SCREEN_WIDTH + x] = color;
    }
}

uint32_t PT4Graphics::getPixel(int x, int y) const {
    if (x >= 0 && x < PT4_SCREEN_WIDTH && y >= 0 && y < PT4_SCREEN_HEIGHT) {
        return m_buffer[y * PT4_SCREEN_WIDTH + x];
    }
    return 0;
}

void PT4Graphics::drawLine(int x1, int y1, int x2, int y2, uint32_t color) {
    int dx = std::abs(x2 - x1);
    int dy = std::abs(y2 - y1);
    int sx = (x1 < x2) ? 1 : -1;
    int sy = (y1 < y2) ? 1 : -1;
    int err = dx - dy;

    while (true) {
        setPixel(x1, y1, color);
        if (x1 == x2 && y1 == y2) break;
        int e2 = 2 * err;
        if (e2 > -dy) {
            err -= dy;
            x1 += sx;
        }
        if (e2 < dx) {
            err += dx;
            y1 += sy;
        }
    }
}

void PT4Graphics::drawRect(int x, int y, int w, int h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    int x2 = x + w - 1;
    int y2 = y + h - 1;
    for (int px = x; px <= x2; ++px) {
        setPixel(px, y, color);
        setPixel(px, y2, color);
    }
    for (int py = y; py <= y2; ++py) {
        setPixel(x, py, color);
        setPixel(x2, py, color);
    }
}

void PT4Graphics::fillRect(int x, int y, int w, int h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    int x1 = std::max(0, x);
    int y1 = std::max(0, y);
    int x2 = std::min(PT4_SCREEN_WIDTH, x + w);
    int y2 = std::min(PT4_SCREEN_HEIGHT, y + h);

    for (int py = y1; py < y2; ++py) {
        uint32_t* row = &m_buffer[py * PT4_SCREEN_WIDTH + x1];
        int count = x2 - x1;
        for (int i = 0; i < count; ++i) {
            row[i] = color;
        }
    }
}

void PT4Graphics::invertRect(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    int x1 = std::max(0, x);
    int y1 = std::max(0, y);
    int x2 = std::min(PT4_SCREEN_WIDTH, x + w);
    int y2 = std::min(PT4_SCREEN_HEIGHT, y + h);

    for (int py = y1; py < y2; ++py) {
        uint32_t* row = &m_buffer[py * PT4_SCREEN_WIDTH];
        for (int px = x1; px < x2; ++px) {
            row[px] ^= 0x00FFFFFF; // Invert RGB channels
        }
    }
}

void PT4Graphics::drawChar(int x, int y, char c, uint32_t color) {
    uint8_t uc = (uint8_t)c;
    // Lowercase to uppercase mapping (ProTracker font has only uppercase glyphs)
    if (uc >= 'a' && uc <= 'z') {
        uc = uc - 'a' + 'A';
    }
    // Windows-1254 / ISO-8859-9 single-byte Turkish character mapping
    if (uc == 0xD6 || uc == 0xF6) uc = 'O'; // Ö, ö
    else if (uc == 0xDC || uc == 0xFC) uc = 'U'; // Ü, ü
    else if (uc == 0xDD || uc == 0xFD) uc = 'I'; // İ, ı
    else if (uc == 0xC7 || uc == 0xE7) uc = 'C'; // Ç, ç
    else if (uc == 0xDE || uc == 0xFE) uc = 'S'; // Ş, ş
    else if (uc == 0xD0 || uc == 0xF0) uc = 'G'; // Ğ, ğ

    if (uc < 32 || uc >= 128) uc = ' ';
    int charIdx = uc - 32;

    for (int row = 0; row < PT4_FONT_ROWS; ++row) {
        uint8_t byteVal = pt4_font_normal[row * PT4_FONT_STRIDE + charIdx];
        if (byteVal == 0) continue;
        int py = y + row;
        if (py < 0 || py >= PT4_SCREEN_HEIGHT) continue;

        for (int col = 0; col < 8; ++col) {
            if (byteVal & (1 << (7 - col))) {
                int px = x + col;
                if (px >= 0 && px < PT4_SCREEN_WIDTH) {
                    m_buffer[py * PT4_SCREEN_WIDTH + px] = color;
                }
            }
        }
    }
}

void PT4Graphics::drawText(int x, int y, const char* text, uint32_t color) {
    if (!text) return;
    int cx = x;
    const uint8_t* p = (const uint8_t*)text;
    while (*p) {
        uint8_t c = *p;
        // Handle 2-byte UTF-8 sequences (Turkish characters & common accented chars)
        if (c == 0xC3) {
            p++;
            if (*p) {
                uint8_t c2 = *p;
                if (c2 == 0x96 || c2 == 0xB6) drawChar(cx, y, 'O', color); // Ö / ö
                else if (c2 == 0x9C || c2 == 0xBC) drawChar(cx, y, 'U', color); // Ü / ü
                else if (c2 == 0x87 || c2 == 0xA7) drawChar(cx, y, 'C', color); // Ç / ç
                else drawChar(cx, y, ' ', color);
                cx += 8;
                p++;
            }
            continue;
        } else if (c == 0xC4) {
            p++;
            if (*p) {
                uint8_t c2 = *p;
                if (c2 == 0x9E || c2 == 0x9F) drawChar(cx, y, 'G', color); // Ğ / ğ
                else if (c2 == 0xB0 || c2 == 0xB1) drawChar(cx, y, 'I', color); // İ / ı
                else drawChar(cx, y, ' ', color);
                cx += 8;
                p++;
            }
            continue;
        } else if (c == 0xC5) {
            p++;
            if (*p) {
                uint8_t c2 = *p;
                if (c2 == 0x9E || c2 == 0x9F) drawChar(cx, y, 'S', color); // Ş / ş
                else drawChar(cx, y, ' ', color);
                cx += 8;
                p++;
            }
            continue;
        }

        drawChar(cx, y, (char)c, color);
        cx += 8; // 8-pixel character cell spacing matching ProTracker
        p++;
    }
}

void PT4Graphics::drawText(int x, int y, const std::string& text, uint32_t color) {
    drawText(x, y, text.c_str(), color);
}

void PT4Graphics::drawTextTight(int x, int y, const char* text, uint32_t color, int spacing) {
    if (!text) return;
    int cx = x;
    const uint8_t* p = (const uint8_t*)text;
    while (*p) {
        uint8_t c = *p;
        if (c == 0xC3) {
            p++;
            if (*p) {
                uint8_t c2 = *p;
                if (c2 == 0x96 || c2 == 0xB6) drawChar(cx, y, 'O', color);
                else if (c2 == 0x9C || c2 == 0xBC) drawChar(cx, y, 'U', color);
                else if (c2 == 0x87 || c2 == 0xA7) drawChar(cx, y, 'C', color);
                else drawChar(cx, y, ' ', color);
                cx += spacing;
                p++;
            }
            continue;
        } else if (c == 0xC4) {
            p++;
            if (*p) {
                uint8_t c2 = *p;
                if (c2 == 0x9E || c2 == 0x9F) drawChar(cx, y, 'G', color);
                else if (c2 == 0xB0 || c2 == 0xB1) drawChar(cx, y, 'I', color);
                else drawChar(cx, y, ' ', color);
                cx += spacing;
                p++;
            }
            continue;
        } else if (c == 0xC5) {
            p++;
            if (*p) {
                uint8_t c2 = *p;
                if (c2 == 0x9E || c2 == 0x9F) drawChar(cx, y, 'S', color);
                else drawChar(cx, y, ' ', color);
                cx += spacing;
                p++;
            }
            continue;
        }

        drawChar(cx, y, (char)c, color);
        cx += spacing;
        p++;
    }
}

void PT4Graphics::drawCharBold(int x, int y, char c) {
    uint8_t uc = (uint8_t)c;
    if (uc >= 'a' && uc <= 'z') uc = uc - 'a' + 'A';
    if (uc == 0xD6 || uc == 0xF6) uc = 'O';
    else if (uc == 0xDC || uc == 0xFC) uc = 'U';
    else if (uc == 0xDD || uc == 0xFD) uc = 'I';
    else if (uc == 0xC7 || uc == 0xE7) uc = 'C';
    else if (uc == 0xDE || uc == 0xFE) uc = 'S';
    else if (uc == 0xD0 || uc == 0xF0) uc = 'G';
    if (uc < 32 || uc >= 128) uc = ' ';
    int code = uc - 32;
    if (code < 0 || code >= 96) code = 0;

    const uint32_t boldPal[4] = {
        m_uiPalette[0],
        m_uiPalette[1],
        m_uiPalette[2],
        m_uiPalette[0]
    };

    for (int r = 0; r < 6; ++r) {
        int py = y + r;
        if (py < 0 || py >= PT4_SCREEN_HEIGHT) continue;
        uint8_t b0 = pt4_font_bold[r * 96 + code];
        uint8_t b1 = pt4_font_bold[576 + r * 96 + code];
        for (int col = 0; col < 7; ++col) {
            int px = x + col;
            if (px < 0 || px >= PT4_SCREEN_WIDTH) continue;
            int bit = 7 - col;
            int v = ((b0 >> bit) & 1) | (((b1 >> bit) & 1) << 1);
            m_buffer[py * PT4_SCREEN_WIDTH + px] = boldPal[v];
        }
    }
}

void PT4Graphics::drawTextBold(int x, int y, const char* text) {
    if (!text) return;
    int cx = x;
    const uint8_t* p = (const uint8_t*)text;
    while (*p) {
        uint8_t c = *p;
        if (c == 0xC3 && p[1]) {
            uint8_t c2 = p[1];
            if (c2 == 0x96 || c2 == 0xB6) drawCharBold(cx, y, 'O');
            else if (c2 == 0x9C || c2 == 0xBC) drawCharBold(cx, y, 'U');
            else if (c2 == 0x87 || c2 == 0xA7) drawCharBold(cx, y, 'C');
            else drawCharBold(cx, y, ' ');
            cx += 7; p += 2; continue;
        } else if (c == 0xC4 && p[1]) {
            uint8_t c2 = p[1];
            if (c2 == 0x9E || c2 == 0x9F) drawCharBold(cx, y, 'G');
            else if (c2 == 0xB0 || c2 == 0xB1) drawCharBold(cx, y, 'I');
            else drawCharBold(cx, y, ' ');
            cx += 7; p += 2; continue;
        } else if (c == 0xC5 && p[1]) {
            uint8_t c2 = p[1];
            if (c2 == 0x9E || c2 == 0x9F) drawCharBold(cx, y, 'S');
            else drawCharBold(cx, y, ' ');
            cx += 7; p += 2; continue;
        }
        drawCharBold(cx, y, (char)c);
        cx += 7;
        p++;
    }
}

void PT4Graphics::drawPatternTextWide(int x, int y, const char* text, uint32_t color, int fontIdx) {
    if (!text) return;
    fontIdx = std::max(0, std::min(2, fontIdx));
    const uint8_t* fbase = &pt4_font_pat[fontIdx * 2048];
    int cx = x;
    for (const char* p = text; *p; ++p) {
        uint8_t ch = (uint8_t)*p;
        int d0 = 0;
        if (ch == 'b') {
            d0 = 62; // genuine Amiga flat symbol glyph
        } else {
            if (ch >= 'a' && ch <= 'z') ch = ch - 'a' + 'A';
            if (ch >= 32 && ch < 96) d0 = ch - 32;
        }
        for (int r = 0; r < 8; ++r) {
            int py = y + r;
            if (py < 0 || py >= PT4_SCREEN_HEIGHT) continue;
            uint16_t w = ((uint16_t)fbase[r * 128 + d0 * 2] << 8) | fbase[r * 128 + d0 * 2 + 1];
            if (w == 0) continue;
            for (int b = 0; b < 16; ++b) {
                if ((w >> (15 - b)) & 1) {
                    int px = cx + b;
                    if (px >= 0 && px < PT4_SCREEN_WIDTH) {
                        m_buffer[py * PT4_SCREEN_WIDTH + px] = color;
                    }
                }
            }
        }
        cx += 16;
    }
}

void PT4Graphics::drawPatternTextNarrow(int x, int y, const char* text, uint32_t color, int fontIdx) {
    if (!text) return;
    fontIdx = std::max(0, std::min(2, fontIdx));
    const uint8_t* fbase = &pt4_font_pat[fontIdx * 2048 + 1024];
    int cx = x;
    for (const char* p = text; *p; ++p) {
        uint8_t ch = (uint8_t)*p;
        int d0 = 0;
        if (ch == 'b') {
            d0 = 62; // genuine Amiga flat symbol glyph
        } else {
            if (ch >= 'a' && ch <= 'z') ch = ch - 'a' + 'A';
            if (ch >= 32 && ch < 96) d0 = ch - 32;
        }
        for (int r = 0; r < 8; ++r) {
            int py = y + r;
            if (py < 0 || py >= PT4_SCREEN_HEIGHT) continue;
            uint8_t b0 = fbase[r * 128 + d0 * 2];
            if (b0 == 0) continue;
            for (int b = 0; b < 8; ++b) {
                if ((b0 >> (7 - b)) & 1) {
                    int px = cx + b;
                    if (px >= 0 && px < PT4_SCREEN_WIDTH) {
                        m_buffer[py * PT4_SCREEN_WIDTH + px] = color;
                    }
                }
            }
        }
        cx += 8;
    }
}

void PT4Graphics::setThemePreset(int presetIdx) {
    switch (presetIdx) {
        case 0: // DEF1: Classic ProTracker 4.1 (Grey / White / Blue)
            m_uiPalette[0] = 0xFF000000;
            m_uiPalette[1] = 0xFFFFFFFF;
            m_uiPalette[2] = 0xFF999999;
            m_uiPalette[3] = 0xFF0000BB;
            m_patternBg    = 0xFF000055;
            break;
        case 1: // DEF2: Amiga Workbench 3.1 (Warm Grey / Navy / Cyan)
            m_uiPalette[0] = 0xFF000000;
            m_uiPalette[1] = 0xFFFFFFFF;
            m_uiPalette[2] = 0xFFAAAAAA;
            m_uiPalette[3] = 0xFF2255AA;
            m_patternBg    = 0xFF001133;
            break;
        case 2: // DEF3: Dark Slate / Cyan
            m_uiPalette[0] = 0xFF0A0E14;
            m_uiPalette[1] = 0xFFE6EDF3;
            m_uiPalette[2] = 0xFF566575;
            m_uiPalette[3] = 0xFF00AAFF;
            m_patternBg    = 0xFF07131E;
            break;
        case 3: // DEF4: Amber / Retro CRT
            m_uiPalette[0] = 0xFF120A00;
            m_uiPalette[1] = 0xFFFFEECC;
            m_uiPalette[2] = 0xFFAA8855;
            m_uiPalette[3] = 0xFFFF7700;
            m_patternBg    = 0xFF1A0E00;
            break;
        case 4: // DEF5: Emerald / Matrix
            m_uiPalette[0] = 0xFF041208;
            m_uiPalette[1] = 0xFFE8FFE8;
            m_uiPalette[2] = 0xFF558866;
            m_uiPalette[3] = 0xFF00CC55;
            m_patternBg    = 0xFF041A0B;
            break;
        case 5: // DEF6: Royal Purple / Neon
            m_uiPalette[0] = 0xFF10061C;
            m_uiPalette[1] = 0xFFF4E8FF;
            m_uiPalette[2] = 0xFF8877AA;
            m_uiPalette[3] = 0xFFAA44FF;
            m_patternBg    = 0xFF160828;
            break;
        default:
            setThemePreset(0);
            break;
    }
}

void PT4Graphics::setPaletteColor(int idx, uint32_t color) {
    if (idx >= 0 && idx < 4) {
        m_uiPalette[idx] = color | 0xFF000000U;
    }
}

uint32_t PT4Graphics::getPaletteColor(int idx) const {
    if (idx >= 0 && idx < 4) {
        return m_uiPalette[idx];
    }
    return PT4Colors::Black;
}

void PT4Graphics::blitIndexedBitmap(int dstX, int dstY, int w, int h, const uint8_t* pixels, bool mapAccentToDark) {
    if (!pixels) return;
    for (int r = 0; r < h; ++r) {
        int py = dstY + r;
        if (py < 0 || py >= PT4_SCREEN_HEIGHT) continue;
        const uint8_t* src = &pixels[r * w];
        uint32_t* dst = &m_buffer[py * PT4_SCREEN_WIDTH];
        for (int c = 0; c < w; ++c) {
            int px = dstX + c;
            if (px >= 0 && px < PT4_SCREEN_WIDTH) {
                uint8_t idx = src[c] & 3;
                if (mapAccentToDark && idx == 3) idx = 0;
                dst[px] = m_uiPalette[idx];
            }
        }
    }
}

void PT4Graphics::blitIndexedBitmapScaledX2(int dstX, int dstY, int srcY, int w, int h, int srcStride, const uint8_t* pixels) {
    if (!pixels) return;
    for (int r = 0; r < h; ++r) {
        int py = dstY + r;
        if (py < 0 || py >= PT4_SCREEN_HEIGHT) continue;
        const uint8_t* src = &pixels[(srcY + r) * srcStride];
        uint32_t* dst = &m_buffer[py * PT4_SCREEN_WIDTH];
        for (int c = 0; c < w; ++c) {
            uint32_t col = m_uiPalette[src[c] & 3];
            int px = dstX + c * 2;
            if (px >= 0 && px < PT4_SCREEN_WIDTH) dst[px] = col;
            if (px + 1 >= 0 && px + 1 < PT4_SCREEN_WIDTH) dst[px + 1] = col;
        }
    }
}

void PT4Graphics::drawMainscreen() {
    for (int y = 0; y < PT4_MAINSCREEN_H; ++y) {
        const uint8_t* src = &pt4_mainscreen_pixels[y * PT4_MAINSCREEN_W];
        uint32_t* dst = &m_buffer[y * PT4_SCREEN_WIDTH];
        for (int x = 0; x < PT4_MAINSCREEN_W; ++x) {
            dst[x] = pt4_mainscreen_pal[src[x]];
        }
    }
}

void PT4Graphics::drawHelpscreen() {
    for (int y = 0; y < PT4_HELPSCREEN_H; ++y) {
        if (y >= PT4_SCREEN_HEIGHT) break;
        const uint8_t* src = &pt4_helpscreen_pixels[y * PT4_HELPSCREEN_W];
        uint32_t* dst = &m_buffer[y * PT4_SCREEN_WIDTH];
        for (int x = 0; x < PT4_HELPSCREEN_W; ++x) {
            uint8_t v = src[x];
            dst[x] = (v == 3) ? PT4Colors::Black : pt4_helpscreen_pal[v];
        }
    }
}

void PT4Graphics::drawScope(int x, int y, int w, int h, const int16_t* wave, int count, uint32_t waveColor) {
    fillRect(x, y, w, h, PT4Colors::ScopeBg);
    drawRect(x, y, w, h, PT4Colors::DarkGrey);

    int midY = y + h / 2;
    // Draw baseline
    for (int px = x + 1; px < x + w - 1; px += 2) {
        setPixel(px, midY, PT4Colors::DarkGrey);
    }

    if (!wave || count <= 0) {
        // Draw flat line
        drawLine(x + 1, midY, x + w - 2, midY, waveColor);
        return;
    }

    int prevY = midY;
    int step = std::max(1, count / (w - 2));

    for (int px = 0; px < w - 2; ++px) {
        int sampleIdx = px * step;
        if (sampleIdx >= count) sampleIdx = count - 1;
        int val = wave[sampleIdx];
        // Scale 16-bit to scope height
        int curY = midY - (val * (h / 2 - 2)) / 32768;
        curY = std::max(y + 1, std::min(y + h - 2, curY));

        if (px == 0) {
            setPixel(x + 1 + px, curY, waveColor);
        } else {
            drawLine(x + px, prevY, x + 1 + px, curY, waveColor);
        }
        prevY = curY;
    }
}

void PT4Graphics::drawVUMeter(int x, int y, int w, int h, float peak) {
    fillRect(x, y, w, h, PT4Colors::Black);
    drawRect(x, y, w, h, PT4Colors::DarkGrey);

    peak = std::max(0.0f, std::min(1.0f, peak));
    int activeH = (int)(peak * (h - 2));

    for (int i = 0; i < activeH; ++i) {
        int py = y + h - 2 - i;
        float ratio = (float)i / (float)(h - 2);
        uint32_t col = PT4Colors::Green;
        if (ratio > 0.85f) col = PT4Colors::Red;
        else if (ratio > 0.65f) col = PT4Colors::Yellow;

        for (int px = x + 1; px < x + w - 1; ++px) {
            setPixel(px, py, col);
        }
    }
}

void PT4Graphics::drawAmigaButton(int x, int y, int w, int h, const char* text, bool inverted, uint32_t textColor) {
    fillRect(x, y, w, h, PT4Colors::MidGrey);
    // Authentic Amiga ProTracker 4.1 1-pixel 3D bevel: White top/left, Black bottom/right
    drawLine(x, y, x + w - 2, y, inverted ? PT4Colors::Black : PT4Colors::White);
    drawLine(x, y, x, y + h - 2, inverted ? PT4Colors::Black : PT4Colors::White);
    drawLine(x + w - 1, y, x + w - 1, y + h - 1, inverted ? PT4Colors::White : PT4Colors::Black);
    drawLine(x, y + h - 1, x + w - 1, y + h - 1, inverted ? PT4Colors::White : PT4Colors::Black);

    if (text && text[0] != '\0') {
        int textW = (int)std::strlen(text) * 7;
        int tx = x + (w - textW) / 2;
        int ty = y + (h - 6) / 2;
        drawTextBold(tx, ty, text);
    }
    if (inverted && w > 2 && h > 2) {
        invertRect(x + 1, y + 1, w - 2, h - 2);
    }
}

void PT4Graphics::drawSpectrumAnalyzer(int x, int y, int w, int h, const float* bands, const float* peaks, int count) {
    // 1. Authentic Amiga RTG title bar (y = 0..10, 11 lines, RWD_TOPEND = 10 in rtgwide.asm)
    fillRect(x, y, w, 11, m_uiPalette[2]);
    drawLine(x, y, x + w - 2, y, m_uiPalette[1]);
    drawLine(x, y, x, y + 9, m_uiPalette[1]);
    drawLine(x + w - 1, y, x + w - 1, y + 10, m_uiPalette[0]);
    drawLine(x, y + 10, x + w - 1, y + 10, m_uiPalette[0]);
    drawTextBold(x + (w - 8 * 7) / 2, y + 2, "ANALYZER");

    // Top-right Fullscreen / Windowed toggle square gadget (x = x + w - 16..x + w - 1, y = 0..10)
    int gx = x + w - 16;
    drawLine(gx, y, gx, y + 10, m_uiPalette[0]);
    drawLine(gx + 1, y, gx + 1, y + 9, m_uiPalette[1]);
    drawRect(gx + 4, y + 2, 8, 7, m_uiPalette[0]);
    fillRect(gx + 5, y + 3, 6, 5, m_uiPalette[1]);
    drawRect(gx + 6, y + 4, 4, 3, m_uiPalette[0]);

    // 2. Black analyzer stage (y = 11..135) + 2px bottom grey border (y = 136..137)
    int stageY = y + 11;
    int stageH = h - 13;
    fillRect(x, stageY, w, stageH, PT4Colors::Black);
    fillRect(x, y + h - 2, w, 1, m_uiPalette[2]);
    fillRect(x, y + h - 1, w, 1, m_uiPalette[0]);

    // ProTracker 4.1 exact 8-step LED palette from rtgwide.asm (rwd_StRgb: $150,$370,$480,$6a0,$8b0,$9c0,$be0,$cf0)
    static const uint32_t ledColors[8] = {
        0xFF115500, 0xFF337700, 0xFF448800, 0xFF66AA00,
        0xFF88BB00, 0xFF99CC00, 0xFFBBEE00, 0xFFCCFF00
    };
    static const uint8_t trkLitIx[27] = {
        0,0,0,0, 1,1,1,1, 2,2,2,2, 3,3,3, 4,4,4,4, 5,5,5,5, 6,6,6, 7
    };

    int numBars = std::max(1, std::min(count, 32));
    int pitch = (w - 8) / numBars;
    int boxW = std::max(4, pitch - 2);
    int totalUsedW = numBars * pitch - 2;
    int startX = x + (w - totalUsedW) / 2;

    const int numSegs = 27; // TRK_SEG = 27
    int wellY = stageY + 6;
    int wellH = 113; // RWD_BH = 113
    int sbot = wellY + wellH - 3;

    for (int b = 0; b < numBars; ++b) {
        int bx = startX + b * pitch;

        // Well background (TC_WELLV = $004 -> 0xFF000044) + 2px cyan bottom indicator bar (TC_GBAR = $8de -> 0xFF88DDEE)
        fillRect(bx, wellY, boxW, wellH - 2, 0xFF000044);
        fillRect(bx, wellY + wellH - 2, boxW, 2, 0xFF88DDEE);

        int litSegs = (int)(bands[b] * numSegs + 0.5f);
        litSegs = std::max(0, std::min(numSegs, litSegs));

        int pkSeg = -1;
        if (peaks && peaks[b] > 0.03f) {
            pkSeg = (int)(peaks[b] * numSegs);
            pkSeg = std::max(0, std::min(numSegs - 1, pkSeg));
            if (pkSeg < litSegs) pkSeg = -1;
        }

        int segX = bx + 1;
        int segW = std::max(2, boxW - 2);

        for (int s = 0; s < numSegs; ++s) {
            int sy = sbot - 2 - s * 4;
            uint32_t col = 0xFF111133; // TC_OFF = $113
            if (s == pkSeg) {
                col = 0xFFEEFFFF; // TC_PEAK = $eff
            } else if (s < litSegs) {
                col = ledColors[trkLitIx[s]];
            }
            fillRect(segX, sy, segW, 3, col);
        }
    }
}

void PT4Graphics::draw8ChannelScopes(int x, int y, int w, int h, int numChans, const int16_t waves[32][512], int count, const bool* muted) {
    // 1. Authentic Amiga RTG title bar (y = 0..10)
    fillRect(x, y, w, 11, m_uiPalette[2]);
    drawLine(x, y, x + w - 2, y, m_uiPalette[1]);
    drawLine(x, y, x, y + 9, m_uiPalette[1]);
    drawLine(x + w - 1, y, x + w - 1, y + 10, m_uiPalette[0]);
    drawLine(x, y + 10, x + w - 1, y + 10, m_uiPalette[0]);
    char title[32];
    int chCount = std::max(1, std::min(32, numChans));
    std::snprintf(title, sizeof(title), "%dCH SCOPES", chCount);
    drawTextBold(x + (w - (int)std::strlen(title) * 7) / 2, y + 2, title);

    // Top-right Fullscreen / Windowed toggle square gadget
    int gx = x + w - 16;
    drawLine(gx, y, gx, y + 10, m_uiPalette[0]);
    drawLine(gx + 1, y, gx + 1, y + 9, m_uiPalette[1]);
    drawRect(gx + 4, y + 2, 8, 7, m_uiPalette[0]);
    fillRect(gx + 5, y + 3, 6, 5, m_uiPalette[1]);
    drawRect(gx + 6, y + 4, 4, 3, m_uiPalette[0]);

    int stageY = y + 11;
    int stageH = h - 13;
    fillRect(x, stageY, w, stageH, PT4Colors::Black);
    fillRect(x, y + h - 2, w, 1, m_uiPalette[2]);
    fillRect(x, y + h - 1, w, 1, m_uiPalette[0]);

    int rows = (chCount <= 8) ? 1 : 2;
    int cols = (rows == 1) ? chCount : ((chCount + 1) / 2);
    int gap = 3;
    int boxW = (w - 16 - (cols - 1) * gap) / cols;
    int boxH = (stageH - 12 - (rows - 1) * gap) / rows;
    int totalW = cols * boxW + (cols - 1) * gap;
    int startX = x + (w - totalW) / 2;

    for (int c = 0; c < chCount; ++c) {
        int r = c / cols;
        int col = c % cols;
        int bx = startX + col * (boxW + gap);
        int by = stageY + 6 + r * (boxH + gap);

        fillRect(bx, by, boxW, boxH, 0xFF000055);
        drawRect(bx, by, boxW, boxH, 0xFF335599);

        // Channel number in top-left corner of scope box (pt_RwdLabel)
        char lbl[4];
        std::snprintf(lbl, sizeof(lbl), "%d", c + 1);
        bool isMuted = muted && muted[c];
        drawPatternTextNarrow(bx + 3, by + 3, lbl, isMuted ? 0xFF335599 : 0xFF88DDEE, 1);

        int midY = by + boxH / 2;
        drawLine(bx + 1, midY, bx + boxW - 2, midY, 0xFF0000BB);

        if (isMuted) continue;

        int step = std::max(1, count / std::max(1, boxW - 2));

        for (int px = 0; px < boxW - 2; ++px) {
            int val = waves[c][(px * step) % count];
            int curY = midY - (val * (boxH / 2 - 4)) / 32768;
            curY = std::max(by + 2, std::min(by + boxH - 3, curY));

            int y0 = std::min(midY, curY);
            int y1 = std::max(midY, curY);
            if (val != 0) {
                for (int py = y0; py <= y1; ++py) {
                    setPixel(bx + 1 + px, py, 0xFFFFEE00);
                }
            }
        }
    }
}

void PT4Graphics::drawMultiChannelLineScopes(int x, int y, int w, int h, int numChans, const int16_t waves[32][512], int count, const float* levels, const bool* muted) {
    // Title bar + fullscreen square button
    fillRect(x, y, w, 11, m_uiPalette[2]);
    drawLine(x, y, x + w - 2, y, m_uiPalette[1]);
    drawLine(x, y, x, y + 9, m_uiPalette[1]);
    drawLine(x + w - 1, y, x + w - 1, y + 10, m_uiPalette[0]);
    drawLine(x, y + 10, x + w - 1, y + 10, m_uiPalette[0]);
    char title[32];
    std::snprintf(title, sizeof(title), "%dCH LINE SCOPES", numChans);
    drawTextBold(x + (w - (int)std::strlen(title) * 7) / 2, y + 2, title);

    int gx = x + w - 16;
    drawLine(gx, y, gx, y + 10, m_uiPalette[0]);
    drawLine(gx + 1, y, gx + 1, y + 9, m_uiPalette[1]);
    drawRect(gx + 4, y + 2, 8, 7, m_uiPalette[0]);
    fillRect(gx + 5, y + 3, 6, 5, m_uiPalette[1]);
    drawRect(gx + 6, y + 4, 4, 3, m_uiPalette[0]);

    int stageY = y + 11;
    int stageH = h - 13;
    fillRect(x, stageY, w, stageH, 0xFF101216);
    fillRect(x, y + h - 2, w, 1, m_uiPalette[2]);
    fillRect(x, y + h - 1, w, 1, m_uiPalette[0]);

    int chCount = std::max(1, std::min(32, numChans));
    int rows = (chCount <= 8) ? 1 : 2;
    int cols = (rows == 1) ? chCount : ((chCount + 1) / 2);

    int padX = 4;
    int padY = 4;
    int gap = 2;
    int boxW = (w - padX * 2 - (cols - 1) * gap) / cols;
    int boxH = (stageH - padY * 2 - (rows - 1) * gap) / rows;
    int startX = x + (w - (cols * boxW + (cols - 1) * gap)) / 2;

    for (int c = 0; c < chCount; ++c) {
        int r = c / cols;
        int col = c % cols;
        int bx = startX + col * (boxW + gap);
        int by = stageY + padY + r * (boxH + gap);

        fillRect(bx, by, boxW, boxH, 0xFF161920);
        drawRect(bx, by, boxW, boxH, 0xFF333944);

        // Subtle dotted grid inside each scope box
        for (int gy = by + 6; gy < by + boxH - 2; gy += 6) {
            for (int gx2 = bx + 4; gx2 < bx + boxW - 2; gx2 += 4) {
                setPixel(gx2, gy, 0xFF222730);
            }
        }

        bool isMuted = muted && muted[c];
        float lvl = (!isMuted && levels) ? std::max(0.0f, std::min(1.0f, levels[c])) : 0.0f;

        // Top-left channel name & bottom-left channel index ("01".."32")
        char chNum[4];
        std::snprintf(chNum, sizeof(chNum), "%02d", c + 1);
        uint32_t lblCol = isMuted ? 0xFF444A55 : (lvl > 0.35f ? 0xFF88EE66 : 0xFFAAAAAA);
        if (boxW >= 42) {
            char hdr[8];
            std::snprintf(hdr, sizeof(hdr), "CH%02d", c + 1);
            drawTextTight(bx + 3, by + 2, hdr, lblCol, 5);
        }
        drawTextTight(bx + 3, by + boxH - 7, chNum, lblCol, 5);

        // Thin 2px bottom/right level indicator if active
        if (lvl > 0.01f && boxW > 12) {
            int barW = (int)(lvl * (boxW - 18));
            fillRect(bx + 15, by + boxH - 4, barW, 2, (lvl > 0.75f) ? 0xFFEE5522 : 0xFF55DD44);
        }

        int midY = by + boxH / 2;
        drawLine(bx + 1, midY, bx + boxW - 2, midY, 0xFF2A303B);
        if (isMuted) continue;

        int waveW = boxW - 2;
        if (waveW <= 2 || count <= 0) continue;

        uint32_t waveCol = (lvl > 0.7f) ? 0xFF88FF66 : 0xFFFFFFFF;
        int prevY = midY;
        for (int px = 0; px < waveW; ++px) {
            int idx = (px * count) / waveW;
            int val = waves[c][idx];
            int curY = midY - (val * (boxH / 2 - 4)) / 32768;
            curY = std::max(by + 2, std::min(by + boxH - 3, curY));
            if (px > 0) {
                drawLine(bx + 1 + px - 1, prevY, bx + 1 + px, curY, waveCol);
            }
            prevY = curY;
        }
    }
}

void PT4Graphics::drawLineSpectrum(int x, int y, int w, int h, const float* bands, const float* peaks, int count) {
    fillRect(x, y, w, 11, m_uiPalette[2]);
    drawLine(x, y, x + w - 2, y, m_uiPalette[1]);
    drawLine(x, y, x, y + 9, m_uiPalette[1]);
    drawLine(x + w - 1, y, x + w - 1, y + 10, m_uiPalette[0]);
    drawLine(x, y + 10, x + w - 1, y + 10, m_uiPalette[0]);
    drawTextBold(x + (w - 13 * 7) / 2, y + 2, "LINE SPECTRUM");

    int gx = x + w - 16;
    drawLine(gx, y, gx, y + 10, m_uiPalette[0]);
    drawLine(gx + 1, y, gx + 1, y + 9, m_uiPalette[1]);
    drawRect(gx + 4, y + 2, 8, 7, m_uiPalette[0]);
    fillRect(gx + 5, y + 3, 6, 5, m_uiPalette[1]);
    drawRect(gx + 6, y + 4, 4, 3, m_uiPalette[0]);

    int stageY = y + 11;
    int stageH = h - 13;
    fillRect(x, stageY, w, stageH, 0xFF000033);
    fillRect(x, y + h - 2, w, 1, m_uiPalette[2]);
    fillRect(x, y + h - 1, w, 1, m_uiPalette[0]);

    // Subtle grid lines
    for (int gy = stageY + 20; gy < stageY + stageH - 6; gy += 24) {
        for (int gx2 = x + 6; gx2 < x + w - 6; gx2 += 4) setPixel(gx2, gy, 0xFF001166);
    }

    int numBars = std::max(2, std::min(count, 32));
    int innerX = x + 8;
    int innerW = w - 16;
    int baseY = stageY + stageH - 6;
    int maxH = stageH - 14;

    int prevX = innerX, prevY = baseY;
    int prevPkY = baseY;
    for (int b = 0; b < numBars; ++b) {
        int px = innerX + (b * innerW) / (numBars - 1);
        float v = std::max(0.0f, std::min(1.0f, bands[b]));
        int py = baseY - (int)(v * maxH);

        float pk = peaks ? std::max(0.0f, std::min(1.0f, peaks[b])) : v;
        int pky = baseY - (int)(pk * maxH);

        if (b > 0) {
            // Interpolated shaded fill under spectrum curve
            int dx = std::max(1, px - prevX);
            for (int sx = prevX; sx <= px; ++sx) {
                float t = (float)(sx - prevX) / (float)dx;
                int iy = prevY + (int)((py - prevY) * t);
                drawLine(sx, iy, sx, baseY, 0xFF004433);
            }
            drawLine(prevX, prevPkY, px, pky, 0xFF88DDEE);
            drawLine(prevX, prevY, px, py, 0xFFCCFF00);
            drawLine(prevX, prevY + 1, px, py + 1, 0xFF66AA00);
        }
        prevX = px;
        prevY = py;
        prevPkY = pky;
    }
    drawLine(innerX, baseY, innerX + innerW, baseY, 0xFF88DDEE);
}

void PT4Graphics::drawStereoLineScope(int x, int y, int w, int h, const int16_t* left, const int16_t* right, int count) {
    fillRect(x, y, w, 11, m_uiPalette[2]);
    drawLine(x, y, x + w - 2, y, m_uiPalette[1]);
    drawLine(x, y, x, y + 9, m_uiPalette[1]);
    drawLine(x + w - 1, y, x + w - 1, y + 10, m_uiPalette[0]);
    drawLine(x, y + 10, x + w - 1, y + 10, m_uiPalette[0]);
    drawTextBold(x + (w - 11 * 7) / 2, y + 2, "STEREO LINE");

    int gx = x + w - 16;
    drawLine(gx, y, gx, y + 10, m_uiPalette[0]);
    drawLine(gx + 1, y, gx + 1, y + 9, m_uiPalette[1]);
    drawRect(gx + 4, y + 2, 8, 7, m_uiPalette[0]);
    fillRect(gx + 5, y + 3, 6, 5, m_uiPalette[1]);
    drawRect(gx + 6, y + 4, 4, 3, m_uiPalette[0]);

    int stageY = y + 11;
    int stageH = h - 13;
    fillRect(x, stageY, w, stageH, 0xFF000044);
    fillRect(x, y + h - 2, w, 1, m_uiPalette[2]);
    fillRect(x, y + h - 1, w, 1, m_uiPalette[0]);

    int halfH = stageH / 2;
    int midL = stageY + halfH / 2;
    int midR = stageY + halfH + halfH / 2;
    drawLine(x + 4, stageY + halfH, x + w - 5, stageY + halfH, 0xFF335599);
    drawLine(x + 4, midL, x + w - 5, midL, 0xFF002266);
    drawLine(x + 4, midR, x + w - 5, midR, 0xFF002266);

    drawPatternTextNarrow(x + 6, stageY + 4, "L", 0xFF88DDEE, 0);
    drawPatternTextNarrow(x + 6, stageY + halfH + 4, "R", 0xFFFFEE00, 0);

    if (!left || !right || count <= 0) return;
    int maxAbs = 1;
    for (int i = 0; i < count; ++i) {
        int al = std::abs((int)left[i]);
        int ar = std::abs((int)right[i]);
        if (al > maxAbs) maxAbs = al;
        if (ar > maxAbs) maxAbs = ar;
    }
    // Gentle auto-gain (1x..3.2x) so stereo waveforms stay clear without clipping
    float gain = std::min(3.2f, 26000.0f / (float)std::max(8000, maxAbs));

    int waveX = x + 16;
    int waveW = w - 22;
    int prevYL = midL, prevYR = midR;
    for (int px = 0; px < waveW; ++px) {
        int idx = (px * count) / waveW;
        int sl = (int)((float)left[idx] * gain);
        int sr = (int)((float)right[idx] * gain);
        int curYL = std::max(stageY + 2, std::min(stageY + halfH - 2, midL - (sl * (halfH / 2 - 4)) / 32768));
        int curYR = std::max(stageY + halfH + 2, std::min(stageY + stageH - 2, midR - (sr * (halfH / 2 - 4)) / 32768));
        if (px > 0) {
            drawLine(waveX + px - 1, prevYL, waveX + px, curYL, 0xFF00FF88);
            drawLine(waveX + px - 1, prevYR, waveX + px, curYR, 0xFFFFEE00);
        }
        prevYL = curYL;
        prevYR = curYR;
    }
}

void PT4Graphics::drawInTrackVU(int x, int y, int w, int h, float level) {
    if (level <= 0.01f || w <= 0 || h <= 0) return;

    level = std::min(1.0f, level);
    int litH = std::max(1, (int)(level * h + 0.5f));

    for (int i = 0; i < litH; ++i) {
        int py = y + h - 1 - i;
        float r = (float)i / (float)h;

        // Exact Amiga Copper VU gradient (green -> lime -> yellow -> orange -> red)
        int cr, cg, cb = 0;
        if (r < 0.45f) {
            float t = r / 0.45f;
            cr = (int)(t * 220.0f);
            cg = 140 + (int)(t * 100.0f);
        } else if (r < 0.78f) {
            float t = (r - 0.45f) / 0.33f;
            cr = 235;
            cg = 235 - (int)(t * 130.0f);
        } else {
            float t = (r - 0.78f) / 0.22f;
            cr = 235 - (int)(t * 35.0f);
            cg = std::max(0, 105 - (int)(t * 105.0f));
        }

        // Ribbed copper scanline effect + 3D left highlight / right shadow (pt_TrkVuPx: 2px light, mid, 2px dark)
        int edgeW = (w >= 10) ? 2 : 1;
        for (int dx = 0; dx < w; ++dx) {
            int pr = cr, pg = cg, pb = cb;
            if (dx < edgeW) {
                // Left highlight edge
                pr = std::min(255, pr + 45);
                pg = std::min(255, pg + 45);
                pb = std::min(255, pb + 30);
            } else if (dx >= w - edgeW) {
                // Right shadow edge
                pr = (pr * 55) / 100;
                pg = (pg * 55) / 100;
            }
            setPixel(x + dx, py, 0xFF000000U | ((uint32_t)pr << 16) | ((uint32_t)pg << 8) | (uint32_t)pb);
        }
    }
}

void PT4Graphics::present(HDC hdc, int destX, int destY, int destW, int destH) {
    if (destW <= 0 || destH <= 0) return;
    // Double buffered: the (slow, large) stretch goes to an off-screen bitmap and reaches the window in one
    // BitBlt. Stretching straight onto the window DC shows half finished frames (flicker) at big resolutions.
    static HDC memDC = nullptr;
    static HBITMAP memBmp = nullptr, oldBmp = nullptr;
    static int memW = 0, memH = 0;
    if (!memDC || memW != destW || memH != destH) {
        if (memDC) {
            SelectObject(memDC, oldBmp);
            DeleteObject(memBmp);
            DeleteDC(memDC);
            memDC = nullptr; memBmp = nullptr;
        }
        memDC = CreateCompatibleDC(hdc);
        memBmp = CreateCompatibleBitmap(hdc, destW, destH);
        if (!memDC || !memBmp) {
            if (memBmp) DeleteObject(memBmp);
            if (memDC) DeleteDC(memDC);
            memDC = nullptr; memBmp = nullptr; memW = memH = 0;
        } else {
            oldBmp = (HBITMAP)SelectObject(memDC, memBmp);
            memW = destW; memH = destH;
        }
    }
    HDC target = memDC ? memDC : hdc;
    int tx = memDC ? 0 : destX, ty = memDC ? 0 : destY;
    SetStretchBltMode(target, COLORONCOLOR);
    StretchDIBits(
        target,
        tx, ty, destW, destH,
        0, 0, PT4_SCREEN_WIDTH, PT4_SCREEN_HEIGHT,
        m_buffer.data(),
        &m_bmi,
        DIB_RGB_COLORS,
        SRCCOPY
    );
    if (memDC) BitBlt(hdc, destX, destY, destW, destH, memDC, 0, 0, SRCCOPY);
}

void PT4Graphics::presentRect(HDC hdc, int destX, int destY, int destW, int destH, int srcW, int srcH) {
    if (destW <= 0 || destH <= 0 || srcW <= 0 || srcH <= 0) return;
    srcW = std::min(srcW, PT4_SCREEN_WIDTH);
    srcH = std::min(srcH, PT4_SCREEN_HEIGHT);
    m_subBuffer.resize((size_t)srcW * (size_t)srcH);
    for (int r = 0; r < srcH; ++r) {
        std::memcpy(m_subBuffer.data() + (size_t)r * srcW,
                    m_buffer.data() + (size_t)r * PT4_SCREEN_WIDTH,
                    (size_t)srcW * sizeof(uint32_t));
    }
    BITMAPINFO bmi = m_bmi;
    bmi.bmiHeader.biWidth = srcW;
    bmi.bmiHeader.biHeight = -srcH;

    static HDC memDC = nullptr;
    static HBITMAP memBmp = nullptr, oldBmp = nullptr;
    static int memW = 0, memH = 0;
    if (!memDC || memW != destW || memH != destH) {
        if (memDC) {
            SelectObject(memDC, oldBmp);
            DeleteObject(memBmp);
            DeleteDC(memDC);
            memDC = nullptr; memBmp = nullptr;
        }
        memDC = CreateCompatibleDC(hdc);
        memBmp = CreateCompatibleBitmap(hdc, destW, destH);
        if (!memDC || !memBmp) {
            if (memBmp) DeleteObject(memBmp);
            if (memDC) DeleteDC(memDC);
            memDC = nullptr; memBmp = nullptr; memW = memH = 0;
        } else {
            oldBmp = (HBITMAP)SelectObject(memDC, memBmp);
            memW = destW; memH = destH;
        }
    }
    HDC target = memDC ? memDC : hdc;
    int tx = memDC ? 0 : destX, ty = memDC ? 0 : destY;
    SetStretchBltMode(target, COLORONCOLOR);
    StretchDIBits(
        target,
        tx, ty, destW, destH,
        0, 0, srcW, srcH,
        m_subBuffer.data(),
        &bmi,
        DIB_RGB_COLORS,
        SRCCOPY
    );
    if (memDC) BitBlt(hdc, destX, destY, destW, destH, memDC, 0, 0, SRCCOPY);
}
