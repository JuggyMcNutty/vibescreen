#include "tmc_tune_panel.h"
#include "i18n.h"
#include "widget_handle.h"
#include "state.h"
#include "spdlog/spdlog.h"

#include <utility>

LV_IMG_DECLARE(back);
LV_IMG_DECLARE(sd_img);

static std::map<std::string, int> goal_idx_map = {
  {"auto", 0 },
  {"silent", 1 },
  {"performance", 2 },
  {"autoswitch", 3 }
};

static std::map<std::string, std::pair<int16_t, int16_t>> tmc_sg_range = {
  {"tmc2130", { -64, 63 } },
  {"tmc2209", { 0, 255 } },
  {"tmc2240", { -64, 63 } },
  {"tmc2660", { -64, 63 } },
  {"tmc5160", { -64, 63 } }
};

AutoTmcContainer::AutoTmcContainer(const std::list<std::string> &motors,
				   const std::string &stepper_name,
				   int motor_idx,
				   int goal_idx,
				   bool sg_configured,
				   int16_t sgthrs,
				   std::pair<int16_t, int16_t> sg_min_max,
				   lv_obj_t *parent)
  : cont(lv_obj_create(parent))
  , name(stepper_name)
  , motors_dd(lv_dropdown_create(cont))
  , tuning_goal_dd(lv_dropdown_create(cont))
  , spinbox_cont(lv_obj_create(cont))
  , sensorless_threshold(lv_spinbox_create(spinbox_cont))
  , configured_motor_idx(motor_idx)
  , configured_goal_idx(goal_idx)
  , has_sg(sg_configured)
  , configured_sensorless_thrs(sgthrs)
  , sg_range(sg_min_max)
{
  KWidget::null_on_delete(&cont);
  lv_obj_set_size(cont, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_border_side(cont, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(cont, 2, 0);
  lv_obj_set_style_pad_all(cont, 0, 0);
  lv_obj_set_style_pad_bottom(cont, 20, 0);
  
  lv_dropdown_clear_options(motors_dd);

  size_t index = 0;
  lv_dropdown_add_option(motors_dd, tr("Not Configured"), index++);

  for (auto &s : motors) {
    lv_dropdown_add_option(motors_dd, s.substr(s.find(' ') + 1).c_str(), index++);
  }

  lv_obj_set_width(motors_dd, LV_PCT(60));
  lv_dropdown_set_selected(motors_dd, motor_idx);

  lv_obj_set_width(tuning_goal_dd, LV_PCT(40));
  
  lv_dropdown_set_options(tuning_goal_dd,
			  "auto\n"
			  "silent\n"
			  "performance\n"
			  "autoswitch");

  lv_dropdown_set_selected(tuning_goal_dd, goal_idx);

  lv_obj_set_style_pad_all(spinbox_cont, 0, 0);
  lv_obj_center(sensorless_threshold);

  lv_obj_set_size(spinbox_cont, LV_PCT(40), LV_SIZE_CONTENT);
  lv_spinbox_set_range(sensorless_threshold, sg_range.first, sg_range.second);
  lv_spinbox_set_value(sensorless_threshold, sgthrs);
  lv_spinbox_set_step(sensorless_threshold, 5);
  lv_spinbox_set_digit_format(sensorless_threshold, 3, 0);
  lv_obj_set_style_border_width(sensorless_threshold, 0, LV_PART_CURSOR);
  lv_obj_set_style_border_opa(sensorless_threshold, LV_OPA_0, LV_PART_CURSOR);
  lv_obj_set_style_bg_opa(sensorless_threshold, LV_OPA_0, LV_PART_CURSOR);
  lv_textarea_set_cursor_click_pos(sensorless_threshold, false);

  int32_t h = lv_obj_get_height(sensorless_threshold);
  lv_obj_t * btn = lv_btn_create(spinbox_cont);
  lv_obj_set_size(btn, h, h);
  lv_obj_align_to(btn, sensorless_threshold, LV_ALIGN_OUT_RIGHT_MID, 5, 0);
  lv_obj_set_style_bg_img_src(btn, LV_SYMBOL_PLUS, 0);
  lv_obj_add_event_cb(btn, [](lv_event_t *e) {
    KGuard::event("TmcTunePanel sensorless increment", [&] {
      lv_event_code_t code = lv_event_get_code(e);
      if(code == LV_EVENT_SHORT_CLICKED || code  == LV_EVENT_LONG_PRESSED_REPEAT) {
        lv_spinbox_increment((lv_obj_t*)e->user_data);
      }
    });
  }, LV_EVENT_ALL, sensorless_threshold);

  btn = lv_btn_create(spinbox_cont);
  lv_obj_set_size(btn, h, h);
  lv_obj_align_to(btn, sensorless_threshold, LV_ALIGN_OUT_LEFT_MID, -5, 0);
  lv_obj_set_style_bg_img_src(btn, LV_SYMBOL_MINUS, 0);
  lv_obj_add_event_cb(btn, [](lv_event_t *e) {
    KGuard::event("TmcTunePanel sensorless decrement", [&] {
      lv_event_code_t code = lv_event_get_code(e);
      if(code == LV_EVENT_SHORT_CLICKED || code  == LV_EVENT_LONG_PRESSED_REPEAT) {
        lv_spinbox_decrement((lv_obj_t*)e->user_data);
      }
    });
  }, LV_EVENT_ALL, sensorless_threshold);


  static lv_coord_t grid_main_row3_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static lv_coord_t grid_main_row_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static lv_coord_t grid_main_col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(2), LV_GRID_TEMPLATE_LAST};


  if (!has_sg) {
    lv_obj_add_flag(spinbox_cont, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_grid_dsc_array(cont, grid_main_col_dsc, grid_main_row3_dsc);
  } else {
    lv_obj_set_grid_dsc_array(cont, grid_main_col_dsc, grid_main_row_dsc);
    
    lv_obj_t *label = lv_label_create(cont);
    lv_label_set_text(label, tr("Sensorless Threshold"));
    lv_obj_set_grid_cell(label, LV_GRID_ALIGN_START, 0, 1, LV_GRID_ALIGN_CENTER, 3, 1); 
    lv_obj_set_grid_cell(spinbox_cont, LV_GRID_ALIGN_START, 1, 1, LV_GRID_ALIGN_CENTER, 3, 1);
  }

  lv_obj_t *label = lv_label_create(cont);
  lv_label_set_text(label, name.c_str());
  
  // row 1
  lv_obj_set_grid_cell(label, LV_GRID_ALIGN_START, 0, 2, LV_GRID_ALIGN_CENTER, 0, 1);

  label = lv_label_create(cont);
  lv_label_set_text(label, tr("Motor"));
  lv_obj_set_grid_cell(label, LV_GRID_ALIGN_START, 0, 1, LV_GRID_ALIGN_CENTER, 1, 1);
  lv_obj_set_grid_cell(motors_dd, LV_GRID_ALIGN_START, 1, 1, LV_GRID_ALIGN_CENTER, 1, 1);

  label = lv_label_create(cont);
  lv_label_set_text(label, tr("Tuning Goal"));
  lv_obj_set_grid_cell(label, LV_GRID_ALIGN_START, 0, 1, LV_GRID_ALIGN_CENTER, 2, 1);
  lv_obj_set_grid_cell(tuning_goal_dd, LV_GRID_ALIGN_START, 1, 1, LV_GRID_ALIGN_CENTER, 2, 1);

}

AutoTmcContainer::~AutoTmcContainer() {
  if (cont != NULL) {
    lv_obj_del(cont);
    cont = NULL;
  }
}

std::string AutoTmcContainer::get_config_macro() {
  // Index 0 is "Not Configured", added first in the constructor. Tested by
  // index because the label is translated and the motor names are not.
  if (lv_dropdown_get_selected(motors_dd) == 0) {
    return fmt::format("_GUPPY_DELETE_CONFIG SECTION=\"autotune_tmc {}\"", name);
  }

  char buf[128];
  lv_dropdown_get_selected_str(motors_dd, buf, sizeof(buf));
  std::string motor = std::string(buf);

  // Sent to Klipper as typed, so these options are never translated.
  lv_dropdown_get_selected_str(tuning_goal_dd, buf, sizeof(buf));
  if (has_sg) {
    auto sg_value = lv_spinbox_get_value(sensorless_threshold);
    return fmt::format("_GUPPY_SAVE_CONFIG SECTION=\"autotune_tmc {}\" KEY_VALUE=\"motor:{},tuning_goal:{},{}:{}\"",
		       name, motor, buf, sg_range.first == 0 ? "sg4_thrs" : "sgt", sg_value);
  } else {
    return fmt::format("_GUPPY_SAVE_CONFIG SECTION=\"autotune_tmc {}\" KEY_VALUE=\"motor:{},tuning_goal:{}\"",
		       name, motor, buf);
  }
}

TmcTunePanel::TmcTunePanel(KWebSocketClient &c)
  : ws(c)
  , cont(lv_obj_create(lv_scr_act()))
  , controls_cont(lv_obj_create(cont))
  , status_label(lv_label_create(controls_cont))
  , btns_cont(lv_obj_create(cont))
  // Always prompted, never governed by the emergency stop setting. SAVE_CONFIG
  // restarts Klipper, which ends any print, even one that is only paused. With
  // a prompt that cannot be turned off the click goes to the prompt, so the
  // event callback here is never registered and does nothing.
  , save_btn(btns_cont, &sd_img, tr("Save/Restart"), [](lv_event_t *) {}, this,
	     tr("Save these TMC settings to printer.cfg?\nKlipper restarts, which stops any print."),
	     [this]() { this->save_config(); }, false)
  , back_btn(btns_cont, &back, tr("Back"), [](lv_event_t *e) {
    TmcTunePanel *panel = (TmcTunePanel*)e->user_data;
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
      panel->background();
    }
  }, this)
{
  KWidget::null_on_delete(&cont);
  motor_parser._delim = ":";
  lv_obj_move_background(cont);
  lv_obj_set_size(cont, LV_PCT(100), LV_PCT(100));
  lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_all(cont, 0, 0);
  lv_obj_set_style_pad_row(cont, 0, 0);

  lv_obj_set_height(controls_cont, LV_PCT(100)); 
  lv_obj_set_flex_grow(controls_cont, 1);

  lv_obj_set_flex_flow(controls_cont, LV_FLEX_FLOW_COLUMN);

  lv_obj_set_width(status_label, LV_PCT(100));
  lv_label_set_long_mode(status_label, LV_LABEL_LONG_WRAP);
  lv_obj_add_flag(status_label, LV_OBJ_FLAG_HIDDEN);

  lv_obj_set_flex_flow(btns_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(btns_cont, 0, 0);
  lv_obj_set_style_pad_top(btns_cont, 5, 0);
  lv_obj_set_size(btns_cont, LV_SIZE_CONTENT, LV_PCT(100)); 
  lv_obj_set_flex_align(btns_cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
  lv_obj_add_flag(back_btn.get_container(), LV_OBJ_FLAG_FLOATING);  
  lv_obj_align(back_btn.get_container(), LV_ALIGN_BOTTOM_RIGHT, 0, -20);
  
}

TmcTunePanel::~TmcTunePanel() {
  if (cont != NULL) {
    lv_obj_del(cont);
    cont = NULL;
  }
}

void TmcTunePanel::init(json &j, fs::path &kp) {
  if (motor_parser.LoadFromFile(kp.string().c_str()) != 0) {
    spdlog::error("Failed to load motor_databse.cfg for TMC AUTOTUNE");
    return;
  }

  motor_index.clear();
  steppers.clear();

  // 0 reserved for no configuration
  auto motors = motor_parser.GetSections();
  int motor_idx = 1;
  for (auto &s : motors) {
    motor_index.insert({s.substr(s.find(' ') + 1), motor_idx++});
  }

  State *s = State::get_instance();
  auto v = s->get_data("/printer_state/configfile/config"_json_pointer);

  // Saving goes through two of our klippy extras. _GUPPY_LOAD_MODULE comes
  // from [guppy_module_loader], which guppy_cmd.cfg declares, and it loads
  // guppy_config_helper.py, which installer.sh links into klippy/extras on a
  // K1. A Debian install has neither. The loader is looked for in the raw
  // config because it reads no options, so configfile.settings never lists it.
  // The helper is a file on this machine, found the same way as the motor
  // database beside it.
  std::vector<std::string> missing;
  if (!v.contains("guppy_module_loader")) {
    missing.push_back("[guppy_module_loader]");
  }
  if (!fs::exists(kp.parent_path() / "guppy_config_helper.py")) {
    missing.push_back("klippy/extras/guppy_config_helper.py");
  }

  if (missing.empty()) {
    save_btn.enable();
    lv_obj_add_flag(status_label, LV_OBJ_FLAG_HIDDEN);
  } else {
    save_btn.disable();
    spdlog::warn("tmc autotune cannot save, printer is missing {}", fmt::join(missing, ", "));
    lv_label_set_text(status_label,
		      trf("Saving needs {}", fmt::join(missing, tr(" and "))).c_str());
    lv_obj_clear_flag(status_label, LV_OBJ_FLAG_HIDDEN);
  }

  std::map<std::string, json> tuned_config;
  std::vector<std::string> configured_steppers;

  for (auto &el : v.items()) {
    if (el.key().rfind("autotune_tmc ", 0) == 0) {
      // existing auto tune tmc configs      
      std::string stepper_name = el.key().substr(el.key().find(' ') + 1);
      tuned_config.insert({stepper_name, el.value()});

      spdlog::debug("found tuned stepper {}, {}", stepper_name, el.value().dump());
    }
    
    if (el.key().rfind("tmc", 0) == 0 && el.key().find(' ') != std::string::npos) {
      spdlog::debug("found configured tmc {}", el.key());      
      configured_steppers.push_back(el.key());
    }
  }

  for (auto &s : configured_steppers) {
    std::string tmctype = s.substr(0, s.find(' '));
    std::string stepper_name = s.substr(s.find(' ') + 1);
    spdlog::debug("tmctype {}, stepper {}, s {}", tmctype, stepper_name, s);
    
    auto endstop_pin = v[json::json_pointer(fmt::format("/{}/endstop_pin", stepper_name))];
    auto sg_range_el = tmc_sg_range.find(tmctype);
    bool has_virtual_endstop = !endstop_pin.is_null()
      && endstop_pin.template get<std::string>().find("virtual_endstop") != std::string::npos
      && sg_range_el != tmc_sg_range.end();

    spdlog::debug("has_virtual_endstop {}, {}, {}", !endstop_pin.is_null(),
		  !endstop_pin.is_null() ? endstop_pin.template get<std::string>().find("virtual_endstop") != std::string::npos : false,
		  !endstop_pin.is_null() ? endstop_pin.template get<std::string>(): "null");
    
    auto sg_range = sg_range_el != tmc_sg_range.end()
      ? sg_range_el->second
      : std::make_pair<int16_t, int16_t>(0, 0);

    const auto &el = tuned_config.find(stepper_name);
    if (el != tuned_config.end()) {
      auto motor = el->second["/motor"_json_pointer];
      auto goal = el->second["/tuning_goal"_json_pointer];
      auto sgthrs = el->second["/sg4_thrs"_json_pointer];
      
      spdlog::debug("found tuned stepper {}, {}, {}",
		    motor.is_null() ? "NULL" : motor.template get<std::string>(),
		    goal.is_null() ? "auto" : goal.template get<std::string>(),
		    sgthrs.is_null() ? 10 : std::stoi(sgthrs.template get<std::string>())
		    );

      int midx = 0;
      if (!motor.is_null()) {
	const auto &el = motor_index.find(motor.template get<std::string>());
	if (el != motor_index.end()) {
	  midx = el->second;
	}
      }

      int goal_idx = 0;
      if (!goal.is_null()) {
	const auto &el = goal_idx_map.find(goal.template get<std::string>());
	if (el != goal_idx_map.end()) {
	  goal_idx = el->second;
	}
      }

      int16_t sg_value = !sgthrs.is_null()
	? std::stoi(sgthrs.template get<std::string>())
	: (sg_range.first == 0 ? 80 : 1); // sg4 default 80, sgt default 1

      steppers.push_back(std::make_shared<AutoTmcContainer>(motors, el->first, midx, goal_idx,
							    has_virtual_endstop, sg_value, sg_range,
							    controls_cont));
    } else {
      spdlog::debug("did not find tuned config for stepper {}", s);
      int16_t sg_value = sg_range.first == 0 ? 80 : 1; // sg4 default 80, sgt default 1
      steppers.push_back(std::make_shared<AutoTmcContainer>(motors, stepper_name, 0, 0,
							    has_virtual_endstop, sg_value, sg_range,
							    controls_cont));
    }
  }
}

void TmcTunePanel::foreground() {
  lv_obj_move_foreground(cont);
}

void TmcTunePanel::background() {
  lv_obj_move_background(cont);
}

void TmcTunePanel::save_config() {
  // Nothing has ever declared [guppy_config_helper], so _GUPPY_SAVE_CONFIG was
  // never registered. Klipper refused the first line as an unknown command and
  // abandoned the SAVE_CONFIG after it, so Save did nothing. Loading the helper
  // here, the way TMC Metrics loads tmcstatus, needs no config change and no
  // restart, and the loader skips a module that is already loaded. See
  // docs/audit.md C25.
  std::vector<std::string> lines = {"_GUPPY_LOAD_MODULE SECTION=guppy_config_helper"};
  for (auto &s : steppers) {
    lines.push_back(s->get_config_macro());
  }
  lines.push_back("SAVE_CONFIG");

  ws.gcode_script(fmt::format("{}", fmt::join(lines, "\n")));
}
