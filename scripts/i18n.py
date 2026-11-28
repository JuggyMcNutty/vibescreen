#!/usr/bin/env python3
"""Translation catalogs and the fonts that draw them.

    python3 -I scripts/i18n.py extract   tr("...") literals in src/ -> i18n/keys.txt
    python3 -I scripts/i18n.py pseudo    i18n/keys.txt -> i18n/xx.json, see below
    python3 -I scripts/i18n.py gen       i18n/*.json -> src/i18n_catalog.cpp
    python3 -I scripts/i18n.py fonts     assets/fonts/guppy_*.c, needs npx and network
    python3 -I scripts/i18n.py check     what CI runs, no network
    python3 -I scripts/i18n.py all       extract, pseudo, gen, fonts, check

xx is a pseudo-locale: every string accented, padded by about 40% and
bracketed. Pick it in the simulator to find labels that clip or wrap badly
before a real translation does it on someone's printer.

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

# Noto Sans CJK, the region subsets, pinned by tag and hash so a moved or
# altered file fails here rather than quietly producing different glyphs. SC
# covers Simplified Chinese and the kana Japanese needs; its kanji are Chinese
# forms, which is an acceptable compromise for a draft and the thing a
# Japanese reviewer may want to change. Hangul is only in KR.
NOTO_BASE = "https://raw.githubusercontent.com/notofonts/noto-cjk/Sans2.004/Sans/SubsetOTF/"
CJK_FONTS = [
    ("cjk", NOTO_BASE + "SC/NotoSansSC-Regular.otf",
     "faa6c9df652116dde789d351359f3d7e5d2285a2b2a1f04a2d7244df706d5ea9"),
    ("kr", NOTO_BASE + "KR/NotoSansKR-Regular.otf",
     "69975a0ac8472717870aefeab0a4d52739308d90856b9955313b2ad5e0148d68"),
]

# The sizes the tree uses. 8 only labels the bed mesh axes with numbers, so it
# has no CJK fallback. 40 and the others LVGL ships are not used by any of our
# text.
SIZES = [8, 10, 12, 14, 16, 20]
CJK_SIZES = [10, 12, 14, 16, 20]

# What every guppy_font_N covers before anything a catalog asks for: what
# LVGL's own Montserrat build has, ASCII, the degree sign and the bullet. The
# rest comes from the catalogs, character by character, so the fonts carry
# only what is drawn. Line metrics are pinned separately, see
# pin_line_metrics.
BASE_RANGES = "0x20-0x7E,0xB0,0x2022"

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
    # Layout, not glyphs.
    return cps - {0x09, 0x0A}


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


def fetch(cache, url, sha256):
    path = os.path.join(cache, os.path.basename(url))
    if not os.path.exists(path):
        print("fetching", url)
        with urllib.request.urlopen(url, timeout=300) as r, open(path + ".part", "wb") as f:
            f.write(r.read())
        os.replace(path + ".part", path)
    digest = hashlib.sha256(open(path, "rb").read()).hexdigest()
    if digest != sha256:
        die("%s sha256 %s, expected %s" % (os.path.basename(path), digest, sha256))
    return path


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


def pin_line_metrics(path, size):
    """Give a generated font the line metrics of LVGL's own font at that size.

    LVGL lays text out by a font's line_height and base_line, and lv_font_conv
    takes those from the tallest glyph included. An accented capital or a
    Cyrillic descender therefore made every line taller in every language,
    English included, and a panel that fits in English lost its last line in
    German. Pinned to the ASCII metrics, layout is the same in every language;
    a glyph that reaches above the line draws into the label's extended draw
    area, which LVGL sizes at a quarter of the line height for that reason.
    """
    ref = open(os.path.join(ROOT, "lvgl", "src", "font", "lv_font_montserrat_%d.c" % size),
               encoding="utf-8").read()
    text = open(path, encoding="utf-8").read()
    for field in ("line_height", "base_line"):
        want = re.search(r"\.%s = (-?\d+)," % field, ref).group(1)
        text, n = re.subn(r"(\.%s = )-?\d+," % field, r"\g<1>%s," % want, text)
        if n != 1:
            die("could not pin %s in %s" % (field, path))
    with open(path, "w", encoding="utf-8") as f:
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

    # Each fallback takes what the fonts before it in the chain lack and it
    # has, so Latin text in a Chinese UI stays in Montserrat, and a code point
    # is drawn from exactly one font.
    want = catalog_codepoints(cats, CJK) - latin
    fallbacks = []
    for name, url, sha in CJK_FONTS:
        path = fetch(cache, url, sha)
        take = {c for c in want if c in ttf_cmap(path)}
        want -= take
        if take:
            fallbacks.append((name, url, sha, path, take))
    if want:
        die("no CJK font can draw %s" % ", ".join("U+%04X" % c for c in sorted(want)))

    for old in os.listdir(FONT_DIR):
        if old.startswith("guppy_") and old.endswith(".c"):
            os.remove(os.path.join(FONT_DIR, old))

    # The chain is compiled in with --lv-fallback, since the fonts are const:
    # guppy_font_N -> guppy_cjk_N -> guppy_kr_N, for each size that has them.
    for size in SIZES:
        chain = ["guppy_font_%d" % size]
        if size in CJK_SIZES:
            chain += ["guppy_%s_%d" % (f[0], size) for f in fallbacks]
        out = os.path.join(FONT_DIR, chain[0] + ".c")
        args = ["--size", str(size), "--font", MONTSERRAT, "-r", ranges_arg(latin),
                "--font", FONTAWESOME, "-r", SYMBOLS]
        lv_font_conv(args + (["--lv-fallback", chain[1]] if len(chain) > 1 else []), out)
        pin_line_metrics(out, size)
        print("wrote", os.path.relpath(out, ROOT))
        for i, (name, _, _, path, take) in enumerate(fallbacks if size in CJK_SIZES else []):
            out = os.path.join(FONT_DIR, chain[i + 1] + ".c")
            nxt = chain[i + 2] if i + 2 < len(chain) else None
            lv_font_conv(["--size", str(size), "--font", path, "-r", ranges_arg(take)]
                         + (["--lv-fallback", nxt] if nxt else []), out)
            print("wrote", os.path.relpath(out, ROOT))

    manifest = {
        "lv_font_conv": LV_FONT_CONV,
        "latin": ranges_arg(latin),
        "fallbacks": [{"name": n, "url": u, "sha256": h, "ranges": ranges_arg(t)}
                      for n, u, h, _, t in fallbacks],
    }
    write_if_changed(MANIFEST, json.dumps(manifest, indent=2, ensure_ascii=False) + "\n")


PSEUDO_ACCENTS = str.maketrans("aeiouAEIOUcnyCNY", "àéîõüÀÉÎÕÜçñýÇÑÝ")


def pseudo(en):
    """Accented and about 40% longer, bracketed so a clipped end shows."""
    out = []
    for part in re.split(r"(\{[^{}]*\}|\n)", en):
        if not part.strip() or re.fullmatch(r"\{[^{}]*\}|\n", part):
            out.append(part)
            continue
        out.append(part.translate(PSEUDO_ACCENTS) + "~" * max(1, round(len(part.strip()) * 0.4)))
    return "[" + "".join(out) + "]"


def cmd_pseudo():
    # xx is for finding overflow, not for anyone to read. It is generated, so
    # it always covers every key, which is what makes it useful for that.
    cat = {"_meta": {"name": "Pseudo (xx)", "reviewed": True}}
    for k in read_keys():
        cat[k] = pseudo(k)
    body = json.dumps(cat, ensure_ascii=False, indent=1) + "\n"
    write_if_changed(os.path.join(CATALOGS, "xx.json"), body)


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
        for fb in manifest["fallbacks"]:
            if fb["ranges"]:
                covered |= parse_ranges(fb["ranges"])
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
    cmds = {"extract": cmd_extract, "pseudo": cmd_pseudo, "gen": cmd_gen,
            "fonts": cmd_fonts, "check": cmd_check}
    if len(sys.argv) != 2 or sys.argv[1] not in list(cmds) + ["all"]:
        die("usage: i18n.py {extract|pseudo|gen|fonts|check|all}")
    if sys.argv[1] == "all":
        for c in ("extract", "pseudo", "gen", "fonts", "check"):
            cmds[c]()
    else:
        cmds[sys.argv[1]]()


if __name__ == "__main__":
    main()
