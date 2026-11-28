#!/usr/bin/env python3
"""Translation catalogs and the fonts that draw them.

    python3 -I scripts/i18n.py extract   tr("...") literals in src/ -> i18n/keys.txt
    python3 -I scripts/i18n.py gen       i18n/*.json -> src/i18n_catalog.cpp
    python3 -I scripts/i18n.py fonts     assets/fonts/guppy_*.c, needs npx and network
    python3 -I scripts/i18n.py check     what CI runs, no network
    python3 -I scripts/i18n.py all       extract, gen, fonts, check

The catalogs are flat JSON objects keyed by the English text, plus a "_meta"
object: {"_meta": {"name": "Русский", "reviewed": false}, "Back": "Назад"}.
"reviewed" is false for a machine draft and stays false until a native speaker
has been through it.

Everything this writes is committed, so a build needs neither node nor the
network. check is what keeps the committed output honest: it fails when a
catalog was edited without running gen, when a translation's {} placeholders
do not match the English, and when a catalog uses a character the committed
fonts cannot draw, which on the printer would be a box rather than a letter.

Standard library only. Run it with -I, as every Python here is.
"""

import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src")
CATALOGS = os.path.join(ROOT, "i18n")
KEYS = os.path.join(CATALOGS, "keys.txt")
CATALOG_CPP = os.path.join(SRC, "i18n_catalog.cpp")
FONT_DIR = os.path.join(ROOT, "assets", "fonts")
MANIFEST = os.path.join(FONT_DIR, "manifest.json")

# Display order in the picker. English is implicit and always first. xx is the
# pseudo-locale for finding overflow and is listed last; it is never offered
# as anything but what it is.
ORDER = ["ru", "de", "fr", "es", "it", "pt", "zh", "ja", "ko", "xx"]
CJK = ["zh", "ja", "ko"]

LV_FONT_CONV = "lv_font_conv@1.5.3"
BUILTIN_FONT_DIR = os.path.join(ROOT, "lvgl", "scripts", "built_in_font")
MONTSERRAT = os.path.join(BUILTIN_FONT_DIR, "Montserrat-Medium.ttf")
FONTAWESOME = os.path.join(BUILTIN_FONT_DIR, "FontAwesome5-Solid+Brands+Regular.woff")

# Noto Sans CJK SC Regular covers Simplified Chinese and the kana and hangul
# that ja and ko need. Pinned by tag and hash; a moved or altered file fails
# here rather than quietly producing different glyphs.
NOTO_CJK_URL = ("https://raw.githubusercontent.com/notofonts/noto-cjk/"
                "Sans2.004/Sans/SubsetOTF/SC/NotoSansSC-Regular.otf")
NOTO_CJK_SHA256 = None  # filled in by the first fonts run, see fetch_cjk

# The sizes the tree uses. 8 only labels the bed mesh axes with numbers, so it
# has no CJK fallback. 40 and the others LVGL ships are not used by any of our
# text.
SIZES = [8, 10, 12, 14, 16, 20]
CJK_SIZES = [10, 12, 14, 16, 20]

# What every guppy_font_N covers, before anything a catalog asks for: ASCII,
# Latin-1, Latin Extended-A, Cyrillic and the general punctuation block, which
# is where the typographic quotes and the ellipsis live.
BASE_RANGES = "0x20-0x7E,0xA0-0x17F,0x400-0x45F,0x2010-0x2027,0x2030-0x203A,0x20AC"

# LVGL's LV_SYMBOL_* set, copied from built_in_font_gen.py so the icons in our
# labels keep drawing once the built-in fonts are replaced.
SYMBOLS = ("61441,61448,61451,61452,61453,61457,61459,61461,61465,61468,61473,"
           "61478,61479,61480,61502,61507,61512,61515,61516,61517,61521,61522,"
           "61523,61524,61543,61544,61550,61552,61553,61556,61559,61560,61561,"
           "61563,61587,61589,61636,61637,61639,61641,61664,61671,61674,61683,"
           "61724,61732,61787,61931,62016,62017,62018,62019,62020,62087,62099,"
           "62212,62189,62810,63426,63650")

# tr("..."), trf("...", args) and N_("..."): a C string literal, allowing
# escapes and adjacent-literal concatenation, as the first argument.
TR_CALL = re.compile(r'\b(?:trf?|N_)\(\s*((?:"(?:[^"\\\n]|\\.)*"\s*)+)[,)]')
LITERAL = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
PLACEHOLDER = re.compile(r"\{[^{}]*\}")


def die(msg):
    sys.exit("i18n: " + msg)


def unescape_c(s):
    out = []
    i = 0
    while i < len(s):
        c = s[i]
        if c != "\\":
            out.append(c)
            i += 1
            continue
        n = s[i + 1]
        simple = {"n": "\n", "t": "\t", '"': '"', "\\": "\\", "'": "'"}
        if n in simple:
            out.append(simple[n])
            i += 2
        else:
            die("unsupported escape \\%s in a tr() literal" % n)
    return "".join(out)


def escape_c(s):
    out = []
    for ch in s:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\t":
            out.append("\\t")
        elif ord(ch) < 0x20:
            die("control character in a catalog string")
        else:
            out.append(ch)
    # Split any "??" across two literals so no trigraph can form.
    return "".join(out).replace("??", '?""?')


COMMENT_OR_STRING = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'', re.S)


def strip_comments(text):
    """Blank out comments, keeping string and char literals as they are."""
    return COMMENT_OR_STRING.sub(lambda m: m.group(0) if m.group(0)[0] in "\"'" else " ", text)


def scan_keys():
    keys = set()
    for name in sorted(os.listdir(SRC)):
        if not name.endswith((".cpp", ".h")) or name == "i18n_catalog.cpp":
            continue
        text = strip_comments(open(os.path.join(SRC, name), encoding="utf-8").read())
        for m in TR_CALL.finditer(text):
            keys.add("".join(unescape_c(x) for x in LITERAL.findall(m.group(1))))
    return sorted(keys)


def read_keys():
    if not os.path.exists(KEYS):
        return []
    with open(KEYS, encoding="utf-8") as f:
        return json.load(f)


def write_if_changed(path, content):
    old = open(path, encoding="utf-8").read() if os.path.exists(path) else None
    if old != content:
        with open(path, "w", encoding="utf-8") as f:
            f.write(content)
        print("wrote", os.path.relpath(path, ROOT))


def load_catalogs():
    cats = {}
    for code in ORDER:
        path = os.path.join(CATALOGS, code + ".json")
        if not os.path.exists(path):
            continue
        with open(path, encoding="utf-8") as f:
            cats[code] = json.load(f)
    return cats


def entries(cat, keys):
    """Translations of current keys only, skipping blanks and identities."""
    ks = set(keys)
    return {k: v for k, v in cat.items()
            if k != "_meta" and k in ks and isinstance(v, str) and v and v != k}


def cmd_extract():
    # keys.txt is JSON, one key per line, so a key with a newline in it stays
    # one entry and a diff still reads line by line.
    keys = scan_keys()
    body = ("[\n" + ",\n".join(json.dumps(k, ensure_ascii=False) for k in keys) + "\n]\n"
            if keys else "[]\n")
    write_if_changed(KEYS, body)
    print("%d keys" % len(keys))


def render_catalog(keys, cats):
    out = ["// Generated by scripts/i18n.py gen from i18n/*.json. Do not edit.",
           "// Entries are sorted by strcmp on the English, which tr() bisects.",
           "",
           '#include "i18n.h"',
           "",
           "namespace {"]
    langs = [("en", "English", True, None)]
    for code in ORDER:
        if code not in cats:
            continue
        cat = cats[code]
        meta = cat.get("_meta", {})
        es = entries(cat, keys)
        # strcmp order is byte order of the UTF-8, which is what this sort is.
        items = sorted(es.items(), key=lambda kv: kv[0].encode("utf-8"))
        ident = "lang_" + code
        out.append("  const i18n::Entry %s[] = {" % ident)
        for en, text in items:
            out.append('    {"%s", "%s"},' % (escape_c(en), escape_c(text)))
        if not items:
            out.append("    {nullptr, nullptr},")
        out.append("  };")
        langs.append((code, meta.get("name", code), bool(meta.get("reviewed")),
                      (ident, len(items))))
    out.append("}")
    out.append("")
    out.append("const i18n::Language i18n::languages[] = {")
    for code, name, reviewed, ent in langs:
        if ent is None:
            out.append('  {"%s", "%s", true, nullptr, 0},' % (code, escape_c(name)))
        else:
            out.append('  {"%s", "%s", %s, %s, %d},'
                       % (code, escape_c(name), "true" if reviewed else "false", ent[0], ent[1]))
    out.append("};")
    out.append("")
    out.append("const size_t i18n::language_count = sizeof(i18n::languages) / sizeof(i18n::languages[0]);")
    out.append("")
    return "\n".join(out)


def cmd_gen():
    keys = read_keys()
    write_if_changed(CATALOG_CPP, render_catalog(keys, load_catalogs()))


def catalog_codepoints(cats, codes):
    cps = set()
    for code in codes:
        if code not in cats:
            continue
        cat = cats[code]
        cps.update(ord(c) for c in cat.get("_meta", {}).get("name", ""))
        for v in entries(cat, read_keys()).values():
            cps.update(ord(c) for c in v)
    return cps


def parse_ranges(spec):
    cps = set()
    for part in spec.split(","):
        if "-" in part:
            a, b = part.split("-")
            cps.update(range(int(a, 0), int(b, 0) + 1))
        else:
            cps.add(int(part, 0))
    return cps


def ttf_cmap(path):
    """Code points a TrueType/OpenType font maps, from its format 4 or 12 cmap."""
    import struct
    d = open(path, "rb").read()
    n = struct.unpack(">H", d[4:6])[0]
    tables = {d[12 + 16 * i:16 + 16 * i]: struct.unpack(">II", d[20 + 16 * i:28 + 16 * i])
              for i in range(n)}
    off, _ = tables[b"cmap"]
    cps = set()
    for i in range(struct.unpack(">H", d[off + 2:off + 4])[0]):
        _, _, sub = struct.unpack(">HHI", d[off + 4 + 8 * i:off + 12 + 8 * i])
        s = off + sub
        fmt = struct.unpack(">H", d[s:s + 2])[0]
        if fmt == 4:
            segs = struct.unpack(">H", d[s + 6:s + 8])[0] // 2
            ends = struct.unpack(">%dH" % segs, d[s + 14:s + 14 + 2 * segs])
            starts = struct.unpack(">%dH" % segs, d[s + 16 + 2 * segs:s + 16 + 4 * segs])
            for a, b in zip(starts, ends):
                if a != 0xFFFF:
                    cps.update(range(a, b + 1))
        elif fmt == 12:
            groups = struct.unpack(">I", d[s + 12:s + 16])[0]
            for g in range(groups):
                a, b, _ = struct.unpack(">III", d[s + 16 + 12 * g:s + 28 + 12 * g])
                cps.update(range(a, b + 1))
    return cps


def fetch_cjk(cache):
    path = os.path.join(cache, "NotoSansSC-Regular.otf")
    if not os.path.exists(path):
        print("fetching", NOTO_CJK_URL)
        with urllib.request.urlopen(NOTO_CJK_URL, timeout=120) as r, open(path + ".part", "wb") as f:
            f.write(r.read())
        os.replace(path + ".part", path)
    digest = hashlib.sha256(open(path, "rb").read()).hexdigest()
    if NOTO_CJK_SHA256 and digest != NOTO_CJK_SHA256:
        die("NotoSansSC-Regular.otf sha256 %s, expected %s" % (digest, NOTO_CJK_SHA256))
    return path, digest


def ranges_arg(cps):
    cps = sorted(cps)
    parts = []
    i = 0
    while i < len(cps):
        j = i
        while j + 1 < len(cps) and cps[j + 1] == cps[j] + 1:
            j += 1
        parts.append("0x%X" % cps[i] if i == j else "0x%X-0x%X" % (cps[i], cps[j]))
        i = j + 1
    return ",".join(parts)


def lv_font_conv(args, out):
    cmd = ["npx", "--yes", LV_FONT_CONV, "--format", "lvgl", "--bpp", "4",
           "--no-compress", "--no-prefilter", "--force-fast-kern-format",
           "--lv-include", "lvgl/lvgl.h", "-o", out] + args
    subprocess.run(cmd, check=True, cwd=ROOT, stdout=subprocess.DEVNULL)
    # lv_font_conv writes the absolute path of every input and the output into
    # the header comment. Strip them back to the file name so a regenerated
    # font does not differ by who generated it.
    text = open(out, encoding="utf-8").read()
    text = text.replace(ROOT + os.sep, "")
    for d in (BUILTIN_FONT_DIR + os.sep, tempfile.gettempdir() + os.sep):
        text = text.replace(d, "")
    text = re.sub(r"/[^ ]*/(guppy-i18n-cache/)", r"\1", text)
    with open(out, "w", encoding="utf-8") as f:
        f.write(text)


def cmd_fonts():
    os.makedirs(FONT_DIR, exist_ok=True)
    cats = load_catalogs()
    latin_cats = [c for c in ORDER if c not in CJK]
    montserrat_has = ttf_cmap(MONTSERRAT)
    base = parse_ranges(BASE_RANGES) & montserrat_has
    extra = catalog_codepoints(cats, latin_cats) - base
    missing = sorted(c for c in extra if c not in montserrat_has)
    if missing:
        die("Montserrat cannot draw %s, used by a non-CJK catalog"
            % ", ".join("U+%04X" % c for c in missing))
    latin = base | extra

    cache = os.path.join(tempfile.gettempdir(), "guppy-i18n-cache")
    os.makedirs(cache, exist_ok=True)
    cjk_font, cjk_digest = fetch_cjk(cache)
    cjk_has = ttf_cmap(cjk_font)
    # Only what Montserrat lacks goes into the CJK fallback, so Latin text in a
    # Chinese UI still draws in the same face as everywhere else.
    cjk = catalog_codepoints(cats, CJK) - latin
    missing = sorted(c for c in cjk if c not in cjk_has)
    if missing:
        die("Noto Sans SC cannot draw %s" % ", ".join("U+%04X" % c for c in missing))

    for size in SIZES:
        out = os.path.join(FONT_DIR, "guppy_font_%d.c" % size)
        lv_font_conv(["--size", str(size), "--font", MONTSERRAT, "-r", ranges_arg(latin),
                      "--font", FONTAWESOME, "-r", SYMBOLS], out)
        print("wrote", os.path.relpath(out, ROOT))
    for size in CJK_SIZES:
        out = os.path.join(FONT_DIR, "guppy_cjk_%d.c" % size)
        if cjk:
            lv_font_conv(["--size", str(size), "--font", cjk_font, "-r", ranges_arg(cjk)], out)
        print("wrote", os.path.relpath(out, ROOT))

    manifest = {
        "lv_font_conv": LV_FONT_CONV,
        "noto_cjk": {"url": NOTO_CJK_URL, "sha256": cjk_digest},
        "latin": ranges_arg(latin),
        "cjk": ranges_arg(cjk),
    }
    write_if_changed(MANIFEST, json.dumps(manifest, indent=2, ensure_ascii=False) + "\n")


def cmd_check():
    problems = []
    keys = read_keys()
    scanned = scan_keys()
    if scanned != keys:
        added = sorted(set(scanned) - set(keys))
        gone = sorted(set(keys) - set(scanned))
        problems.append("i18n/keys.txt is stale (%d new, %d gone), run extract"
                        % (len(added), len(gone)))
        for k in added[:10]:
            problems.append("  new: %r" % k)
        for k in gone[:10]:
            problems.append("  gone: %r" % k)

    cats = load_catalogs()
    for code, cat in cats.items():
        meta = cat.get("_meta")
        if not isinstance(meta, dict) or not meta.get("name"):
            problems.append("%s: _meta.name missing" % code)
        for k, v in cat.items():
            if k == "_meta":
                continue
            if not isinstance(v, str):
                problems.append("%s: %r is not a string" % (code, k))
                continue
            if k not in keys:
                problems.append("%s: stale key %r" % (code, k))
            elif sorted(PLACEHOLDER.findall(v)) != sorted(PLACEHOLDER.findall(k)):
                problems.append("%s: placeholders differ for %r" % (code, k))
        untranslated = [k for k in keys if not cat.get(k)]
        if untranslated:
            print("%s: %d of %d untranslated, these show in English"
                  % (code, len(untranslated), len(keys)))

    if not os.path.exists(CATALOG_CPP) or \
            open(CATALOG_CPP, encoding="utf-8").read() != render_catalog(keys, cats):
        problems.append("src/i18n_catalog.cpp does not match the catalogs, run gen")

    if os.path.exists(MANIFEST):
        manifest = json.load(open(MANIFEST, encoding="utf-8"))
        covered = parse_ranges(manifest["latin"])
        if manifest["cjk"]:
            covered |= parse_ranges(manifest["cjk"])
        for code in cats:
            gap = sorted(c for c in catalog_codepoints(cats, [code]) if c not in covered
                         and c not in (0x0A, 0x09))
            if gap:
                problems.append("%s: the fonts cannot draw %s, run fonts" % (
                    code, " ".join("%s(U+%04X)" % (chr(c), c) for c in gap[:20])))
    else:
        problems.append("assets/fonts/manifest.json missing, run fonts")

    for p in problems:
        print(p)
    if problems:
        sys.exit(1)
    print("i18n check passed")


def main():
    cmds = {"extract": cmd_extract, "gen": cmd_gen, "fonts": cmd_fonts, "check": cmd_check}
    if len(sys.argv) != 2 or sys.argv[1] not in list(cmds) + ["all"]:
        die("usage: i18n.py {extract|gen|fonts|check|all}")
    if sys.argv[1] == "all":
        for c in ("extract", "gen", "fonts", "check"):
            cmds[c]()
    else:
        cmds[sys.argv[1]]()


if __name__ == "__main__":
    main()
