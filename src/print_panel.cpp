#include "print_panel.h"
#include "i18n.h"
#include "file_panel.h"
#include "state.h"
#include "utils.h"
#include "spdlog/spdlog.h"

#include <algorithm>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

LV_IMG_DECLARE(info_img);
LV_IMG_DECLARE(print);
LV_IMG_DECLARE(back);

#define SORTED_BY_NAME 1 << 0
#define SORTED_BY_MODIFIED  1 << 1

PrintPanel::PrintPanel(KWebSocketClient &websocket, std::mutex &lock, PrintStatusPanel &ps)
  : NotifyConsumer(lock)
  , ws(websocket)
  , files_cont(lv_obj_create(lv_scr_act()))
  , prompt_cont(lv_obj_create(lv_scr_act()))
  , msgbox(lv_obj_create(prompt_cont))
  , job_btn(lv_btn_create(msgbox))
  , cancel_btn(lv_btn_create(msgbox))
  , queue_btn(lv_btn_create(msgbox))
  , left_cont(lv_obj_create(files_cont))
  , file_table_btns(lv_obj_create(left_cont))
  , refresh_btn(lv_btn_create(file_table_btns))
  , modified_sort_btn(lv_btn_create(file_table_btns))
  , az_sort_btn(lv_btn_create(file_table_btns))
  , file_table(lv_table_create(left_cont))
  , file_view(lv_obj_create(files_cont))
  , status_btn(file_view, &info_img, tr("Status"), &PrintPanel::_handle_status_btn, this)
  , print_btn(file_view, &print, tr("Print"), &PrintPanel::_handle_print_callback, this)
  , back_btn(file_view, &back, tr("Back"), &PrintPanel::_handle_back_btn, this)
  , root("", "", 0)
  , cur_dir(&root)
  , cur_file(NULL)
  , file_panel(file_view)
  , print_status(ps)
  , sort_column(SORTED_BY_MODIFIED)
  , sort_reversed(true)
  , refresh_pending(false)
  , refresh_timer(NULL)
{
  spdlog::trace("building print panel");
  lv_obj_move_background(files_cont);

  lv_obj_set_size(files_cont, LV_PCT(100), LV_PCT(100));
  lv_obj_clear_flag(files_cont, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(files_cont, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_all(files_cont, 0, 0);

  // left side cont
  lv_obj_set_size(left_cont, LV_PCT(50), LV_PCT(100));
  lv_obj_clear_flag(left_cont, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(left_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(left_cont, 0, 0);

  // file view buttons
  lv_obj_t * label = NULL;
  
  label = lv_label_create(refresh_btn);
  lv_label_set_text(label, (std::string(LV_SYMBOL_REFRESH " ") + tr("Reload")).c_str());
  lv_obj_center(label);

  label = lv_label_create(modified_sort_btn);
  lv_label_set_text(label, (std::string(LV_SYMBOL_LIST " ") + tr("Modified")).c_str());
  lv_obj_center(label);

  label = lv_label_create(az_sort_btn);
  lv_label_set_text(label, LV_SYMBOL_LIST " A-Z");
  lv_obj_center(label);

  lv_obj_add_event_cb(refresh_btn, &PrintPanel::_handle_btns, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(modified_sort_btn, &PrintPanel::_handle_btns, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(az_sort_btn, &PrintPanel::_handle_btns, LV_EVENT_CLICKED, this);
  
  lv_obj_set_size(file_table_btns, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(file_table_btns, 2, 0);

  lv_obj_clear_flag(file_table_btns, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(file_table_btns, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(file_table_btns, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END);

  lv_obj_set_size(file_table, LV_PCT(100), LV_PCT(100));
  lv_table_set_col_width(file_table, 0, LV_PCT(100));
  lv_table_set_col_cnt(file_table, 1);
  lv_obj_add_event_cb(file_table, &PrintPanel::_handle_callback, LV_EVENT_ALL, this);
  lv_obj_set_scroll_dir(file_table, LV_DIR_TOP | LV_DIR_BOTTOM);

  lv_obj_set_size(file_view, LV_PCT(50), LV_PCT(100));
  lv_obj_clear_flag(file_view, LV_OBJ_FLAG_SCROLLABLE);

  static lv_coord_t grid_main_row_dsc[] = {LV_GRID_FR(8), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static lv_coord_t grid_main_col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  lv_obj_set_grid_dsc_array(file_view, grid_main_col_dsc, grid_main_row_dsc);
  lv_obj_set_grid_cell(file_panel.get_container(), LV_GRID_ALIGN_CENTER, 0, 3, LV_GRID_ALIGN_CENTER, 0, 1);

  lv_obj_set_grid_cell(status_btn.get_container(), LV_GRID_ALIGN_CENTER, 0, 1, LV_GRID_ALIGN_END, 1, 1);  
  lv_obj_set_grid_cell(print_btn.get_container(), LV_GRID_ALIGN_CENTER, 1, 1, LV_GRID_ALIGN_END, 1, 1);
  lv_obj_set_grid_cell(back_btn.get_container(), LV_GRID_ALIGN_CENTER, 2, 1, LV_GRID_ALIGN_END, 1, 1);

  lv_obj_move_foreground(back_btn.get_container());
  lv_obj_move_foreground(print_btn.get_container());
  lv_obj_move_foreground(status_btn.get_container());      

  // prompt
  lv_obj_add_flag(prompt_cont, LV_OBJ_FLAG_HIDDEN);  
  lv_obj_set_size(prompt_cont, LV_PCT(100), LV_PCT(100));
  lv_obj_clear_flag(prompt_cont, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_opa(prompt_cont, LV_OPA_70, 0);

  lv_obj_set_size(msgbox, LV_PCT(60), LV_PCT(30));
  lv_obj_set_style_border_width(msgbox, 2, 0);
  lv_obj_set_style_bg_color(msgbox, lv_palette_darken(LV_PALETTE_GREY, 1), 0);
  
  lv_obj_align(msgbox, LV_ALIGN_CENTER, 0, 0);

  lv_obj_add_event_cb(job_btn, &PrintPanel::_handle_btns, LV_EVENT_CLICKED, this);
  lv_obj_align(job_btn, LV_ALIGN_BOTTOM_MID, 0, 0);

  lv_obj_add_event_cb(cancel_btn, &PrintPanel::_handle_btns, LV_EVENT_CLICKED, this);
  lv_obj_align(cancel_btn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

  lv_obj_add_event_cb(queue_btn, &PrintPanel::_handle_btns, LV_EVENT_CLICKED, this);
  lv_obj_align(queue_btn, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  
  label = lv_label_create(job_btn);
  lv_label_set_text(label, tr("View Job"));
  lv_obj_center(label);

  label = lv_label_create(cancel_btn);
  lv_label_set_text(label, tr("Cancel"));
  lv_obj_center(label);

  label = lv_label_create(queue_btn);
  lv_label_set_text(label, tr("Queue Job"));
  lv_obj_center(label);

  label = lv_label_create(msgbox);
  lv_label_set_text(label, tr("Printing in progress..."));
  lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 0);

  ws.register_notify_update(this);

  // Moonraker announces every upload, move, delete and rename on the gcodes
  // root. Without this the list only changed when someone pressed Reload, so a
  // file sent from the slicer was not there to print until the user worked out
  // that they had to ask again. Upstream #95.
  ws.register_method_callback("notify_filelist_changed",
			      "PrintPanel",
			      [this](json& d) { this->handle_filelist_changed(d); });

  // The announcements arrive one per file and the refetch is the whole gcodes
  // list, so they are coalesced here rather than acted on where they land.
  refresh_timer = lv_timer_create(&PrintPanel::_handle_refresh_timer, 1000, this);
}

PrintPanel::~PrintPanel() {
  if (refresh_timer != NULL) {
    lv_timer_del(refresh_timer);
    refresh_timer = NULL;
  }

  if (files_cont != NULL) {
    lv_obj_del(files_cont);
    files_cont = NULL;
  }

  if (prompt_cont != NULL) {
    lv_obj_del(prompt_cont);
    prompt_cont = NULL;
  }
}

// A refetch is not a request to be taken back to the top of a freshly sorted
// list. It used to reset the sort here as well, which meant an announcement
// undid an A-Z the user had picked.
void PrintPanel::populate_files() {
  show_dir(cur_dir, ListChange::Refetch);
}

void PrintPanel::consume(const json &j) {  
  json pstat_state = KUtils::value_at(j, "/params/0/print_stats/state"_json_pointer);
  if (pstat_state.is_null()) {
    return;
  }
  
  std::lock_guard<std::mutex> lock(lv_lock);
  if(pstat_state.template get<std::string>() != "printing"
     && pstat_state.template get<std::string>() != "paused") {
    status_btn.disable();
  } else {
    status_btn.enable();
  }
}

// Runs on the libhv thread, so it only raises a flag. The refetch itself is the
// timer's, on the LVGL thread, which coalesces the burst an upload of several
// files produces into one request.
void PrintPanel::handle_filelist_changed(json &j) {
  auto &root_name = j["/params/0/item/root"_json_pointer];
  if (!root_name.is_null() && root_name.template get<std::string>() != "gcodes") {
    // Moonraker announces config and log changes down the same notification.
    return;
  }

  spdlog::debug("file list changed: {}", j.dump());
  refresh_pending = true;
}

void PrintPanel::handle_refresh_timer() {
  if (refresh_pending.exchange(false)) {
    subscribe();
  }
}

void PrintPanel::subscribe() {
  ws.send_jsonrpc("server.files.list", R"({"root":"gcodes"})"_json, [this](json &d) {
    std::lock_guard<std::mutex> lock(lv_lock);
    std::string cur_path = cur_dir->full_path;
    std::string cur_file_name = cur_file != NULL ? cur_file->name : "";
    std::string cur_file_path = cur_file != NULL ? cur_file->full_path : "";

    // The tree is thrown away and rebuilt below, which used to take every
    // cached metadata with it, and a refresh that discards the cache has to ask
    // again. See docs/audit.md C23.
    std::map<std::string, std::pair<uint32_t, json>> metadata;
    root.collect_metadata(metadata);

    root.clear();
    cur_file = NULL;
    cur_dir = NULL;

    if (d.contains("result")) {
      for (auto f : d["result"]) {
        root.add_path(KUtils::split(f["path"], '/'), f["path"], f["modified"].template get<uint32_t>());
      }
    }
    root.apply_metadata(metadata);

    Tree *dir = root.find_path(KUtils::split(cur_path, '/'));
    // need to simply this using the directory endpoint
    cur_dir = dir;

    // find_path cannot be used for a file: it refuses to end on a leaf and
    // returns the root for anything it cannot reach. The selection is always a
    // child of the directory on screen, so look it up there, and compare the
    // full path in case the directory itself went away and find_path fell back
    // to the root.
    if (!cur_file_name.empty()) {
      Tree *f = cur_dir->get_child(cur_file_name);
      if (f != NULL && f->is_leaf() && f->full_path == cur_file_path) {
        cur_file = f;
      }
    }

    Tree *kept = cur_file;
    this->populate_files();

    // A selection that came through the rebuild without its metadata is out of
    // date on screen. Either the file was sent again under the same name, so
    // its modified time no longer matches the cache, or its scan was asked on
    // a connection that has gone and will not answer, which also needs asking
    // about with metadata cached.
    if (kept != NULL && (!kept->contains_metadata() || scan_lost(kept->full_path))) {
      show_file_detail(kept);
    }
    update_print_btn();
  });
}

void PrintPanel::foreground() {
  const json &pstat_state = State::get_instance()
    ->get_data("/printer_state/print_stats/state"_json_pointer);
  spdlog::debug("print panel print stats {}",
		pstat_state.is_null() ? "nil" : pstat_state.template get<std::string>());
    
  if (!pstat_state.is_null()
      && pstat_state.template get<std::string>() != "printing"
      && pstat_state.template get<std::string>() != "paused") {
    status_btn.disable();
  } else {
    status_btn.enable();
  }
  
  lv_obj_move_foreground(files_cont);
}

void PrintPanel::handle_callback(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);

  if(code == LV_EVENT_VALUE_CHANGED) {
    const char * str_fn = NULL;
    uint16_t row;
    uint16_t col;

    lv_table_get_selected_cell(file_table, &row, &col);
    uint16_t row_count = lv_table_get_row_cnt(file_table);
    if (row == LV_TABLE_CELL_NONE || col == LV_TABLE_CELL_NONE || row >= row_count) {
      return;
    }

    str_fn = lv_table_get_cell_value(file_table, row, col);
    
    const char *filename = str_fn+5; // +5 skips the LV_SYMBOL and spaces
    if (std::memcmp(LV_SYMBOL_DIRECTORY, str_fn, 3) == 0) {
      if ((strcmp(filename, "..") == 0)) {
	if (cur_dir->parent != cur_dir) {
	  cur_dir = cur_dir->parent;
	  show_dir(cur_dir, ListChange::UserAction);
	}
      } else {
	Tree *dir = cur_dir->get_child(filename);
	if (dir != NULL) {
	  cur_dir = dir;
	  show_dir(cur_dir, ListChange::UserAction);
	}
      }
    }
    else {
      if (cur_file != cur_dir->get_child(filename)) {
	cur_file = cur_dir->get_child(filename);
	show_file_detail(cur_file);
	update_print_btn();
      }
    }
  }
}

void PrintPanel::show_dir(Tree *dir, ListChange why) {
  std::vector<Tree*> entries;
  entries.reserve(dir->children.size());
  for (auto &c : dir->children) {
    entries.push_back(&c.second);
  }

  // Directories first either way, then the chosen column. Sorting pointers
  // rather than going through KUtils::sort_map_values, which takes its map by
  // value and so deep copied every node and its metadata on each redraw.
  const bool reversed = sort_reversed;
  if (sort_column == SORTED_BY_MODIFIED) {
    std::sort(entries.begin(), entries.end(), [reversed](Tree *x, Tree *y) {
	if (x->is_leaf() != y->is_leaf()) {
	  return !x->is_leaf();
	}

	return reversed ? x->date_modified > y->date_modified : y->date_modified > x->date_modified;
      });
  } else {
    std::sort(entries.begin(), entries.end(), [reversed](Tree *x, Tree *y) {
	if (x->is_leaf() != y->is_leaf()) {
	  return !x->is_leaf();
	}

	return reversed ? x->name > y->name : y->name > x->name;
      });
  }

  std::vector<std::string> rows;
  rows.reserve(entries.size() + 1);
  rows.push_back(LV_SYMBOL_DIRECTORY "  ..");
  for (const Tree *e : entries) {
    rows.push_back((e->is_leaf() ? LV_SYMBOL_FILE "  " : LV_SYMBOL_DIRECTORY "  ") + e->name);
  }

  bool same_rows = lv_table_get_row_cnt(file_table) == rows.size();
  for (uint16_t r = 0; same_rows && r < rows.size(); r++) {
    same_rows = rows[r] == lv_table_get_cell_value(file_table, r, 0);
  }

  // Moonraker announces a filelist change for things that do not change the
  // list, a metadata scan among them. Rewriting the table for one of those cost
  // the scroll position, the selection and a thumbnail decode, all for the same
  // rows. Issue #5.
  if (same_rows && why == ListChange::Refetch) {
    spdlog::trace("file list refetched unchanged, leaving the view alone");
    return;
  }

  // Hold the view on the row that is at the top of it, not on the pixel offset.
  // The default sort puts new files first, so an offset held constant while
  // rows are inserted above it walks the list under the user just as visibly as
  // the scroll reset did.
  std::string anchor;
  lv_coord_t row_h = 0;
  uint16_t anchor_row = 0;
  if (why == ListChange::Refetch) {
    uint16_t old_cnt = lv_table_get_row_cnt(file_table);
    lv_coord_t total = lv_obj_get_scroll_y(file_table)
      + lv_obj_get_content_height(file_table)
      + lv_obj_get_scroll_bottom(file_table);
    if (old_cnt > 0 && total > 0) {
      // Rounded, not truncated. The rows are not quite uniform: measured on a
      // 48 row list the total was 2783, which is 47 rows of 58 and one of 57,
      // and truncating gave 57 for all of them. That under-scrolled by a pixel
      // per inserted row, so the view crept upwards over a batch of uploads.
      row_h = (total + old_cnt / 2) / old_cnt;
    }
    if (row_h > 0) {
      anchor_row = lv_obj_get_scroll_y(file_table) / row_h;
      if (anchor_row < old_cnt) {
        anchor = lv_table_get_cell_value(file_table, anchor_row, 0);
      }
    }
  }

  for (uint16_t r = 0; r < rows.size(); r++) {
    lv_table_set_cell_value(file_table, r, 0, rows[r].c_str());
  }
  lv_table_set_row_cnt(file_table, rows.size());
  lv_obj_update_layout(file_table);

  if (why == ListChange::Refetch) {
    const auto &at = std::find(rows.cbegin(), rows.cend(), anchor);
    if (!anchor.empty() && at != rows.cend()) {
      lv_coord_t moved = (lv_coord_t)(at - rows.cbegin()) - (lv_coord_t)anchor_row;
      if (moved != 0) {
        lv_obj_scroll_by(file_table, 0, -moved * row_h, LV_ANIM_OFF);
      }
    }

    // Both ends, because the anchor can move either way. scroll_bottom goes
    // negative once the view is past the end of a list that shrank, and
    // scroll_y goes negative once it is above the start.
    lv_coord_t past_end = -lv_obj_get_scroll_bottom(file_table);
    if (past_end > 0) {
      lv_obj_scroll_by(file_table, 0, past_end, LV_ANIM_OFF);
    }
    lv_coord_t above_start = lv_obj_get_scroll_y(file_table);
    if (above_start < 0) {
      lv_obj_scroll_by(file_table, 0, above_start, LV_ANIM_OFF);
    }
  } else {
    lv_obj_scroll_to_y(file_table, 0, LV_ANIM_OFF);
  }

  // A user asking for a different view gets the first file of it. A refetch
  // keeps whatever was selected, and only falls back here when that file is
  // gone, because refresh_view reloads the thumbnail from disk.
  if (why == ListChange::UserAction || cur_file == NULL) {
    cur_file = NULL;
    for (Tree *e : entries) {
      if (e->is_leaf()) {
	cur_file = e;
	show_file_detail(cur_file);
	break;
      }
    }
    update_print_btn();
  }
}

// Shown in place of a file's details while Moonraker scans it, and after a scan
// that could not be run.
static const char *SCANNING = N_("Scanning this file...\nPrint waits for the scan.");
static const char *NO_DETAILS = N_("No details for this file.");

void PrintPanel::show_file_detail(Tree *f) {
  if (f->is_leaf()) {
    if (f->contains_metadata()) {
      file_panel.refresh_view(f->metadata, f->full_path);
    } else if (scans.count(f->full_path) > 0) {
      // Picked again while its scan runs. Say so now, rather than leave the
      // last file on screen until the metadata request misses.
      file_panel.show_without_metadata(f->full_path, f->date_modified, tr(SCANNING));
    }
    // Asked when there is nothing to show, and also when this file's scan was
    // asked on a connection that has gone, even with metadata in hand. Only an
    // answer releases Print, and that scan's own answer is never coming.
    if (!f->contains_metadata() || scan_lost(f->full_path)) {
      request_metadata(f->full_path, "server.files.metadata");
    }
  }
}

bool PrintPanel::scan_lost(const std::string &path) {
  const auto s = scans.find(path);
  return s != scans.end() && s->second != ws.connection_id();
}

// Print is held while the selected file is being scanned. With Moonraker's
// object processing on, as it is on the development K1 Max, a scan can rewrite
// the gcode by copying a processed version back over it. Klipper printing the
// file meanwhile reads on from its offset into different content.
void PrintPanel::update_print_btn() {
  if (cur_file != NULL && scans.count(cur_file->full_path) > 0) {
    print_btn.disable();
  } else {
    print_btn.enable();
  }
}

// The reply is matched by path, not by node. subscribe() frees and rebuilds the
// whole tree on every refetch, and a scan takes long enough for one to land
// while it runs.
void PrintPanel::request_metadata(const std::string &path, const std::string &method) {
  spdlog::trace("{} for {}", method, path);
  const uint32_t asked_on = ws.connection_id();
  ws.send_jsonrpc(method, json{{"filename", path}},
		  [this, path, method, asked_on](json &d) {
		    this->handle_metadata(path, method, asked_on, d);
		  });
}

void PrintPanel::handle_metadata(const std::string &path, const std::string &method,
				 uint32_t asked_on, json &j) {
  std::lock_guard<std::mutex> lock(lv_lock);
  const bool scanned = method == "server.files.metascan";
  const bool found = j.contains("result");
  const uint32_t now = ws.connection_id();

  const auto s = scans.find(path);
  if (s != scans.end()) {
    if (scanned && s->second != asked_on) {
      // A later scan of this file has been asked for since, and its reply is
      // the one that says the file is no longer being rewritten.
      spdlog::trace("{} answered for {}, a later scan is still due", method, path);
      return;
    }
    // A scan ends with its own reply. Metadata turning up also ends one whose
    // reply was lost with an earlier connection, because Moonraker stores it
    // only once extraction and object processing are done. It does not end
    // one asked on this connection: a file asked for again after a reconnect
    // can have a second scan queued behind the first, and only the second's
    // reply says both are done.
    if (scanned || (found && s->second != now)) {
      scans.erase(s);
    }
  }

  // Only the file still selected gets the view. A scan takes seconds, and the
  // user can have picked another file by the time it answers.
  if (cur_file == NULL || cur_file->full_path != path) {
    spdlog::trace("{} answered for {}, no longer selected", method, path);
    return;
  }

  if (found) {
    cur_file->set_metadata(j);
    file_panel.refresh_view(cur_file->metadata, path, true);
    update_print_btn();
    return;
  }

  auto err = KUtils::value_at(j, "/error/message"_json_pointer);
  const std::string why = err.is_string() ? err.template get<std::string>() : j.dump();
  if (scanned) {
    spdlog::warn("moonraker could not scan {}: {}", path, why);
    unscannable[path] = asked_on;
  }
  const auto u = unscannable.find(path);
  if (u != unscannable.end() && u->second == now) {
    file_panel.show_without_metadata(path, cur_file->date_modified, tr(NO_DETAILS));
    update_print_btn();
    return;
  }

  // Leaving the view alone here left it describing the previous file, preview
  // and all, while this one was selected.
  file_panel.show_without_metadata(path, cur_file->date_modified, tr(SCANNING));

  // Moonraker answers server.files.metadata only from what it has already
  // scanned, and a file on a USB stick behind gcodes/usb can be listed without
  // ever having been. Issue #8. Only on a miss, because metascan on a file
  // Moonraker has scanned deletes its thumbnails and extracts them again, and
  // only once per connection, for the same reason.
  const auto due = scans.find(path);
  if (due != scans.end() && due->second == now) {
    spdlog::trace("no metadata for {} yet, its scan is still running", path);
  } else {
    spdlog::info("no metadata for {}, asking moonraker to scan it: {}", path, why);
    scans[path] = now;
    request_metadata(path, "server.files.metascan");
  }
  update_print_btn();
}

void PrintPanel::handle_back_btn(lv_event_t *event) {
  lv_obj_t *btn = lv_event_get_current_target(event);
  if (btn == back_btn.get_container()) {
    lv_obj_move_background(files_cont);
    print_status.background();    
  }
}

void PrintPanel::handle_print_callback(lv_event_t *event) {
  lv_event_code_t code = lv_event_get_code(event);
  // The button is disabled for this already. Checked here as well because a
  // print started on a file being rewritten is not something to rely on one
  // widget state to prevent. See update_print_btn.
  if (code == LV_EVENT_CLICKED && cur_file != NULL
      && scans.count(cur_file->full_path) == 0) {

    const json &pstat_state = State::get_instance()
      ->get_data("/printer_state/print_stats/state"_json_pointer);
    spdlog::debug("print panel print stats {}",
		  pstat_state.is_null() ? "nil" : pstat_state.template get<std::string>());
    
    if (!pstat_state.is_null()
	&& pstat_state.template get<std::string>() != "printing"
	&& pstat_state.template get<std::string>() != "paused") {
      spdlog::debug("printer ready to print. print file {}", cur_file->full_path);
	

      json fname_input = {{"filename", cur_file->full_path }};
      ws.send_jsonrpc("printer.print.start", fname_input);
      print_status.foreground();

    } else {
      lv_obj_clear_flag(prompt_cont, LV_OBJ_FLAG_HIDDEN);
      lv_obj_move_foreground(prompt_cont);
    }
  }
}

void PrintPanel::handle_status_btn(lv_event_t *event) {
  lv_event_code_t code = lv_event_get_code(event);
  if (code == LV_EVENT_CLICKED && cur_file != NULL) {
    spdlog::trace("status button clicked");
    print_status.foreground();
  }
}

void PrintPanel::handle_btns(lv_event_t *event) {
  lv_event_code_t code = lv_event_get_code(event);
  if (code == LV_EVENT_CLICKED) {
    lv_obj_t *btn = lv_event_get_current_target(event);
    if (cur_file != NULL) {
      spdlog::trace("status prompt clicked");
      if (btn == queue_btn) {
	spdlog::trace("status prompt queue clicked");
      }

      if (btn == job_btn) {
	spdlog::trace("status prompt job clicked");
      }

      if (btn == cancel_btn) {
	spdlog::trace("status prompt cancel clicked");
	lv_obj_move_background(prompt_cont);
	lv_obj_add_flag(prompt_cont, LV_OBJ_FLAG_HIDDEN);
      }
    }

    if (btn == refresh_btn) {
      subscribe();
      
    } else if (btn == modified_sort_btn) {
      // Pressing the column already sorted on reverses it. Arriving at a column
      // takes its natural order: newest first, or A before Z.
      sort_reversed = sort_column == SORTED_BY_MODIFIED ? !sort_reversed : true;
      sort_column = SORTED_BY_MODIFIED;
      show_dir(cur_dir, ListChange::UserAction);

    } else if (btn == az_sort_btn) {
      sort_reversed = sort_column == SORTED_BY_NAME ? !sort_reversed : false;
      sort_column = SORTED_BY_NAME;
      show_dir(cur_dir, ListChange::UserAction);
    }
  }
}
