#ifndef __LAYOUT_H__
#define __LAYOUT_H__

#include "lvgl/lvgl.h"

namespace KLayout {
  // Spreads a flex column's visible children over its height, never closer
  // than min_gap.
  //
  // LVGL's SPACE_EVENLY and SPACE_BETWEEN divide a shortfall into negative
  // gaps, so a column that does not quite fit draws each label over the item
  // below it. A fixed gap does not overlap, but it has to be guessed for one
  // font, and a guess made against the simulator's font put Back off the
  // bottom of the printer's screen (docs/audit.md M12). This works the gap
  // out from what is actually there each time the layout runs, and when even
  // min_gap does not fit it leaves the column to scroll, which it must allow.
  //
  // The column should be LV_FLEX_FLOW_COLUMN with main alignment START.
  void fit_column(lv_obj_t *col, lv_coord_t min_gap);
}

#endif // __LAYOUT_H__
