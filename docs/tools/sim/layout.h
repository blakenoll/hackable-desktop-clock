// Label geometry check for the host renders: for each shot, notes pairs of visible labels whose text overlaps and
// text reaching outside the round screen. Boxes are approximate, so compare.py only reports what is new against the
// base branch. Text drawn any other way (canvas, arc letters) is not seen.
#pragma once
#include <lvgl.h>
#include <misc/lv_text_private.h>
#include <stdio.h>
#include <string>
#include <vector>

struct TextBox { int x1, y1, x2, y2; std::string text; };

static void collectText(lv_obj_t *o, std::vector<TextBox> &out) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || lv_obj_get_style_opa(o, LV_PART_MAIN) < 40) return;
  if (lv_obj_check_type(o, &lv_label_class) && lv_obj_get_style_text_opa(o, LV_PART_MAIN) >= 40) {
    const char *s = lv_label_get_text(o);
    if (s && s[strspn(s, " \n")]) {
      lv_area_t a;
      lv_obj_get_coords(o, &a);
      lv_point_t size;
      lv_text_get_size_internal(&size, s, lv_obj_get_style_text_font(o, LV_PART_MAIN),
                                lv_obj_get_style_text_letter_space(o, LV_PART_MAIN),
                                lv_obj_get_style_text_line_space(o, LV_PART_MAIN), lv_area_get_width(&a), LV_TEXT_FLAG_NONE);
      int w = LV_MIN(size.x, lv_area_get_width(&a)), h = LV_MIN(size.y, lv_area_get_height(&a));
      lv_text_align_t al = lv_obj_get_style_text_align(o, LV_PART_MAIN);
      int x = a.x1;
      if (al == LV_TEXT_ALIGN_CENTER) x += (lv_area_get_width(&a) - w) / 2;
      if (al == LV_TEXT_ALIGN_RIGHT) x += lv_area_get_width(&a) - w;
      int pad = h / 5;  // line height includes empty space above and below the glyphs
      std::string t;
      for (const char *c = s; *c; c++) t += (*c == '\n' || *c == '\t') ? ' ' : *c;
      out.push_back({x, a.y1 + pad, x + w - 1, a.y1 + h - 1 - pad, t});
    }
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) collectText(lv_obj_get_child(o, i), out);
}

static void checkLayout(FILE *f, const char *shot) {
  std::vector<TextBox> b;
  lv_obj_update_layout(lv_screen_active());
  collectText(lv_screen_active(), b);
  collectText(lv_layer_top(), b);
  for (size_t i = 0; i < b.size(); i++) {
    for (int c = 0; c < 4; c++) {
      float dx = (c & 1 ? b[i].x2 : b[i].x1) - 119.5f, dy = (c & 2 ? b[i].y2 : b[i].y1) - 119.5f;
      if (dx * dx + dy * dy > 121.0f * 121.0f) {
        fprintf(f, "%s: \"%s\" reaches outside the circle\n", shot, b[i].text.c_str());
        break;
      }
    }
    for (size_t j = i + 1; j < b.size(); j++) {
      int w = LV_MIN(b[i].x2, b[j].x2) - LV_MAX(b[i].x1, b[j].x1), h = LV_MIN(b[i].y2, b[j].y2) - LV_MAX(b[i].y1, b[j].y1);
      if (w >= 1 && h >= 1) fprintf(f, "%s: \"%s\" overlaps \"%s\"\n", shot, b[i].text.c_str(), b[j].text.c_str());
    }
  }
}
