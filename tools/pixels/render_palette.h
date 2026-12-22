/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout Paint.
 *
 * Ghoti.io Layout Paint is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * Ghoti.io Layout Paint is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * What the renderer answers the painter's `palette_values` callback with: the `@font-palette-values` rule of the document, for the family
 * the face was loaded as (render.c's table of pinned fonts), found in the document's resource rules, with each `override-colors` color
 * read from its text. Included by render.c after the font table.
 */

#define RP_MAX_OVERRIDES 64

static GMARK_CSSOM_Document * g_rp_doc;
static GLAYPAINT_PaletteOverride g_rp_overrides[RP_MAX_OVERRIDES];

static GMARK_CSS_Color * g_rp_colors[RP_MAX_OVERRIDES];

/* The sRGB color of the text of one `<color>`; false where it is not sRGB, `kept` then holding the parsed color for the painter. */
static bool rp_color(const GMARK_CSS_String * text, double rgba[4], GMARK_CSS_Color ** kept) {
  GMARK_CSS_Parse_Options po = gmark_css_parse_options_default();
  GMARK_CSS_Tree * tree = NULL;
  GMARK_CSS_Color_Options co = gmark_css_color_options_default();
  GMARK_CSS_Color * color = NULL;
  bool valid = false, ok = false;
  if (gmark_css_parse_component_value(text->data, text->length, &po, &tree, NULL) != GMARK_CSS_OK || !tree) {
    return false;
  }
  if (tree->value_count == 1 && gmark_css_color_parse(&tree->values[0], &co, &valid, &color, NULL) == GMARK_CSS_OK && valid) {
    double v[4];
    if (gmark_css_color_srgb(color, v)) {
      rgba[0] = v[0] / 255.0;
      rgba[1] = v[1] / 255.0;
      rgba[2] = v[2] / 255.0;
      rgba[3] = v[3];
      ok = true;
    }
  }
  if (!ok && valid) {
    *kept = color;
    color = NULL;
  }
  gmark_css_color_free(color);
  gmark_css_tree_free(tree);
  return ok;
}

static GLAYPAINT_Result rp_palette_values(void * user, const GFNT_Face * face, const char * name, size_t length, uint32_t context,
    GLAYPAINT_PaletteValues * out, bool * found) {
  const GMARK_CSS_Atrule_Set * set = NULL;
  const GMARK_CSS_Palette_Values * pv;
  const char * family = wf_family(face);
  char key[256];
  size_t key_length;
  (void)user;
  *found = false;
  for (size_t k = 0; k < g_font_count && !family; k++) {
    if (g_fonts[k].face == face) {
      family = g_fonts[k].family;
    }
  }
  if (!family || !g_rp_doc || gmark_cssom_document_resource_rules(g_rp_doc, context, &set, NULL) != GMARK_CSS_OK || !set) {
    return GLAYPAINT_OK;
  }
  key_length = gmark_css_atrule_set_family_key(family, strlen(family), key, sizeof key);
  /* A name of no characters is a name. */
  if ((!key_length && *family) || !(pv = gmark_css_atrule_set_palette_values_in(set, name, length, key, key_length, NULL))) {
    return GLAYPAINT_OK;
  }
  memset(out, 0, sizeof *out);
  switch (pv->base_kind) {
    case GMARK_CSS_BASE_PALETTE_LIGHT: out->base = GLAYPAINT_PALETTE_BASE_LIGHT; break;
    case GMARK_CSS_BASE_PALETTE_DARK: out->base = GLAYPAINT_PALETTE_BASE_DARK; break;
    case GMARK_CSS_BASE_PALETTE_INDEX: out->base = GLAYPAINT_PALETTE_BASE_INDEX; out->base_index = pv->base_index; break;
    default: out->base = GLAYPAINT_PALETTE_BASE_NORMAL; break;
  }
  if (pv->override_count > RP_MAX_OVERRIDES) {
    die("@font-palette-values", "more override-colors than the renderer keeps");
  }
  for (size_t i = 0; i < pv->override_count; i++) {
    g_rp_overrides[i].index = pv->overrides[i].index;
    gmark_css_color_free(g_rp_colors[i]);
    g_rp_colors[i] = NULL;
    g_rp_overrides[i].srgb = rp_color(&pv->overrides[i].color, g_rp_overrides[i].rgba, &g_rp_colors[i]);
    g_rp_overrides[i].color = g_rp_colors[i];
  }
  out->overrides = g_rp_overrides;
  out->override_count = pv->override_count;
  *found = true;
  return GLAYPAINT_OK;
}
