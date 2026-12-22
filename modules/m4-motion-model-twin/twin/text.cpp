#include "text.hpp"

#include <cmath>
#include <map>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "external/stb_truetype.h"  // comes with raylib

#include "config.hpp"

namespace m4 {

namespace {

float scale = 1;

// A typeface. raylib draws its letters; where each letter stands is worked out
// here, because raylib rounds the spaces to whole pixels and ignores the pairs that belong closer
// together, such as "Wa" and "Ta".
struct Typeface {
    std::string file;
    stbtt_fontinfo shapes{};
    float ascent = 0, height = 0;  // of a text of size 1
    std::map<int, Font> sizes;     // the letters as pictures, by size in pixels

    explicit Typeface(const char* name) : file(read_file(MODULE_DIR / "twin/fonts" / name)) {
        stbtt_InitFont(&shapes, data(), 0);
        int up, down, gap;
        stbtt_GetFontVMetrics(&shapes, &up, &down, &gap);
        ascent = up * unit();
        height = (up - down) * unit();
    }
    const unsigned char* data() const {
        return reinterpret_cast<const unsigned char*>(file.data());
    }
    float unit() const { return stbtt_ScaleForMappingEmToPixels(&shapes, 1); }
    const Font& pictures(int size) {
        // Twice as large as on the screen: the letters may stand between two pixels.
        const int pixels = int(std::lround(size * height * scale * 2));
        auto [place, is_new] = sizes.try_emplace(pixels);
        if (is_new) {
            std::vector<int> letters;  // also the Turkish ones, for file names
            for (int letter = 0x20; letter < 0x180; ++letter)
                letters.push_back(letter);
            place->second = LoadFontFromMemory(".otf", data(), int(file.size()), pixels,
                                               letters.data(), int(letters.size()));
            SetTextureFilter(place->second.texture, TEXTURE_FILTER_BILINEAR);
        }
        return place->second;
    }
    // Calls each(letter, x) for every letter and returns the width, all for size 1.
    template <class Each>
    float set(const std::string& text, Each each) {
        auto is_digit = [](int letter) {
            return letter >= '0' && letter <= '9';
        };
        float x = 0;
        int before = 0;
        for (int i = 0, length = 0; i < int(text.size()); i += length) {
            const int letter = GetCodepointNext(text.c_str() + i, &length);
            // Digits keep their places: otherwise a changing number would tremble.
            if (before && !(is_digit(before) && is_digit(letter)))
                x += stbtt_GetCodepointKernAdvance(&shapes, before, letter) * unit();
            each(letter, x);
            int width, left;
            stbtt_GetCodepointHMetrics(&shapes, letter, &width, &left);
            x += width * unit();
            before = letter;
        }
        return x;
    }
};

// Helvetica, as TeX Gyre Heros: bold for the large texts, regular for all others.
Typeface& typeface(int size) {
    static Typeface regular("texgyreheros-regular.otf"), bold("texgyreheros-bold.otf");
    return size > 30 ? bold : regular;
}

}  // namespace

void set_text_scale(float pixels_per_unit) {
    scale = pixels_per_unit;
}

float text_width(const std::string& text, int size) {
    return size * typeface(size).set(text, [](int, float) {});
}

float write(const std::string& text, float x, float y, int size, Color c, float align) {
    const float width = text_width(text, size);
    x -= align * width;
    Typeface& face = typeface(size);
    const Font& pictures = face.pictures(size);
    const float top = std::round((y - size * face.ascent) * scale) / scale;
    face.set(text, [&](int letter, float at) {
        DrawTextCodepoint(pictures, letter, {x + at * size, top}, size * face.height, c);
    });
    return x + width;
}

}  // namespace m4
