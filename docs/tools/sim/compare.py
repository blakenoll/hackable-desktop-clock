#!/usr/bin/env python3
"""Render the base branch and the working tree on this computer and report only what differs.

Usage: python3 docs/tools/sim/compare.py [--base <ref>]   (default origin/main, compared from the merge base)

Writes .pio/eval/report.txt and, if any pixels changed, .pio/eval/sheet.png (before | after pairs).
Updates docs/faces/ and the Home Assistant icon only where the two renders differ, so rendering differences between
computers don't dirty the committed images. Exits non-zero if a night render has more pixels with green or blue above red than the base's.
"""
import glob
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
EVAL = os.path.join(ROOT, ".pio", "eval")
OUTPUTS = ("docs/faces", "custom_components/deskclock/brand")
MAX_PAIRS = 24


def git(*args):
    return subprocess.check_output(["git", "-C", ROOT, *args])


def read(path):
    with open(path, "rb") as f:
        return f.read()


def render(tree, tmp, lvgl):
    """Run the tree's render.sh; return the directory holding its .ppm files."""
    shutil.rmtree(os.path.join(tmp, "clock-sim", "out"), ignore_errors=True)
    for obj in glob.glob(os.path.join(tmp, "clock-sim", "*.o")):
        os.remove(obj)
    r = subprocess.run(["sh", os.path.join(tree, "docs/tools/sim/render.sh")], capture_output=True, text=True,
                       env={**os.environ, "TMPDIR": tmp, "LVGL_DIR": lvgl})
    if r.returncode:
        raise RuntimeError((r.stdout + r.stderr)[-4000:])
    return os.path.join(tmp, "clock-sim", "out")


def export(ref, dest, paths):
    os.makedirs(dest, exist_ok=True)
    tar = subprocess.Popen(["git", "-C", ROOT, "archive", ref, "--", *paths], stdout=subprocess.PIPE)
    subprocess.run(["tar", "-x", "-C", dest], stdin=tar.stdout, check=True)
    if tar.wait():
        raise RuntimeError("git archive failed")


def snapshot(dest):
    """Copy the working tree's sources, so rendering never writes into it."""
    for d in ("src", "include", "docs/tools"):
        shutil.copytree(os.path.join(ROOT, d), os.path.join(dest, d))
    for d in OUTPUTS:
        os.makedirs(os.path.join(dest, d), exist_ok=True)


def warm_violations(path):
    pixels = read(path).split(b"\n", 3)[3]
    # Tolerance of 8 covers RGB565 rounding of the grey "Dim white" night colour.
    return sum(1 for r, g, b in zip(pixels[0::3], pixels[1::3], pixels[2::3]) if g > r + 8 or b > r + 8)


def main():
    ref = sys.argv[2] if sys.argv[1:2] == ["--base"] else "origin/main"
    base = git("merge-base", ref, "HEAD").decode().strip()
    lvgl = os.environ.get("LVGL_DIR") or os.path.join(ROOT, ".pio/libdeps/lolin_c3_mini/lvgl")
    shutil.rmtree(EVAL, ignore_errors=True)
    os.makedirs(EVAL)

    with tempfile.TemporaryDirectory(prefix="clock-eval-") as work:
        head_tree, base_tree = os.path.join(work, "head"), os.path.join(work, "base")
        tmp_head, tmp_base = os.path.join(work, "th"), os.path.join(work, "tb")
        os.makedirs(tmp_head)
        snapshot(head_tree)
        head = render(head_tree, tmp_head, lvgl)

        export(base, base_tree, ["src", "include", "docs/tools"])
        for d in OUTPUTS:
            os.makedirs(os.path.join(base_tree, d), exist_ok=True)
        # Same harness on both sides, so new shots and checks have a "before". If the new harness doesn't build
        # against the old UI code, fall back to the base's own.
        own = os.path.join(work, "own-sim")
        shutil.copytree(os.path.join(base_tree, "docs/tools/sim"), own)
        shutil.copytree(os.path.join(head_tree, "docs/tools/sim"), os.path.join(base_tree, "docs/tools/sim"),
                        dirs_exist_ok=True)
        shutil.copytree(tmp_head, tmp_base)  # reuse the compiled LVGL
        try:
            old = render(base_tree, tmp_base, lvgl)
        except RuntimeError:
            shutil.copytree(own, os.path.join(base_tree, "docs/tools/sim"), dirs_exist_ok=True)
            old = render(base_tree, tmp_base, lvgl)

        names = sorted(os.path.basename(p)[:-4] for p in glob.glob(os.path.join(head, "*.ppm")))
        changed = [n for n in names if not os.path.exists(os.path.join(old, n + ".ppm"))
                   or read(os.path.join(head, n + ".ppm")) != read(os.path.join(old, n + ".ppm"))]
        removed = sorted({os.path.basename(p)[:-4] for p in glob.glob(os.path.join(old, "*.ppm"))} - set(names))

        updated = []
        for d in OUTPUTS:
            for new in glob.glob(os.path.join(head_tree, d, "**", "*.png"), recursive=True):
                rel = os.path.relpath(new, head_tree)
                before, dest = os.path.join(base_tree, rel), os.path.join(ROOT, rel)
                if not os.path.exists(dest) or not os.path.exists(before) or read(new) != read(before):
                    if not os.path.exists(dest) or read(new) != read(dest):
                        os.makedirs(os.path.dirname(dest), exist_ok=True)
                        shutil.copyfile(new, dest)
                        updated.append(rel)

        def layout(out):
            path = os.path.join(out, "layout.txt")
            return set(read(path).decode(errors="replace").splitlines()) if os.path.exists(path) else None

        new_layout, old_layout = layout(head), layout(old)
        # Only more than the base has: anti-aliasing leaves a few such pixels on some faces.
        night = []
        for n in names:
            if n.startswith("night") or n == "notify-night":
                before = os.path.join(old, n + ".ppm")
                count = warm_violations(os.path.join(head, n + ".ppm"))
                if count > (warm_violations(before) if os.path.exists(before) else 0):
                    night.append((n, count))

        # Contact sheet: the per-theme variants repeat the others, so they go last.
        ordered = sorted(changed, key=lambda n: (n.startswith(("theme", "nightc")), n))
        shown = ordered[:MAX_PAIRS]
        if shown:
            cells = []
            for n in shown:
                src = os.path.join(old, n + ".ppm")
                if os.path.exists(src):
                    shutil.copyfile(src, os.path.join(head, "before-" + n + ".ppm"))
                else:  # new shot: black placeholder
                    with open(os.path.join(head, "before-" + n + ".ppm"), "wb") as f:
                        f.write(b"P6\n240 240\n255\n" + bytes(240 * 240 * 3))
                cells += ["before-" + n, n]
            subprocess.run([sys.executable, os.path.join(ROOT, "docs/tools/sim/montage.py"),
                            os.path.join(EVAL, "sheet.png"), "4", *cells], cwd=head, check=True)

    report = []
    if not changed and not removed:
        report.append("NO VISUAL CHANGE: every shot is pixel-identical to the base.")
    else:
        report.append(f"CHANGED: {len(changed)} of {len(names)} shots differ from the base.")
        report.append("sheet.png: two before|after pairs per row, left to right then down, in this order:")
        report += [f"  {i + 1}. {n}" for i, n in enumerate(shown)]
        if ordered[MAX_PAIRS:]:
            report.append("Changed but not on the sheet: " + ", ".join(ordered[MAX_PAIRS:]))
        if removed:
            report.append("Removed shots: " + ", ".join(removed))
    if updated:
        report.append("Committed images updated (commit these): " + ", ".join(sorted(updated)))
    if new_layout is None or old_layout is None:
        report.append("Layout check: not available on both sides.")
    else:
        added = sorted(new_layout - old_layout)
        report.append(f"New text overlap / clipping warnings (approximate boxes): {len(added)}")
        report += ["  " + line for line in added[:60]]
    report.append("Night colour check: " + ("FAIL" if night else "OK"))
    report += [f"  {n}: {c} pixels with green or blue above red" for n, c in night]
    text = "\n".join(report) + "\n"
    with open(os.path.join(EVAL, "report.txt"), "w") as f:
        f.write(text)
    print(text, end="")
    sys.exit(1 if night else 0)


if __name__ == "__main__":
    main()
