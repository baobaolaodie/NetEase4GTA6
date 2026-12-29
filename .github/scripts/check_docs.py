#!/usr/bin/env python3
"""Offline checks for this repository's Markdown documentation (no network access).

Checks:
  1. Local Markdown links and heading anchors resolve.
  2. README.md (Chinese) and README-en.md (English) share the same structure.
  3. Bilingual document pairs share line counts, language switchers, and language purity.
  4. README managed-region markers are paired and match across languages.
"""
import re
import sys
from pathlib import Path
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parents[2]
SKIP_DIRS = {".git", "build", "dist", "out", "third_party", "node_modules", "__pycache__"}
errors = []


def rel(path: Path) -> str:
    return path.relative_to(ROOT).as_posix()


def markdown_files():
    files = []
    for path in sorted(ROOT.rglob("*.md")):
        if any(part in SKIP_DIRS for part in path.relative_to(ROOT).parts):
            continue
        files.append(path)
    return files


def strip_fences(text):
    fence_char = None
    fence_len = 0
    for no, line in enumerate(text.splitlines(), 1):
        stripped = line.lstrip()
        if fence_char is None:
            m = re.match(r"(`{3,}|~{3,})", stripped)
            if m:
                fence_char = m.group(1)[0]
                fence_len = len(m.group(1))
                yield no, line, True
            else:
                yield no, line, False
        else:
            if re.match(re.escape(fence_char) + r"{%d,}\s*$" % fence_len, stripped):
                fence_char = None
                fence_len = 0
            yield no, line, True


def strip_inline_code(line):
    return re.sub(r"`[^`]*`", "", line)


def slugify(text):
    text = re.sub(r"!?\[([^\]]*)\]\([^)]*\)", r"\1", text)
    text = text.replace("`", "")
    text = re.sub(r"[*_~]", "", text)
    text = text.strip().lower()
    text = re.sub(r"[^\w\s-]", "", text, flags=re.UNICODE)
    return re.sub(r"\s+", "-", text.strip())


def heading_anchors(text):
    anchors = set()
    seen = {}
    for _, line, in_fence in strip_fences(text):
        if in_fence:
            continue
        m = re.match(r"^(#{1,6})\s+(.*?)\s*#*\s*$", line)
        if not m:
            continue
        base = slugify(m.group(2))
        if base in seen:
            seen[base] += 1
            anchors.add(f"{base}-{seen[base]}")
        else:
            seen[base] = 0
            anchors.add(base)
    return anchors


LINK_TARGET = re.compile(r"!?\[[^\]]*\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)")
SCHEME = re.compile(r"^[A-Za-z][A-Za-z0-9+.-]*:")


def check_links(files):
    root = ROOT.resolve()
    anchor_cache = {}
    count = 0
    for path in files:
        text = path.read_text(encoding="utf-8")
        for no, line, in_fence in strip_fences(text):
            if in_fence:
                continue
            clean = strip_inline_code(line)
            for m in LINK_TARGET.finditer(clean):
                raw = m.group(1).strip()
                if raw.startswith("<") and raw.endswith(">"):
                    raw = raw[1:-1].strip()
                if SCHEME.match(raw):
                    continue
                count += 1
                target, _, fragment = raw.partition("#")
                target = unquote(target)
                if not target:
                    dest = path
                else:
                    dest = (path.parent / target).resolve()
                    try:
                        dest.relative_to(root)
                    except ValueError:
                        errors.append(f"{rel(path)}:{no}: link escapes repository: {raw}")
                        continue
                if not dest.exists():
                    errors.append(f"{rel(path)}:{no}: missing link target: {raw}")
                    continue
                if fragment and dest.is_file() and dest.suffix.lower() == ".md":
                    if dest not in anchor_cache:
                        anchor_cache[dest] = heading_anchors(dest.read_text(encoding="utf-8"))
                    if unquote(fragment).lower() not in anchor_cache[dest]:
                        errors.append(f"{rel(path)}:{no}: missing heading anchor: {raw}")
    return count


def parse_code_blocks(text):
    blocks = []
    fence_char = None
    fence_len = 0
    info = ""
    buf = []
    for line in text.splitlines():
        stripped = line.lstrip()
        if fence_char is None:
            m = re.match(r"(`{3,}|~{3,})\s*([^\s`]*)", stripped)
            if m:
                fence_char = m.group(1)[0]
                fence_len = len(m.group(1))
                info = m.group(2).lower()
                buf = []
            continue
        if re.match(re.escape(fence_char) + r"{%d,}\s*$" % fence_len, stripped):
            blocks.append((info, buf))
            fence_char = None
            fence_len = 0
            continue
        buf.append(line)
    return blocks


def normalize_mermaid(lines):
    out = []
    for line in lines:
        s = line.strip()
        if not s or s.startswith("%%"):
            continue
        s = re.sub(r"\|[^|]*\|", "||", s)
        s = re.sub(r"\[[^\]]*\]", "[]", s)
        s = re.sub(r"\([^)]*\)", "()", s)
        s = re.sub(r"\{[^}]*\}", "{}", s)
        out.append(re.sub(r"\s+", " ", s))
    return out


def signature(text):
    headings = []
    lists = [0]
    tables = []
    images = []
    links = []
    html = []
    table = []
    for _, line, in_fence in strip_fences(text):
        if in_fence:
            continue
        m = re.match(r"^(#{1,6})\s+(.*?)\s*#*\s*$", line)
        if m:
            if table:
                tables.append(table)
                table = []
            headings.append(len(m.group(1)))
            lists.append(0)
            continue
        if re.match(r"^\s*\|.*\|\s*$", line):
            table.append(line)
            continue
        if table:
            tables.append(table)
            table = []
        if re.match(r"^\s*(?:[-*+]|\d+\.)\s+", line):
            lists[-1] += 1
        clean = strip_inline_code(line)
        for im in re.finditer(r"!\[[^\]]*\]\(([^)\s]+)", clean):
            images.append(im.group(1))
        for lm in re.finditer(r"(?<!!)\[[^\]]*\]\(([^)\s]+)", clean):
            links.append(lm.group(1))
        for tag in re.findall(r"</?([A-Za-z][A-Za-z0-9]*)", clean):
            html.append(tag.lower())
    if table:
        tables.append(table)
    table_shapes = []
    for block in tables:
        cols = tuple(len(row.strip().strip("|").split("|")) for row in block)
        table_shapes.append((len(block), cols))
    blocks = parse_code_blocks(text)
    code = [info for info, _ in blocks]
    mermaid = [normalize_mermaid(buf) for info, buf in blocks if info.startswith("mermaid")]
    norm_links = []
    for target in links:
        if target.startswith("#"):
            continue
        if SCHEME.match(target):
            norm_links.append(target)
            continue
        path_part, _, fragment = target.partition("#")
        if path_part.lstrip("./") in ("README.md", "README-en.md"):
            continue
        norm_links.append(path_part if fragment else target)
    return {
        "headings": headings,
        "lists": lists,
        "tables": table_shapes,
        "code": code,
        "mermaid": mermaid,
        "images": sorted(images),
        "links": sorted(norm_links),
        "html": html,
    }


def check_readme_parity():
    zh = ROOT / "README.md"
    en = ROOT / "README-en.md"
    if not zh.exists():
        errors.append("README.md is missing")
        return
    if not en.exists():
        print("SKIP: README-en.md does not exist yet; README structural parity check skipped.")
        return
    a = signature(zh.read_text(encoding="utf-8"))
    b = signature(en.read_text(encoding="utf-8"))
    for key in a:
        if a[key] != b[key]:
            errors.append(f"README parity mismatch in '{key}': README.md={a[key]!r} README-en.md={b[key]!r}")
    if all(a[key] == b[key] for key in a):
        print("PASS: README.md and README-en.md structural parity")


BILINGUAL_PAIRS = [
    ("README.md", "README-en.md"),
    ("CONTRIBUTING.md", "CONTRIBUTING-en.md"),
    ("SECURITY.md", "SECURITY-en.md"),
    ("CODE_OF_CONDUCT.md", "CODE_OF_CONDUCT-en.md"),
]
SWITCHER = re.compile(r"^[A-Za-z\u4e00-\u9fff]+ · \[[^\]]+\]\([^)]+\)$")
ALLOWED_EN_CJK = re.compile(r"中文|简体中文|网易云音乐|網易雲音樂")
LONG_EN = re.compile(r"(?:[A-Za-z][A-Za-z0-9'’_-]*[ ,;:.!?]+){12,}[A-Za-z][A-Za-z0-9'’_-]*")
MANAGED = re.compile(r"<!--\s*readme-skill:(begin|end)\s+([a-z0-9]+(?:-[a-z0-9]+)*)\s*-->")


def check_bilingual_pairs():
    before = len(errors)
    for zh_name, en_name in BILINGUAL_PAIRS:
        zh = ROOT / zh_name
        en = ROOT / en_name
        if not zh.exists() or not en.exists():
            errors.append(f"bilingual pair is incomplete: {zh_name} / {en_name}")
            continue
        ztext = zh.read_text(encoding="utf-8")
        etext = en.read_text(encoding="utf-8")
        zlines = len(ztext.splitlines())
        elines = len(etext.splitlines())
        if abs(zlines - elines) > 10:
            errors.append(f"bilingual line-count mismatch: {zh_name}={zlines}, {en_name}={elines} (max 10)")
        for path, text, other in ((zh, ztext, en_name), (en, etext, zh_name)):
            head = text.splitlines()[:8]
            if not any(SWITCHER.match(line.strip()) and other in line for line in head):
                errors.append(f"{rel(path)}: missing language switcher line with current language and link to {other}")
        for no, line in enumerate(etext.splitlines(), 1):
            if re.search(r"[\u3400-\u9fff]", ALLOWED_EN_CJK.sub("", line)):
                errors.append(f"{en_name}:{no}: unexpected Chinese text in English file")
        for no, line in enumerate(ztext.splitlines(), 1):
            cleaned = re.sub(r"`[^`]*`", " ", line)
            cleaned = re.sub(r"\]\([^)]*\)", "]", cleaned)
            cleaned = re.sub(r"https?://\S+", " ", cleaned)
            if LONG_EN.search(cleaned):
                errors.append(f"{zh_name}:{no}: long English sentence in Chinese file")
    if len(errors) == before:
        print("PASS: bilingual document pairs and language switchers checked")


def check_readme_markers():
    before = len(errors)
    ids = {}
    for name in ("README.md", "README-en.md"):
        path = ROOT / name
        if not path.exists():
            continue
        seen = []
        active = None
        valid = True
        for no, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            m = MANAGED.search(line)
            if not m:
                continue
            kind, mid = m.groups()
            if kind == "begin":
                if active is not None:
                    errors.append(f"{name}:{no}: nested managed region {mid}")
                    valid = False
                if mid in seen:
                    errors.append(f"{name}:{no}: duplicate managed region {mid}")
                    valid = False
                active = mid
            else:
                if active != mid:
                    errors.append(f"{name}:{no}: unmatched managed end {mid}")
                    valid = False
                active = None
                seen.append(mid)
        if active is not None:
            errors.append(f"{name}: unclosed managed region {active}")
            valid = False
        ids[name] = seen if valid else None
    if "README.md" in ids and ids["README.md"] is not None:
        if not ids["README.md"]:
            errors.append("README.md: no managed-region markers found")
        elif ids.get("README-en.md") is not None and set(ids["README.md"]) != set(ids["README-en.md"]):
            errors.append("README managed-region IDs differ: README.md=" + repr(sorted(set(ids["README.md"]))) + " README-en.md=" + repr(sorted(set(ids["README-en.md"]))))
    if len(errors) == before:
        print("PASS: README managed-region markers checked")


def main():
    files = markdown_files()
    count = check_links(files)
    check_readme_parity()
    check_bilingual_pairs()
    check_readme_markers()
    if errors:
        for e in errors:
            print("ERROR: " + e)
        print(f"FAIL: {len(errors)} documentation problem(s)")
        return 1
    print(f"PASS: {count} local links checked in {len(files)} Markdown files")
    return 0


if __name__ == "__main__":
    sys.exit(main())
