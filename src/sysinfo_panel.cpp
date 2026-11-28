#include "sysinfo_panel.h"
#include "i18n.h"
#include "utils.h"
#include "config.h"
#include "update_check.h"
#include "theme.h"
#include "spdlog/spdlog.h"
#include "guppyscreen.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <vector>

#include <experimental/filesystem>

namespace fs = std::experimental::filesystem;

LV_IMG_DECLARE(back);

#ifdef GUPPYSCREEN_VERSION
#define GS_VERSION GUPPYSCREEN_VERSION
#else
#define GS_VERSION "dev-snapshot"
#endif

std::vector<std::string> SysInfoPanel::log_levels = {
  "trace",
  "debug",
  "info"
};

std::vector<std::string> SysInfoPanel::themes = {
  "blue",
  "red",
  "green",
  "purple",
  "pink",
  "yellow"
};

// One table per dropdown, in dropdown order, so the selected index is the
// lookup in both directions. These used to be found by the selected label's
// text, which stops matching the moment the label is translated.
struct Choice {
  const char *label;
  int32_t value;
};

// Signed, because Never is -1.
static const std::vector<Choice> sleep_choices = {
  {N_("Never"), -1},
  {N_("5 Minutes"), 300},
  {N_("10 Minutes"), 600},
  {N_("30 Minutes"), 1800},
  {N_("1 Hour"), 3600},
  {N_("5 Hours"), 18000}
};

// How often to ask GitHub whether there is a newer release. Hourly is the
// floor: the check spawns update.sh, and there is nothing to gain from asking
// more often than releases appear.
static const std::vector<Choice> update_choices = {
  {N_("Hourly"), 1},
  {N_("6 Hours"), 6},
  {N_("12 Hours"), 12},
  {N_("Daily"), 24},
  {N_("Weekly"), 168}
};

static std::string choice_options(const std::vector<Choice> &choices) {
  std::string opts;
  for (const auto &c : choices) {
    if (!opts.empty()) {
      opts += "\n";
    }
    opts += tr(c.label);
  }
  return opts;
}

// The dropdown index holding value, or -1.
static int32_t choice_index(const std::vector<Choice> &choices, int32_t value) {
  for (size_t i = 0; i < choices.size(); i++) {
    if (choices[i].value == value) {
      return (int32_t)i;
    }
  }
  return -1;
}

// One setting per row: a label that takes what is left and wraps, then its
// control. The label used to be aligned left and the control right inside the
// same box, so a long label ran underneath the control, which a translation
// does as soon as it is longer than the English.
// Offers the restart a language change needs. Asked in the language being
// left, which is the one the user just read the list in.
static void prompt_restart() {
  static const char *btns[] = {tr("Restart Guppy"), tr("Cancel"), ""};
  lv_obj_t *box = lv_msgbox_create(NULL, NULL,
				   tr("Restart Guppy Screen now to show the new language?"),
				   btns, false);
  lv_obj_t *text = lv_msgbox_get_text(box);
  lv_obj_set_width(text, LV_PCT(100));
  lv_obj_set_style_text_align(text, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_width(box, LV_PCT(60));
  lv_obj_t *btnm = lv_msgbox_get_btns(box);
  lv_obj_set_size(btnm, LV_PCT(100), lv_font_get_line_height(lv_obj_get_style_text_font(btnm, LV_PART_ITEMS)) * 5 / 2);
  lv_btnmatrix_set_btn_ctrl(btnm, 0, LV_BTNMATRIX_CTRL_CHECKED);
  lv_obj_center(box);
  lv_obj_add_event_cb(box, [](lv_event_t *e) {
    lv_obj_t *obj = lv_obj_get_parent(lv_event_get_target(e));
    KGuard::event("SysInfoPanel language restart", [&] {
      if (lv_msgbox_get_active_btn(obj) == 0) {
	KUtils::restart_guppy();
      }
    });
    lv_msgbox_close(obj);
  }, LV_EVENT_VALUE_CHANGED, NULL);
}

static lv_obj_t *setting_row(lv_obj_t *row, lv_obj_t *control, const char *text) {
  lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(row, 0, 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *l = lv_label_create(row);
  lv_label_set_text(l, text);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_flex_grow(l, 1);
  // The label is created after the control, so move it in front of it.
  lv_obj_move_to_index(l, 0);
  return l;
}

// Wide enough for the longest option plus the arrow. LVGL draws a dropdown's
// selected text unclipped from the left, so an option wider than the box ran
// under the arrow; "10 Minutes" did in English already.
static void fit_dropdown(lv_obj_t *dd) {
  const lv_font_t *font = lv_obj_get_style_text_font(dd, LV_PART_MAIN);
  lv_coord_t widest = 0;
  for (uint32_t i = 0; i < lv_dropdown_get_option_cnt(dd); i++) {
    char buf[128];
    lv_dropdown_set_selected(dd, i);
    lv_dropdown_get_selected_str(dd, buf, sizeof(buf));
    lv_point_t size;
    lv_txt_get_size(&size, buf, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    widest = LV_MAX(widest, size.x);
  }
  lv_point_t arrow;
  lv_txt_get_size(&arrow, LV_SYMBOL_DOWN, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  lv_coord_t pad = lv_obj_get_style_pad_left(dd, LV_PART_MAIN)
    + lv_obj_get_style_pad_right(dd, LV_PART_MAIN)
    + 2 * lv_obj_get_style_border_width(dd, LV_PART_MAIN);
  lv_obj_set_width(dd, widest + arrow.x + pad + lv_obj_get_style_pad_column(lv_obj_get_parent(dd), 0));
  // Shorter than the theme's dropdown, so eight settings fit the column at
  // 800x480 without scrolling.
  lv_obj_set_style_pad_ver(dd, lv_font_get_line_height(font) / 3, LV_PART_MAIN);
  lv_obj_set_style_max_width(dd, LV_PCT(60), LV_PART_MAIN);
}

SysInfoPanel::SysInfoPanel()
  : cont(lv_obj_create(lv_scr_act()))
  , left_cont(lv_obj_create(cont))
  , right_cont(lv_obj_create(cont))
  , network_label(lv_label_create(right_cont))

    // display sleep
  , disp_sleep_cont(lv_obj_create(left_cont))
  , display_sleep_dd(lv_dropdown_create(disp_sleep_cont))

    // log level
  , ll_cont(lv_obj_create(left_cont))
  , loglevel_dd(lv_dropdown_create(ll_cont))
  , loglevel(1)

    // estop prompt
  , estop_toggle_cont(lv_obj_create(left_cont))
  , prompt_estop_toggle(lv_switch_create(estop_toggle_cont))

    // Z axis icons
  , z_icon_toggle_cont(lv_obj_create(left_cont))
  , z_icon_toggle(lv_switch_create(z_icon_toggle_cont))

    // update checking
  , update_check_cont(lv_obj_create(left_cont))
  , update_check_toggle(lv_switch_create(update_check_cont))
  , update_interval_cont(lv_obj_create(left_cont))
  , update_interval_dd(lv_dropdown_create(update_interval_cont))

  // log level
  , theme_cont(lv_obj_create(left_cont))
  , theme_dd(lv_dropdown_create(theme_cont))
  , theme(0)

  , language_cont(lv_obj_create(left_cont))
  , language_dd(lv_dropdown_create(language_cont))
  , language(i18n::current())

  , back_btn(cont, &back, tr("Back"), &SysInfoPanel::_handle_callback, this)
{
  lv_obj_move_background(cont);
  lv_obj_clear_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(cont, LV_PCT(100), LV_PCT(100));
  lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_ROW);

  // Scrolls once the settings outgrow it, which the 272px panel does.
  lv_obj_set_scroll_dir(left_cont, LV_DIR_VER);
  lv_obj_set_size(left_cont, LV_PCT(50), LV_PCT(100));
  lv_obj_set_flex_flow(left_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(left_cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

  lv_obj_clear_flag(right_cont, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(right_cont, LV_PCT(50), LV_PCT(100));  
  lv_obj_set_flex_flow(right_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(right_cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

  Config *conf = Config::get_instance();
  setting_row(disp_sleep_cont, display_sleep_dd, tr("Display Sleep"));
  lv_dropdown_set_options(display_sleep_dd, choice_options(sleep_choices).c_str());
  fit_dropdown(display_sleep_dd);
  lv_dropdown_set_selected(display_sleep_dd, 0);

  auto v = conf->get_json("/display_sleep_sec");
  if (!v.is_null()) {
    int32_t idx = choice_index(sleep_choices, v.template get<int32_t>());
    if (idx >= 0) {
      lv_dropdown_set_selected(display_sleep_dd, idx);
    }
  }
  lv_obj_add_event_cb(display_sleep_dd, &SysInfoPanel::_handle_callback,
		      LV_EVENT_VALUE_CHANGED, this);
  
  setting_row(ll_cont, loglevel_dd, tr("Log Level"));

  lv_dropdown_set_options(loglevel_dd, fmt::format("{}", fmt::join(log_levels, "\n")).c_str());
  fit_dropdown(loglevel_dd);
  lv_dropdown_set_selected(loglevel_dd, 0);

  auto df = conf->get_json("/default_printer");
  json j_null;
  v = !df.empty() ? conf->get_json(conf->df() + "log_level") : j_null;
  if (!v.is_null()) {
    auto it = std::find(log_levels.begin(), log_levels.end(), v.template get<std::string>());
    if (it != std::end(log_levels)) {
      loglevel = std::distance(log_levels.begin(), it);
      lv_dropdown_set_selected(loglevel_dd, loglevel);
    }
  } else {
    lv_dropdown_set_selected(loglevel_dd, loglevel);
  }

  lv_obj_add_event_cb(loglevel_dd, &SysInfoPanel::_handle_callback,
		      LV_EVENT_VALUE_CHANGED, this);

  setting_row(estop_toggle_cont, prompt_estop_toggle, tr("Prompt Emergency Stop"));

  v = conf->get_json("/prompt_emergency_stop");
  if (!v.is_null()) {
    if (v.template get<bool>()) {
      lv_obj_add_state(prompt_estop_toggle, LV_STATE_CHECKED);
    } else {
      lv_obj_clear_state(prompt_estop_toggle, LV_STATE_CHECKED);
    }
  } else {
    lv_obj_add_state(prompt_estop_toggle, LV_STATE_CHECKED);
  }

  lv_obj_add_event_cb(prompt_estop_toggle, &SysInfoPanel::_handle_callback,
		      LV_EVENT_VALUE_CHANGED, this);

    /* Z icon selection */
  setting_row(z_icon_toggle_cont, z_icon_toggle, tr("Invert Z Arrows"));

  v = conf->get_json("/invert_z_arrows");
  if (!v.is_null()) {
    if (v.template get<bool>()) {
      lv_obj_add_state(z_icon_toggle, LV_STATE_CHECKED);
    } else {
      lv_obj_clear_state(z_icon_toggle, LV_STATE_CHECKED);
    }
  } else {
    // Default is cleared
    lv_obj_clear_state(z_icon_toggle, LV_STATE_CHECKED);
  }

  lv_obj_add_event_cb(z_icon_toggle, &SysInfoPanel::_handle_callback,
		      LV_EVENT_VALUE_CHANGED, this);

  /* Update checking */
  setting_row(update_check_cont, update_check_toggle, tr("Check for Updates"));

  v = conf->get_json("/update_check_enabled");
  // Default on. Absent means a config written before this existed.
  if (v.is_null() || v.template get<bool>()) {
    lv_obj_add_state(update_check_toggle, LV_STATE_CHECKED);
  } else {
    lv_obj_clear_state(update_check_toggle, LV_STATE_CHECKED);
  }

  lv_obj_add_event_cb(update_check_toggle, &SysInfoPanel::_handle_callback,
		      LV_EVENT_VALUE_CHANGED, this);

  setting_row(update_interval_cont, update_interval_dd, tr("Check Every"));
  lv_dropdown_set_options(update_interval_dd, choice_options(update_choices).c_str());
  fit_dropdown(update_interval_dd);
  lv_dropdown_set_selected(update_interval_dd, 0);

  v = conf->get_json("/update_check_interval_hours");
  int32_t update_idx = v.is_number() ? choice_index(update_choices, v.template get<int32_t>()) : -1;
  if (update_idx >= 0) {
    lv_dropdown_set_selected(update_interval_dd, update_idx);
  } else if (!v.is_number()) {
    lv_dropdown_set_selected(update_interval_dd, choice_index(update_choices, 24));
  }

  lv_obj_add_event_cb(update_interval_dd, &SysInfoPanel::_handle_callback,
		      LV_EVENT_VALUE_CHANGED, this);

  // theme dropdown
  setting_row(theme_cont, theme_dd, tr("Theme Color"));

  lv_dropdown_set_options(theme_dd, fmt::format("{}", fmt::join(themes, "\n")).c_str());
  fit_dropdown(theme_dd);
  lv_dropdown_set_selected(theme_dd, 0);

  v = conf->get_json("/theme");
  if (!v.is_null()) {
      auto it = std::find(themes.begin(), themes.end(), v.template get<std::string>());
      if (it != std::end(themes)) {
          theme = std::distance(themes.begin(), it);
          lv_dropdown_set_selected(theme_dd, theme);
      }
  } else {
      lv_dropdown_set_selected(theme_dd, theme);
  }
  lv_obj_add_event_cb(theme_dd, &SysInfoPanel::_handle_callback,
                      LV_EVENT_VALUE_CHANGED, this);

  // Each language by its own name, so someone who cannot read the current one
  // can still find theirs.
  setting_row(language_cont, language_dd, tr("Language"));
  std::string names;
  for (size_t i = 0; i < i18n::language_count; i++) {
    if (i > 0) {
      names += "\n";
    }
    names += i18n::languages[i].name;
  }
  lv_dropdown_set_options(language_dd, names.c_str());
  fit_dropdown(language_dd);
  lv_dropdown_set_selected(language_dd, language);
  lv_obj_add_event_cb(language_dd, &SysInfoPanel::_handle_callback,
		      LV_EVENT_VALUE_CHANGED, this);


  lv_obj_add_flag(back_btn.get_container(), LV_OBJ_FLAG_FLOATING);	
  lv_obj_align(back_btn.get_container(), LV_ALIGN_BOTTOM_RIGHT, 0, 0);
}

SysInfoPanel::~SysInfoPanel() {
  if (cont != NULL) {
    lv_obj_del(cont);
    cont = NULL;
  }
}

void SysInfoPanel::foreground() {
  lv_obj_move_foreground(cont);

  auto ifaces = KUtils::get_interfaces();
  std::vector<std::string> network_detail;
  network_detail.push_back(tr("Network"));
  for (auto &iface : ifaces) {
    auto ip = KUtils::interface_ip(iface);
    network_detail.push_back(fmt::format("\t{}: {}", iface, ip));
  }
  lv_label_set_text(network_label, fmt::format("{}\n\nGuppyScreen\n\tVersion: " GS_VERSION,
					       fmt::join(network_detail, "\n")).c_str());
}

void SysInfoPanel::handle_callback(lv_event_t *e)
{
  if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
    lv_obj_t *btn = lv_event_get_current_target(e);

    if (btn == back_btn.get_container())
    {
      lv_obj_move_background(cont);
    }
  }
  else if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
    lv_obj_t *obj = lv_event_get_target(e);
    Config *conf = Config::get_instance();
    if (obj == loglevel_dd) {
      auto idx = lv_dropdown_get_selected(loglevel_dd);
      if (idx != loglevel) {
        if (loglevel < log_levels.size()) {
          loglevel = idx;
          auto ll = spdlog::level::from_str(log_levels[loglevel]);

          spdlog::set_level(ll);
          spdlog::flush_on(ll);
          spdlog::debug("setting log_level to {}", log_levels[loglevel]);
          conf->set<std::string>(conf->df() + "log_level", log_levels[loglevel]);
          conf->save();
        }
      }
    }
    else if (obj == prompt_estop_toggle) {
      bool should_prompt = lv_obj_has_state(prompt_estop_toggle, LV_STATE_CHECKED);
      conf->set<bool>("/prompt_emergency_stop", should_prompt);
      conf->save();
    }
    else if (obj == display_sleep_dd) {
      uint32_t idx = lv_dropdown_get_selected(display_sleep_dd);
      if (idx < sleep_choices.size()) {
        conf->set<int32_t>("/display_sleep_sec", sleep_choices[idx].value);
        conf->save();
      }
    }
    else if (obj == update_check_toggle) {
      bool enabled = lv_obj_has_state(update_check_toggle, LV_STATE_CHECKED);
      conf->set<bool>("/update_check_enabled", enabled);
      conf->save();
      // Takes effect now rather than at the next poll, so switching it off
      // also clears a notice already on screen.
      UpdateCheck::reconfigure();
    }
    else if (obj == update_interval_dd) {
      uint32_t idx = lv_dropdown_get_selected(update_interval_dd);
      if (idx < update_choices.size()) {
        conf->set<int32_t>("/update_check_interval_hours", update_choices[idx].value);
        conf->save();
        UpdateCheck::reconfigure();
      }
    }
    else if (obj == z_icon_toggle) {
      bool inverted = lv_obj_has_state(z_icon_toggle, LV_STATE_CHECKED);
      conf->set<bool>("/invert_z_arrows", inverted);
      conf->save();
    } else if (obj == language_dd) {
      auto idx = lv_dropdown_get_selected(language_dd);
      if (idx != language && idx < i18n::language_count) {
        language = idx;
        conf->set<std::string>("/language", i18n::languages[idx].code);
        conf->save();
        // Labels are set when panels are built, so a new language needs a
        // restart. Asked rather than done, since a restart in the middle of
        // something is not what anyone picking from a list expects.
        prompt_restart();
      }
    } else if (obj == theme_dd) {
      auto idx = lv_dropdown_get_selected(theme_dd);
      if (idx != theme) {
        theme = idx;
        auto selected_theme = themes[theme];
        conf->set<std::string>("/theme", selected_theme);
        conf->save();
        auto theme_config = fs::canonical(conf->get_path()).parent_path() / "themes" / (selected_theme + ".json");
        ThemeConfig::get_instance()->init(theme_config);
        GuppyScreen::refresh_theme();
      }
    }
  }
}
