#include "i18n.h"
#include "config.h"
#include "spdlog/spdlog.h"

#include <cstring>
#include <string>

namespace {
  size_t active = 0;
}

const char *tr(const char *en) {
  if (en == nullptr || active == 0) {
    return en;
  }
  const i18n::Language &lang = i18n::languages[active];
  size_t lo = 0;
  size_t hi = lang.count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int c = std::strcmp(lang.entries[mid].en, en);
    if (c == 0) {
      return lang.entries[mid].text;
    }
    if (c < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return en;
}

void i18n::init() {
  active = 0;
  const json &v = Config::get_instance()->get_json("/language");
  if (!v.is_string()) {
    return;
  }
  std::string code = v.template get<std::string>();
  for (size_t i = 0; i < language_count; i++) {
    if (code == languages[i].code) {
      active = i;
      spdlog::info("language {} ({}){}", code, languages[i].name,
		   languages[i].reviewed ? "" : ", an unreviewed draft");
      return;
    }
  }
  spdlog::warn("unknown language '{}' in config, using English", code);
}

size_t i18n::current() {
  return active;
}
