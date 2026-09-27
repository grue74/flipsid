// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/ui/embedded_fonts.h>
#include <flipsid/ui/fonts.h>

#include <cstdio>
#include <span>

namespace flipsid::ui {
namespace {

Fonts loaded;

ImFont* addFont(ImFontAtlas& atlas, std::span<const unsigned char> data, const char* name,
                float size)
{
    ImFontConfig config;
    // The data lives in the binary for the whole run, and ImGui 1.92 keeps reading it to
    // rasterize new sizes on demand.
    config.FontDataOwnedByAtlas = false;
    std::snprintf(config.Name, sizeof(config.Name), "%s", name);
    // ImGui takes void* but only reads the data when it doesn't own it.
    return atlas.AddFontFromMemoryTTF(const_cast<unsigned char*>(data.data()),
                                      static_cast<int>(data.size()), size, &config);
}

} // namespace

bool loadFonts(ImFontAtlas& atlas)
{
    loaded.regular = addFont(atlas, embedded::interRegular, "Inter Regular", bodyFontSize);
    loaded.semiBold = addFont(atlas, embedded::interSemiBold, "Inter SemiBold", headingFontSize);
    loaded.mono = addFont(atlas, embedded::jetBrainsMonoRegular, "JetBrains Mono", monoFontSize);
    return loaded.regular && loaded.semiBold && loaded.mono;
}

const Fonts& fonts()
{
    return loaded;
}

} // namespace flipsid::ui
