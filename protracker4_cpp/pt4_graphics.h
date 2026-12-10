#ifndef PT4_GRAPHICS_H
#define PT4_GRAPHICS_H

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <stdint.h>
#include <windows.h>
#include <string>
#include <vector>
#include <memory>

#define PT4_SCREEN_WIDTH  1280
#define PT4_SCREEN_HEIGHT 360

// Color palette definitions
namespace PT4Colors {
    const uint32_t Black      = 0xFF000000;
    const uint32_t DarkGrey   = 0xFF444444;
    const uint32_t MidGrey    = 0xFF999999;
    const uint32_t LightGrey  = 0xFFEEEEEE;
    const uint32_t White      = 0xFFFFFFFF;
    const uint32_t Blue       = 0xFF0000BB;
    const uint32_t DarkBlue   = 0xFF000055;
    const uint32_t Cyan       = 0xFF88DDEE;
    const uint32_t Green      = 0xFF00DD44;
    const uint32_t Yellow     = 0xFFEEEE00;
    const uint32_t Orange     = 0xFFFF8800;
    const uint32_t Red        = 0xFFEE0000;
    const uint32_t DarkRed    = 0xFF550000;
    const uint32_t CursorRow  = 0xFF999999;
    const uint32_t ScopeWave  = 0xFFFFEE00;
    const uint32_t ScopeBg    = 0xFF000055;
    const uint32_t PatternBg  = 0xFF000055;
}

class PT4Graphics {
public:
    PT4Graphics();
    ~PT4Graphics();

    void clear(uint32_t color = PT4Colors::Black);
    void setPixel(int x, int y, uint32_t color);
    uint32_t getPixel(int x, int y) const;

    void drawLine(int x1, int y1, int x2, int y2, uint32_t color);
    void drawRect(int x, int y, int w, int h, uint32_t color);
    void fillRect(int x, int y, int w, int h, uint32_t color);
    void invertRect(int x, int y, int w, int h);

    // Amiga ProTracker Font rendering
    void drawChar(int x, int y, char c, uint32_t color);
    void drawText(int x, int y, const char* text, uint32_t color);
    void drawText(int x, int y, const std::string& text, uint32_t color);
    void drawTextTight(int x, int y, const char* text, uint32_t color, int spacing = 6);
    void drawCharBold(int x, int y, char c);
    void drawTextBold(int x, int y, const char* text);
    void drawPatternTextWide(int x, int y, const char* text, uint32_t color, int fontIdx = 1);
    void drawPatternTextNarrow(int x, int y, const char* text, uint32_t color, int fontIdx = 1);

    // Assets blitting
    void drawMainscreen();
    void drawHelpscreen();
    void blitIndexedBitmap(int dstX, int dstY, int w, int h, const uint8_t* pixels, bool mapAccentToDark = false);
    void blitIndexedBitmapScaledX2(int dstX, int dstY, int srcY, int w, int h, int srcStride, const uint8_t* pixels);

    // Visualizers
    void drawScope(int x, int y, int w, int h, const int16_t* wave, int count, uint32_t waveColor = PT4Colors::ScopeWave);
    void drawVUMeter(int x, int y, int w, int h, float peak);
    void drawSpectrumAnalyzer(int x, int y, int w, int h, const float* bands, const float* peaks, int count);
    void draw8ChannelScopes(int x, int y, int w, int h, int numChans, const int16_t waves[32][512], int count, const bool* muted);
    void drawMultiChannelLineScopes(int x, int y, int w, int h, int numChans, const int16_t waves[32][512], int count, const float* levels, const bool* muted);
    void drawLineSpectrum(int x, int y, int w, int h, const float* bands, const float* peaks, int count);
    void drawStereoLineScope(int x, int y, int w, int h, const int16_t* left, const int16_t* right, int count);
    void drawInTrackVU(int x, int y, int w, int h, float level);

    // Amiga ProTracker Button drawing
    void drawAmigaButton(int x, int y, int w, int h, const char* text, bool inverted = false, uint32_t textColor = PT4Colors::Black);

    // Theme / Palette management
    void setThemePreset(int presetIdx);
    void setPaletteColor(int idx, uint32_t color);
    uint32_t getPaletteColor(int idx) const;
    uint32_t getPatternBg() const { return m_patternBg; }
    void setPatternBg(uint32_t color) { m_patternBg = color; }

    // Output to Win32 GDI Device Context
    void present(HDC hdc, int destX, int destY, int destW, int destH);
    void presentRect(HDC hdc, int destX, int destY, int destW, int destH, int srcW, int srcH);

    const uint32_t* getBuffer() const { return m_buffer.data(); }
    uint32_t* getBuffer() { return m_buffer.data(); }

private:
    std::vector<uint32_t> m_buffer;
    std::vector<uint32_t> m_subBuffer;
    BITMAPINFO m_bmi;
    uint32_t m_uiPalette[4];
    uint32_t m_patternBg;
};

#endif // PT4_GRAPHICS_H
