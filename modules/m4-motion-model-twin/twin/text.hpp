// Text on the 3D picture, for the twin's window and the phone app. Sizes and places are in units;
// set_text_scale() says how many pixels a unit has.
#pragma once
#include <string>

#include "colours.hpp"
#include "raylib.h"

namespace m4 {

inline Color colour(unsigned rgb, int alpha = 255) {
    return {static_cast<unsigned char>(rgb >> 16), static_cast<unsigned char>(rgb >> 8),
            static_cast<unsigned char>(rgb), static_cast<unsigned char>(alpha)};
}

void set_text_scale(float pixels_per_unit);
float text_width(const std::string& text, int size);
// Writes on the base line y and returns where the text ends; `align` is the share of the text that
// lies left of x. A size is the height of the letters' square, as in a text program.
float write(const std::string& text, float x, float y, int size, Color c, float align = 0);

}  // namespace m4
