/* SPDX-License-Identifier: GPL-2.0-or-later */
/* SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise */

/*
 * flipSID's FreeType options (FT_CONFIG_OPTIONS_H): the stock ftoption.h with the parts
 * we don't compile turned off, so the headers agree with the module list and no source
 * file reaches for a module that isn't there. ImGui loads fonts from memory and asks for
 * gray or monochrome bitmaps of TrueType and CFF outlines; everything else is off.
 */

#ifndef FLIPSID_FTOPTION_H_
#define FLIPSID_FTOPTION_H_

#include <freetype/config/ftoption.h>

/* No file streams: faces come from memory (FT_New_Memory_Face). */
#define FT_CONFIG_OPTION_DISABLE_STREAM_SUPPORT

/* No compressed font files (gzip, LZW), so no zlib. WOFF needs zlib and is out too. */
#undef FT_CONFIG_OPTION_USE_LZW
#undef FT_CONFIG_OPTION_USE_ZLIB

/* No environment variables (FREETYPE_PROPERTIES): our settings decide the rendering. */
#undef FT_CONFIG_OPTION_ENVIRONMENT_PROPERTIES

/* Classic Mac font containers (resource forks, dfont) and incremental loading: not a
   format a theme would bring. */
#undef FT_CONFIG_OPTION_MAC_FONTS
#undef FT_CONFIG_OPTION_GUESSING_EMBEDDED_RFORK
#undef FT_CONFIG_OPTION_INCREMENTAL

/* No OpenType SVG glyphs (ImGui would need an SVG renderer for them), no colour layers,
   no embedded bitmaps: the UI is monochrome text. */
#undef FT_CONFIG_OPTION_SVG
#undef TT_CONFIG_OPTION_COLOR_LAYERS
#undef TT_SUPPORT_COLRV1
#undef TT_CONFIG_OPTION_EMBEDDED_BITMAPS
#undef TT_CONFIG_OPTION_BDF

/* No variable fonts: ImGui can't set axes, so a variable font renders at its default
   instance either way. */
#undef TT_CONFIG_OPTION_GX_VAR_SUPPORT
#undef TT_CONFIG_OPTION_VARC

/* The auto-hinter's CJK and Indic scripts: the bundled fonts are Latin (DESIGN §5.5). A
   fallback font for other scripts would turn these back on. */
#undef AF_CONFIG_OPTION_CJK
#undef AF_CONFIG_OPTION_INDIC

#endif /* FLIPSID_FTOPTION_H_ */
