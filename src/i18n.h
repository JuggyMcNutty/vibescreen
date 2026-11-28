#ifndef __I18N_H__
#define __I18N_H__

#include <cstddef>

// UI translation, keyed on the English text.
//
// tr("Back") returns the active language's string for "Back", or "Back" itself
// when that language has no entry, so a missing translation is English rather
// than a blank or a key. The pointer is either into the compiled catalog or
// the argument, so it lives as long as the argument does: for a literal, for
// the life of the program.
//
// The catalogs are compiled in from i18n/<code>.json by scripts/i18n.py, which
// writes src/i18n_catalog.cpp. Labels are set when panels are constructed, so
// the language is read once, by i18n::init before any panel exists, and a
// change takes effect on the next start. Anything that calls tr() before init,
// a global initialiser for example, gets English.
//
// Translate what the user reads. Never what Klipper or Moonraker reads: gcode,
// macro and object names, and any label the code later reads back as a value.
const char *tr(const char *en);

namespace i18n {
  struct Entry {
    const char *en;
    const char *text;
  };

  struct Language {
    const char *code;      // "ru", the value stored as /language
    const char *name;      // in its own language, for the picker
    bool reviewed;         // false for a draft no native speaker has checked
    const Entry *entries;  // sorted by strcmp on en
    size_t count;
  };

  // English is index 0 and has no entries.
  extern const Language languages[];
  extern const size_t language_count;

  // Reads /language from Config. Unknown or absent means English.
  void init();

  // The active language, by index into languages.
  size_t current();
}

#endif // __I18N_H__
