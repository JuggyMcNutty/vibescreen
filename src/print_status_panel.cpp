#include "print_status_panel.h"
#include "i18n.h"
#include "finetune_panel.h"
#include "state.h"
#include "utils.h"
#include "spdlog/spdlog.h"


LV_IMG_DECLARE(extruder);
LV_IMG_DECLARE(speed_up_img);
LV_IMG_DECLARE(extrude);
LV_IMG_DECLARE(clock_img);
LV_IMG_DECLARE(hourglass);
LV_IMG_DECLARE(bed);
LV_IMG_DECLARE(home_z);
LV_IMG_DECLARE(fan);
LV_IMG_DECLARE(layers_img);
LV_IMG_DECLARE(heater);

LV_IMG_DECLARE(fine_tune_img);
LV_IMG_DECLARE(pause_img);
LV_IMG_DECLARE(resume);
LV_IMG_DECLARE(cancel);
LV_IMG_DECLARE(emergency);
LV_IMG_DECLARE(back);

double pi() { return std::atan(1)*4; }

PrintStatusPanel::PrintStatusPanel(KWebSocketClient &websocket_client,
				   std::mutex &lock,
				   lv_obj_t *mini_parent)
  : NotifyConsumer(lock)
  , ws(websocket_client)
  , finetune_panel(websocket_client, lock)
  , mini_print_status(mini_parent, &PrintStatusPanel::_handle_callback, this)
  , status_cont(lv_obj_create(lv_scr_act()))
  , buttons_cont(lv_obj_create(status_cont))
  , finetune_btn(buttons_cont, &fine_tune_img, tr("Fine Tune"), &PrintStatusPanel::_handle_callback, this)
  // Behind the same prompt as Cancel. A single tap pauses instantly, and this
  // is the screen people tap to wake, so a double tap on a sleeping display
  // pauses the print. Upstream #56.
  , pause_btn(buttons_cont, &pause_img, tr("Pause"), &PrintStatusPanel::_handle_callback, this,
	      tr("Do you want to pause the print?"),
	      [this]() {
		spdlog::debug("pause print prompt");
		ws.send_jsonrpc("printer.print.pause");
		pause_btn.disable();
	      })
  , resume_btn(buttons_cont, &resume, tr("Resume"), &PrintStatusPanel::_handle_callback, this)
  , cancel_btn(buttons_cont, &cancel, tr("Cancel"), &PrintStatusPanel::_handle_callback, this,
	       tr("Do you want to cancel the print?"),
	       [&websocket_client]() {
		 spdlog::debug("cancel print prompt");
		 websocket_client.send_jsonrpc("printer.print.cancel");
	       })
  , emergency_btn(buttons_cont, &emergency, tr("Stop"), &PrintStatusPanel::_handle_callback, this,
		  tr("Do you want to emergency stop?"),
		  [&websocket_client]() {
		    spdlog::debug("emergency stop pressed");
		    websocket_client.send_jsonrpc("printer.emergency_stop");
		  })
  , back_btn(buttons_cont, &back, tr("Back"), &PrintStatusPanel::_handle_callback, this)
  , thumbnail_cont(lv_obj_create(status_cont))
  , thumbnail(lv_img_create(thumbnail_cont))
  , pbar_cont(lv_obj_create(thumbnail_cont))
  , progress_bar(lv_bar_create(pbar_cont))
  , progress_label(lv_label_create(pbar_cont))
  , detail_cont(lv_obj_create(status_cont))
  , extruder_temp(detail_cont, &extruder, 100, "20")
  , bed_temp(detail_cont, &bed, 100, "21")
  , print_speed(detail_cont, &speed_up_img, 100, "0 mm/s")
  , z_offset(detail_cont, &home_z, 100, "0.0 mm")
  , flow_rate(detail_cont, &extrude, 100, "0.0 mm3/s")
  , layers(detail_cont, &layers_img, 100, "...")
  , fan0(detail_cont, &fan, 100, "0%")
  , elapsed(detail_cont, &clock_img, 100, "0s")
  , time_left(detail_cont, &hourglass, 100, "...")
  , aux_temp(detail_cont, &heater, 100, "")
  , estimated_time_s(0)
  , filament_diameter(1.75) // XXX: check config
  , extruder_target(-1)
  , heater_bed_target(-1)
{
  lv_obj_move_background(status_cont);
  lv_obj_clear_flag(status_cont, LV_OBJ_FLAG_SCROLLABLE);  
  lv_obj_set_size(status_cont, LV_PCT(100), LV_PCT(100));

  static lv_coord_t grid_main_row_dsc_detail[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
    LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static lv_coord_t grid_main_col_dsc_detail[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  lv_obj_set_grid_dsc_array(detail_cont, grid_main_col_dsc_detail, grid_main_row_dsc_detail);

  lv_obj_clear_flag(detail_cont, LV_OBJ_FLAG_SCROLLABLE);  
  lv_obj_set_size(detail_cont, LV_PCT(60), LV_PCT(60));

  // The temperatures sit together at the top. The chamber used to be alone in
  // the bottom corner, five rows from the nozzle and bed. It shares row two
  // with the fan, and init() settles which cell each takes, since the chamber
  // is there only when the printer has one.
  lv_obj_set_grid_cell(extruder_temp.get_container(), LV_GRID_ALIGN_START, 0, 1, LV_GRID_ALIGN_START, 0, 1);
  lv_obj_set_grid_cell(bed_temp.get_container(), LV_GRID_ALIGN_START, 1, 1, LV_GRID_ALIGN_START, 0, 1);

  place_aux_and_fan(false);

  lv_obj_set_grid_cell(print_speed.get_container(), LV_GRID_ALIGN_START, 0, 1, LV_GRID_ALIGN_START, 2, 1);
  lv_obj_set_grid_cell(flow_rate.get_container(), LV_GRID_ALIGN_START, 1, 1, LV_GRID_ALIGN_START, 2, 1);

  lv_obj_set_grid_cell(layers.get_container(), LV_GRID_ALIGN_START, 0, 1, LV_GRID_ALIGN_START, 3, 1);
  lv_obj_set_grid_cell(z_offset.get_container(), LV_GRID_ALIGN_START, 1, 1, LV_GRID_ALIGN_START, 3, 1);

  lv_obj_set_grid_cell(elapsed.get_container(), LV_GRID_ALIGN_START, 0, 1, LV_GRID_ALIGN_START, 4, 1);
  lv_obj_set_grid_cell(time_left.get_container(), LV_GRID_ALIGN_START, 1, 1, LV_GRID_ALIGN_START, 4, 1);

  static lv_coord_t grid_main_row_dsc[] = {LV_GRID_FR(2), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static lv_coord_t grid_main_col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};

  lv_obj_set_grid_dsc_array(status_cont, grid_main_col_dsc, grid_main_row_dsc);

  lv_obj_set_size(buttons_cont, LV_PCT(100), LV_PCT(40));
  lv_obj_clear_flag(buttons_cont, LV_OBJ_FLAG_SCROLLABLE);  
  lv_obj_set_flex_flow(buttons_cont, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(buttons_cont, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

  lv_obj_set_style_pad_all(pbar_cont, 0, 0);
  lv_obj_set_size(pbar_cont, LV_SIZE_CONTENT, LV_SIZE_CONTENT);

  auto bar_width = (double)lv_disp_get_physical_hor_res(NULL) * 0.35;
  auto hscale = (double)lv_disp_get_physical_ver_res(NULL) / 480.0;

  lv_obj_set_size(progress_bar, bar_width, 20 * hscale);
  lv_bar_set_value(progress_bar, 0, LV_ANIM_OFF);
  lv_obj_center(progress_bar);

  lv_label_set_text(progress_label, "0%");
  lv_obj_center(progress_label);

  lv_obj_set_flex_flow(thumbnail_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(thumbnail_cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
  lv_obj_set_size(thumbnail_cont, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(thumbnail_cont, 0, 0);
  lv_obj_set_style_pad_row(thumbnail_cont, 20, 0);

  // row 1
  lv_obj_set_grid_cell(thumbnail_cont, LV_GRID_ALIGN_CENTER, 0, 1, LV_GRID_ALIGN_CENTER, 0, 1);
  lv_obj_set_grid_cell(detail_cont, LV_GRID_ALIGN_CENTER, 1, 1, LV_GRID_ALIGN_CENTER, 0, 1);  

  //row 2
  lv_obj_set_grid_cell(buttons_cont, LV_GRID_ALIGN_CENTER, 0, 2, LV_GRID_ALIGN_CENTER, 1, 1);
  
  ws.register_notify_update(this);
}

PrintStatusPanel::~PrintStatusPanel() {
  if (status_cont != NULL) {
    lv_obj_del(status_cont);
    status_cont = NULL;
  }

  ws.unregister_notify_update(this);
}

void PrintStatusPanel::foreground() {
  lv_obj_move_foreground(status_cont);
}

void PrintStatusPanel::background() {
  lv_obj_move_background(status_cont);
}

// The third temperature sits under the nozzle, with the other two. Which
// sensor it shows is decided in init() from the configured monitored_sensors
// rather than hardcoded, so it is the chamber on a K1 Max and whatever else a
// different printer has been told about. Upstream #117 asks for the chamber
// here while printing engineering materials, and PR #141 offers it by object
// name. Without one the fan moves left into its cell, so the row is not left
// with a hole at its start.
void PrintStatusPanel::place_aux_and_fan(bool has_aux) {
  if (has_aux) {
    lv_obj_set_grid_cell(aux_temp.get_container(), LV_GRID_ALIGN_START, 0, 1, LV_GRID_ALIGN_START, 1, 1);
    lv_obj_set_grid_cell(fan0.get_container(), LV_GRID_ALIGN_START, 1, 1, LV_GRID_ALIGN_START, 1, 1);
    lv_obj_clear_flag(aux_temp.get_container(), LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_set_grid_cell(fan0.get_container(), LV_GRID_ALIGN_START, 0, 1, LV_GRID_ALIGN_START, 1, 1);
    lv_obj_add_flag(aux_temp.get_container(), LV_OBJ_FLAG_HIDDEN);
  }
}

void PrintStatusPanel::update_progress(int pct) {
  if (pct < 0) {
    pct = 0;
  } else if (pct > 100) {
    pct = 100;
  }
  lv_bar_set_value(progress_bar, pct, LV_ANIM_ON);
  lv_label_set_text(progress_label, fmt::format("{}%", pct).c_str());
  mini_print_status.update_progress(pct);
}

void PrintStatusPanel::reset() {
  lv_bar_set_value(progress_bar, 0, LV_ANIM_OFF);
  lv_label_set_text(progress_label, "0%");
  print_speed.update_label("0 mm/s");
  flow_rate.update_label("0.0 mm3/s");
  elapsed.update_label("0s");
  time_left.update_label("...");
  estimated_time_s = 0;

  // The layer counter and the metadata behind it are read back out of
  // current_file whenever print_stats.info is absent, so leaving them here
  // showed the previous print's layer count until the metadata reply for the
  // new one arrived.
  layers.update_label("0 / 0");
  current_file = json();
  last_layer_info = json();

  auto v = State::get_instance()
    ->get_data("/printer_state/configfile/config/extruder/filament_diameter"_json_pointer);
  filament_diameter = v.is_null() ? 1.750 : std::stod(v.template get<std::string>());
  extruder_target = -1;
  heater_bed_target = -1;

  // free src
  lv_img_set_src(thumbnail, NULL);
  // hack to color in empty space.
  ((lv_img_t*)thumbnail)->src_type = LV_IMG_SRC_SYMBOL;

  mini_print_status.reset();
}

void PrintStatusPanel::init(json &fans, json &sensors) {
  // The extruder and the bed have tiles of their own, so the spare cell goes to
  // the first configured sensor that is neither: a temperature_sensor or a
  // temperature_fan. On the development K1 Max that is the chamber.
  aux_sensor.clear();
  for (auto &s : sensors.items()) {
    const std::string &id = s.key();
    if (id.rfind("temperature_sensor ", 0) == 0 || id.rfind("temperature_fan ", 0) == 0) {
      aux_sensor = id;
      auto name = s.value().find("display_name");
      aux_temp.update_label(name != s.value().end()
			    ? name->template get<std::string>().c_str()
			    : KUtils::to_title(KUtils::get_obj_name(id)).c_str());
      break;
    }
  }

  place_aux_and_fan(!aux_sensor.empty());

  fan_speeds.clear();
  std::vector<std::string> values;
  for (auto &f : fans.items()) {
    std::string fan_name = f.key();

    auto fan_value = State::get_instance()
      ->get_data(json::json_pointer(fmt::format("/printer_state/{}/value", fan_name)));    
    if (!fan_value.is_null()) {
      // Same mapping the fan panel's sliders use, so the two agree and so that
      // the number here means what the slicer asked for rather than the raw
      // duty cycle. See KUtils::fan_value_to_pct.
      int v = KUtils::fan_value_to_pct(fan_name, fan_value.template get<double>());
      fan_speeds.insert({fan_name, v});
      values.push_back(fmt::format("{}%", v));
    }

    fan_value = State::get_instance()
      ->get_data(json::json_pointer(fmt::format("/printer_state/{}/speed", fan_name)));
    if (!fan_value.is_null()) {
      int v = static_cast<int>(fan_value.template get<double>() * 100);
      fan_speeds.insert({fan_name, v});
      values.push_back(fmt::format("{}%", v));
    }
  }

  fan0.update_label(fmt::format("{}", fmt::join(values, ", ")).c_str());

  reset();
  populate();
  const json &pstat_state = State::get_instance()
    ->get_data("/printer_state/print_stats/state"_json_pointer);
  if (!pstat_state.is_null()) {
    auto pstatus = pstat_state.template get<std::string>();
    if (pstatus != "printing" && pstatus != "paused") {
      mini_print_status.hide();
    }
    mini_print_status.update_status(pstatus);
  } else {
    mini_print_status.show();
  }
  
}

void PrintStatusPanel::populate() {
  State* s = State::get_instance();
  const json &printfile = s->get_data("/printer_state/print_stats/filename"_json_pointer);
  if (!printfile.is_null()) {
    const std::string fname = printfile.template get<std::string>();
    if (fname.length() > 0) {
      // Never fall back to server.files.metascan here the way PrintPanel does.
      // This file is printing, and with Moonraker's object processing on a scan
      // can copy a rewritten version over it while Klipper is reading it. A
      // file printed from our browser has already been scanned, because Print
      // waits for that. One started elsewhere goes without a preview instead.
      json fname_input = {{"filename", fname }};
      ws.send_jsonrpc("server.files.metadata", fname_input,
		      [fname, this](json &d) { this->handle_metadata(fname, d); });

      mini_print_status.show();
    }
  }

  auto& pstate = s->get_data("/printer_state/print_stats/state"_json_pointer);
  if (!pstate.is_null() && pstate.template get<std::string>() == "paused") {
    lv_obj_clear_flag(resume_btn.get_container(), LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(pause_btn.get_container(), LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(resume_btn.get_container(), LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(pause_btn.get_container(), LV_OBJ_FLAG_HIDDEN);
  }

  // progress percentage
  auto v = s->get_data("/printer_state/virtual_sdcard/progress"_json_pointer);
  if (!v.is_null()) {
    update_progress(static_cast<int>(v.template get<double>() * 100));
  }

  v = s->get_data(
      "/printer_state/gcode_move/homing_origin/2"_json_pointer);
  if (!v.is_null()) {
    z_offset.update_label(KUtils::short_measure(v.template get<double>(), "mm").c_str());
  }

  if (!aux_sensor.empty()) {
    v = s->get_data(json::json_pointer(
	fmt::format("/printer_state/{}/temperature", aux_sensor)));
    if (!v.is_null()) {
      aux_temp.update_label(fmt::format("{}", (int)v.template get<double>()).c_str());
    }
  }
}

void PrintStatusPanel::handle_metadata(const std::string &gcode_file, json &j) {
  auto eta = j["/result/estimated_time"_json_pointer];
  if (!eta.is_null()) {
    estimated_time_s = static_cast<uint32_t>(eta.template get<float>());
    spdlog::trace("updated eta {}", estimated_time_s);        

    const json &v = State::get_instance()->get_data("/printer_state/print_stats/print_duration"_json_pointer);
    if (!v.is_null()) {
      uint32_t passed = static_cast<uint32_t>(v.template get<float>());
      spdlog::trace("updated time progress in handle metadata, passed {}", passed);

      std::lock_guard<std::mutex> lock(lv_lock);
      update_time_progress(passed);
    }
  }

  current_file = j["/result"_json_pointer];

  auto width_scale = (double)lv_disp_get_physical_hor_res(NULL) / 800.0;
  auto thumb_detail = KUtils::get_thumbnail(gcode_file, j, width_scale);
  std::string fullpath = thumb_detail.first;
  if (fullpath.length() > 0) {
    spdlog::trace("thumb path: {}", fullpath);
    std::lock_guard<std::mutex> lock(lv_lock);
    const std::string img_path = "A:" + fullpath;

    auto screen_width = lv_disp_get_physical_hor_res(NULL);
    uint32_t normalized_thumb_scale = ((0.34 * (double)screen_width) / (double)thumb_detail.second) * 256;
    // Metadata is fetched fresh for every print, and the file may have been
    // replaced under the same name since LVGL last decoded its preview. See
    // FilePanel::refresh_view.
    lv_img_cache_invalidate_src(img_path.c_str());
    lv_img_set_src(thumbnail, img_path.c_str());
    lv_img_set_zoom(thumbnail, normalized_thumb_scale);
    mini_print_status.update_img(img_path, thumb_detail.second);
  }
}


void PrintStatusPanel::consume(const json &j) {
  std::lock_guard<std::mutex> lock(lv_lock);

  auto printfile = KUtils::value_at(j, "/params/0/print_stats/filename"_json_pointer);
  if (!printfile.is_null()) {
    // A filename we have not already got is the start of a print. Testing for
    // the key alone was not enough: Klipper clears the filename when a print is
    // cancelled or the stats are reset, and that empty string used to reset the
    // panel and pull it to the front, so cancelling a print left a blank status
    // screen covering whatever the user was looking at.
    auto fname = printfile.is_string() ? printfile.template get<std::string>()
                                       : std::string();
    if (!fname.empty() && fname != current_filename) {
      current_filename = fname;
      reset();
      populate();
      foreground(); // auto move to front when print is detected
    } else if (fname.empty()) {
      current_filename.clear();
    }
  }

  auto pstate = KUtils::value_at(j, "/params/0/print_stats/state"_json_pointer);
  if (!pstate.is_null()) {
    auto print_status = pstate.template get<std::string>();
    if (print_status != "printing" && print_status != "paused") {
      mini_print_status.hide();

      // A print that has finished, been cancelled or errored is over, and the
      // panel used to sit there afterwards with no way out but Back, which is
      // upstream #94. standby is excluded on purpose: it is the resting state,
      // and being thrown out of the panel because Klipper restarted underneath
      // you is worse than staying.
      if (print_status != "standby") {
        if (print_status == "complete") {
          // virtual_sdcard.progress is file position over file size and the
          // conversion truncates, so a print that really did finish reported 99
          // and stayed there. Upstream #103.
          update_progress(100);
        }
        background();
      }
    } else {
      mini_print_status.show();
    }

    mini_print_status.update_status(print_status);
  }

  auto v = KUtils::value_at(j, "/params/0/extruder/target"_json_pointer);
  if (!v.is_null()) {
    extruder_target = v.template get<int>();
  }

  v = KUtils::value_at(j, "/params/0/heater_bed/target"_json_pointer);
  if (!v.is_null()) {
    heater_bed_target = v.template get<int>();
  }  
  
  v = KUtils::value_at(j, "/params/0/extruder/temperature"_json_pointer);
  if (!v.is_null()) {
    if (extruder_target > 0) {
      extruder_temp.update_label(fmt::format("{} / {}", v.template get<int>(), extruder_target).c_str());
    } else {
      extruder_temp.update_label(fmt::format("{}", v.template get<int>()).c_str());
    }
  }

  v = KUtils::value_at(j, "/params/0/heater_bed/temperature"_json_pointer);
  if (!v.is_null()) {
    if (heater_bed_target > 0) {
      bed_temp.update_label(fmt::format("{} / {}", v.template get<int>(), heater_bed_target).c_str());
    } else {
      bed_temp.update_label(fmt::format("{}", v.template get<int>()).c_str());
    }
  }

  // speed
  auto speed = KUtils::value_at(j, "/params/0/motion_report/live_velocity"_json_pointer);
  if (!speed.is_null()) {
    int s = static_cast<int>(speed.template get<double>());
    print_speed.update_label((std::to_string(s) + " mm/s").c_str());
  }
  
  // zoffset
  v = KUtils::value_at(j, "/params/0/gcode_move/homing_origin/2"_json_pointer);
  if (!v.is_null()) {
    z_offset.update_label(KUtils::short_measure(v.template get<double>(), "mm").c_str());
  }

  std::vector<std::string> values;
  for (auto &f : fan_speeds) {
    std::string fan_name = f.first;

    int fv = f.second;
    auto fan_value = KUtils::value_at(j, json::json_pointer(fmt::format("/params/0/{}/value", fan_name)));
    if (!fan_value.is_null()) {
      fv = KUtils::fan_value_to_pct(fan_name, fan_value.template get<double>());
      f.second = fv;
    }

    fan_value = KUtils::value_at(j, json::json_pointer(fmt::format("/params/0/{}/speed", fan_name)));
    if (!fan_value.is_null()) {
      fv = static_cast<int>(fan_value.template get<double>() * 100);
      f.second = fv;
    }
    values.push_back(fmt::format("{}%", fv));
  }

  fan0.update_label(fmt::format("{}", fmt::join(values, ", ")).c_str());

  // progress
  v = KUtils::value_at(j, "/params/0/print_stats/print_duration"_json_pointer);
  if (!v.is_null()) {
    uint32_t passed = static_cast<uint32_t>(v.template get<float>());
    update_time_progress(passed);
  }

  if (!aux_sensor.empty()) {
    v = KUtils::value_at(j, json::json_pointer(fmt::format("/params/0/{}/temperature", aux_sensor)));
    if (!v.is_null()) {
      aux_temp.update_label(fmt::format("{}", (int)v.template get<double>()).c_str());
    }
  }

  // progress percentage
  v = KUtils::value_at(j, "/params/0/virtual_sdcard/progress"_json_pointer);
  if (!v.is_null()) {
    update_progress(static_cast<int>(v.template get<double>() * 100));
  }

  v = KUtils::value_at(j, "/params/0/motion_report/live_extruder_velocity"_json_pointer);
  if (!v.is_null()) {
    double flow = pi() / 4 * std::pow(filament_diameter, 2) * v.template get<double>();
    flow_rate.update_label(fmt::format("{:.1f} mm3/s", flow > 0.0 ? flow : 0.0).c_str());
  }

  v = KUtils::value_at(j, "/params/0/pause_resume/is_paused"_json_pointer);
  if (!v.is_null()) {
    bool is_paused = v.template get<bool>();
    if (is_paused) {
      resume_btn.enable();
      lv_obj_clear_flag(resume_btn.get_container(), LV_OBJ_FLAG_HIDDEN);
      
      pause_btn.disable();
      lv_obj_add_flag(pause_btn.get_container(), LV_OBJ_FLAG_HIDDEN);

    } else {
      pause_btn.enable();
      lv_obj_clear_flag(pause_btn.get_container(), LV_OBJ_FLAG_HIDDEN);      

      resume_btn.disable();
      lv_obj_add_flag(resume_btn.get_container(), LV_OBJ_FLAG_HIDDEN);
    }
  }

  // Klipper reports the layer in print_stats.info, but only in the deltas that
  // carry print_stats. Temperature updates arrive far more often and carry
  // none, and this used to hand update_layers a null on every one of those,
  // which sent it down the estimate path and wrote that over the reported
  // value. The counter therefore sat at whatever the estimate produced, which
  // on the simulator is 0, and flickered on a real printer.
  //
  // The call stays unconditional, because the estimate is what a Klipper too
  // old to report info has to fall back on, and it is driven by print_duration
  // and gcode_position, which arrive in deltas of their own. What changes is
  // that the last reported info is remembered and passed back in, so a delta
  // that says nothing about layers can no longer lose them.
  v = KUtils::value_at(j, "/params/0/print_stats/info"_json_pointer);
  if (!v.is_null()) {
    last_layer_info = v;
  }
  update_layers(last_layer_info);
}

void PrintStatusPanel::handle_callback(lv_event_t *event) {
  lv_obj_t *btn = lv_event_get_current_target(event);
  if (btn == back_btn.get_container()) {
    lv_obj_move_background(status_cont);

  } else if (btn == emergency_btn.get_container()) {
    ws.send_jsonrpc("printer.emergency_stop");
  } else if (btn == resume_btn.get_container()) {
    ws.send_jsonrpc("printer.print.resume");
    resume_btn.disable();
  } else if (btn == cancel_btn.get_container()) {
    ws.send_jsonrpc("printer.print.cancel");
  } else if (btn == finetune_btn.get_container()) {
    finetune_panel.foreground();
  } else if (btn == mini_print_status.get_container()) {
    foreground();
  }
}

void PrintStatusPanel::update_time_progress(uint32_t time_passed) {
    int32_t remaining = estimated_time_s - time_passed;
    if (remaining < 0) {
      // XXX: better estimate
      time_left.update_label("...");
    } else {
      auto eta_str = KUtils::eta_string(remaining);
      time_left.update_label(eta_str.c_str());
      mini_print_status.update_eta(eta_str);
    }

    elapsed.update_label(KUtils::eta_string(time_passed).c_str());
}

void PrintStatusPanel::update_layers(json &info) {
  layers.update_label(fmt::format("{} / {}", current_layer(info), max_layer(info)).c_str());
}

int PrintStatusPanel::max_layer(json &info) {
  if (!info.is_null()) {
    auto v = info["/total_layer"_json_pointer];
    if (!v.is_null()) {
      return v.template get<int>();
    }
  }

  if (!current_file.is_null()) {
    auto v = current_file["/layer_count"_json_pointer];
    if (!v.is_null()) {
      return v.template get<int>();
    } else {
      auto first_layer_height = current_file["/first_layer_height"_json_pointer];
      auto layer_height = current_file["/layer_height"_json_pointer];
      auto object_height = current_file["/object_height"_json_pointer];

      if (!first_layer_height.is_null() && !layer_height.is_null() && !object_height.is_null()) {
        auto layer = static_cast<int>(std::ceil((object_height.template get<double>() - first_layer_height.template get<double>()) / layer_height.template get<double>() + 1));
        return layer > 0 ? layer : 0;
      }
    }
  }
  return 0;
}

int PrintStatusPanel::current_layer(json &info) {
  if (!info.is_null()) {
    auto v = info["/current_layer"_json_pointer];
    if (!v.is_null()) {
      return v.template get<int>();
    }
  }

  if (!current_file.is_null()) {
    State *s = State::get_instance();
    auto pd = s->get_data("/printer_state/print_stats/print_duration"_json_pointer);
    auto zpos = s->get_data("/printer_state/gcode_move/gcode_position/2"_json_pointer);

    auto first_layer_height = current_file["/first_layer_height"_json_pointer];
    auto layer_height = current_file["/layer_height"_json_pointer];

    if (!pd.is_null()
        && pd.template get<int>() > 0
        && !zpos.is_null()
        && !first_layer_height.is_null()
        && !layer_height.is_null()) {
      auto layer = static_cast<int>(std::ceil((zpos.template get<double>() - first_layer_height.template get<double>()) / layer_height.template get<double>() + 1));
      auto total = max_layer(info);
      if (layer > total) {
        return total;
      }

      if (layer > 0) {
        return layer;
      }
    }
  }

  return 0;
}

FineTunePanel &PrintStatusPanel::get_finetune_panel() {
  return finetune_panel;
}
