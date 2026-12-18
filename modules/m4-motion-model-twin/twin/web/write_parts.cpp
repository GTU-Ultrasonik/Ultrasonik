// Runs during the build: writes the parts of the rig as a C++ table for the browser twin, so the
// window and the browser show the same rig, both from config/dimension_sheet.json.
#include "rig.hpp"

int main(int count, char** values) {
    if (count != 2)
        return 2;
    std::string text =
        "// Written by write_parts.cpp from the dimension sheet.\nconst WebPart PARTS[] = {\n";
    for (const m4::Part& p : m4::build_rig(m4::load_sheet())) {
        text +=
            m4::format("    {\"%s\", %d, {%.3ff, %.3ff, %.3ff}, {%.3ff, %.3ff, %.3ff}, 0x%06xu},\n",
                       p.name.c_str(), int(p.shape), p.centre.x, p.centre.y, p.centre.z, p.size.x,
                       p.size.y, p.size.z, p.colour);
    }
    m4::write_file(m4::fs::u8path(values[1]), text + "};\n");
}
