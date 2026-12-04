#!/usr/bin/env python3
"""Mechanical checks of the CLAUDE.md rules against the current changes. Usage: python3 docs/tools/rules.py [--base <ref>]

FAIL lines are violations and make it exit non-zero. REVIEW lines are for a person or the rules-eval agent to judge.
Secret values are never printed.
"""
import glob
import os
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
fails, reviews = [], []


def git(*args):
    return subprocess.check_output(["git", "-C", ROOT, *args]).decode(errors="replace")


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace") as f:
        return f.read()


ref = sys.argv[2] if sys.argv[1:2] == ["--base"] else "origin/main"
base = git("merge-base", ref, "HEAD").strip()

# Added lines as (file, line number, text): committed and uncommitted changes, plus untracked files.
added, path, n = [], None, 0
for line in git("diff", "-U0", "--no-color", "--no-ext-diff", base).splitlines():
    if line.startswith("+++ "):
        path = line[6:] if line.startswith("+++ b/") else None
    elif line.startswith("@@"):
        n = int(re.search(r"\+(\d+)", line).group(1))
    elif line.startswith("+") and path:
        added.append((path, n, line[1:]))
        n += 1
untracked = git("ls-files", "--others", "--exclude-standard").splitlines()
for p in untracked:
    if p != "include/secrets.h" and os.path.isfile(os.path.join(ROOT, p)):
        added += [(p, i, t) for i, t in enumerate(read(p).splitlines(), 1)]
changed = set(git("diff", "--name-only", base).splitlines()) | set(untracked)

# ---- Secrets ---------------------------------------------------------------------------------------
if git("ls-files", "include/secrets.h").strip() or "include/secrets.h" in git("diff", "--name-only", base, "HEAD"):
    fails.append("include/secrets.h is tracked or staged")
secrets = []
if os.path.exists(os.path.join(ROOT, "include/secrets.h")):
    secrets = [v for v in re.findall(r'"([^"\n]{5,})"', read("include/secrets.h")) if not v.endswith(".h")]
SECRET_RE = re.compile(r'(?i)(pass(word|wd)?|psk|api_?token|api_?key)\w*["\']?\s*[:=]\s*["\'][A-Za-z0-9+/_\-]{12,}["\']')
for p, i, t in added:
    if any(s in t for s in secrets):
        fails.append(f"{p}:{i}: contains a value from include/secrets.h")
    elif SECRET_RE.search(t) and not p.startswith("tests/"):
        reviews.append(f"{p}:{i}: looks like a hard-coded credential")

# ---- Threading -------------------------------------------------------------------------------------
sources = [f for pat in ("src/**/*.cpp", "src/**/*.h") for f in glob.glob(pat, root_dir=ROOT, recursive=True)]
for f in sources:
    code = re.sub(r"//[^\n]*", "", read(f))
    for m in re.finditer(r"\bxTaskCreate(PinnedToCore)?\s*\(([^;]*)\)\s*;", code):
        args = [a.strip() for a in m.group(2).split(",")]
        priority = args[-3] if m.group(1) else args[-2]
        if priority != "1":
            fails.append(f"{f}: background task priority is `{priority}`, must be 1")
    if f.startswith(("src/data/", "src/api/")):
        for i, line in enumerate(read(f).splitlines(), 1):
            if re.search(r"\blv_\w+\s*\(", line.split("//")[0]):
                fails.append(f"{f}:{i}: LVGL call outside the UI (only the main loop and setup mode may call LVGL)")

# ---- Added lines -----------------------------------------------------------------------------------
for p, i, t in added:
    code = t.split("//")[0]
    if p.startswith("src/ui/") and "/fonts/" not in p:
        if not p.startswith("src/ui/faces/") and re.search(r"opt\.face\s*[!=]=|switch\s*\(\s*opt\.face", code):
            fails.append(f"{p}:{i}: shared code branches on opt.face; use a FaceDef hook or flag")
        if p != "src/ui/theme.cpp" and re.search(r"\b0x[0-9A-Fa-f]{6}\b", code):
            reviews.append(f"{p}:{i}: new hex colour; check it has a night counterpart via nightC/mixDN")
        if re.search(r"\blv_timer_create\b|\blv_anim_start\b", code):
            reviews.append(f"{p}:{i}: new timer or animation; check rebuild() stops it if needed")
    if p == "platformio.ini" and re.search(r"platform\s*=|@\d|extra_scripts|fix_tft", code):
        reviews.append(f"{p}:{i}: pinned version or build script changed; check the display still initializes")
if "fix_tft.py" in changed:
    reviews.append("fix_tft.py changed; check the display still initializes")
if "platformio.ini" in changed and re.search(r"^-.*(platform\s*=|@\d|fix_tft)", git("diff", "-U0", base, "--", "platformio.ini"), re.M):
    reviews.append("platformio.ini: a pinned version or build script line was removed or changed")

for kind, items in (("FAIL", fails), ("REVIEW", reviews)):
    for item in items:
        print(f"{kind}: {item}")
print(f"rules.py: {len(fails)} failures, {len(reviews)} to review")
sys.exit(1 if fails else 0)
