#include "layout.h"
#include "event_guard.h"

#include <cstdint>

namespace {
  void refit(lv_obj_t *col, lv_coord_t min_gap) {
    lv_coord_t used = 0;
    uint32_t n = 0;
    uint32_t count = lv_obj_get_child_cnt(col);
    for (uint32_t i = 0; i < count; i++) {
      lv_obj_t *child = lv_obj_get_child(col, i);
      if (!lv_obj_is_layout_positioned(child)) {
	continue;
      }
      used += lv_obj_get_height(child);
      n++;
    }
    if (n < 2) {
      return;
    }

    lv_coord_t gap = (lv_obj_get_content_height(col) - used) / (lv_coord_t)(n - 1);
    if (gap < min_gap) {
      gap = min_gap;
    }

    // Only on a change. Setting pad_row marks the layout dirty and the layout
    // fires LV_EVENT_LAYOUT_CHANGED again, so writing it unconditionally would
    // never settle. The second pass computes the same gap and stops here.
    if (lv_obj_get_style_pad_row(col, LV_PART_MAIN) != gap) {
      lv_obj_set_style_pad_row(col, gap, LV_PART_MAIN);
    }
  }
}

void KLayout::fit_column(lv_obj_t *col, lv_coord_t min_gap) {
  lv_obj_set_style_pad_row(col, min_gap, LV_PART_MAIN);
  // The gap rides in user_data as an integer, so no allocation has to outlive
  // the widget.
  void *ud = (void *)(intptr_t)min_gap;
  auto cb = [](lv_event_t *e) {
    KGuard::event("KLayout::fit_column", [&] {
      refit(lv_event_get_current_target(e),
	    (lv_coord_t)(intptr_t)lv_event_get_user_data(e));
    });
  };
  lv_obj_add_event_cb(col, cb, LV_EVENT_SIZE_CHANGED, ud);
  lv_obj_add_event_cb(col, cb, LV_EVENT_LAYOUT_CHANGED, ud);
}
