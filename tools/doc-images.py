#!/usr/bin/env python3
"""Prepare the GUI-guide screenshots from the four capture sets in httrack-works.

Maps each set's capture order onto shared names (the sets number their option
tabs differently), downscales, and writes html/img/guide-<platform>-<name>.<fmt>.
"""

import os
import sys

from PIL import Image

# Shared name -> capture stem, per set. A None means that screen does not exist
# on that platform.
SCREENS = {
    # wizard walkthrough
    "start": ("01_startup", "00_startup", "01_startup", "guide-qt-start"),
    "project-name": (
        "02_project_name",
        "01_project_name",
        "02_project_name",
        "guide-qt-project-name",
    ),
    "project-setup": (
        "03_project_setup",
        "02_project_setup",
        "03_project_setup",
        "guide-qt-project-setup",
    ),
    "ready": ("15_ready_to_start", "15_ready_to_start", None, "guide-qt-ready"),
    "progress": (
        "16_mirror_progress",
        "16_mirror_progress",
        "17_mirror_progress",
        "guide-qt-progress",
    ),
    "finished": (
        "17_mirror_finished",
        "17_mirror_finished",
        "18_mirror_finished",
        "guide-qt-finished",
    ),
    # platform-specific extras
    "language": ("00_language_preference", None, None, None),
    "add-url": ("03b_insert_url", "03_add_url", None, "guide-qt-add-url"),
    "permission": (None, None, "00a_first_run_permission", None),
    "legacy-import": (None, None, "00_legacy_import_dialog", None),
    "options-menu": (None, None, "04_options_menu", None),
    # the eleven option tabs
    "opt-scan-rules": (
        "05_options_scan_rules",
        "11_options_scan_rules",
        "05_options_scan_rules",
        "guide-qt-opt-scan-rules",
    ),
    "opt-limits": (
        "06_options_limits",
        "08_options_limits",
        "06_options_limits",
        "guide-qt-opt-limits",
    ),
    "opt-flow-control": (
        "07_options_flow_control",
        "07_options_flow_control",
        "07_options_flow_control",
        "guide-qt-opt-flow-control",
    ),
    "opt-links": (
        "08_options_links",
        "04_options_links",
        "08_options_links",
        "guide-qt-opt-links",
    ),
    "opt-build": (
        "09_options_build",
        "05_options_build",
        "09_options_build",
        "guide-qt-opt-build",
    ),
    "opt-browser-id": (
        "12_options_browser_id",
        "10_options_browser_id",
        "10_options_browser_id",
        "guide-qt-opt-browser-id",
    ),
    "opt-accept-headers": (
        "12b_options_accept_headers",
        None,
        "11_options_accept_headers",
        "guide-qt-opt-accept-headers",
    ),
    "opt-spider": (
        "10_options_spider",
        "12_options_spider",
        "12_options_spider",
        "guide-qt-opt-spider",
    ),
    "opt-proxy": (
        "04_options_proxy",
        "14_options_proxy",
        "13_options_proxy_address",
        "guide-qt-opt-proxy",
    ),
    "opt-log-index-cache": (
        "13_options_log_index_cache",
        "13_options_log_index_cache",
        "14_options_log_index_cache",
        "guide-qt-opt-log-index-cache",
    ),
    "opt-mime-types": (
        "11_options_mime_types",
        "09_options_mime_types",
        "15_options_type_mime_associations",
        "guide-qt-opt-mime-types",
    ),
    "opt-experts-only": (
        "14_options_experts_only",
        "06_options_experts_only",
        "16_options_experts_only",
        "guide-qt-opt-experts-only",
    ),
}

# (output dir, capture set, max width) — the Windows and HTTraQt shots are
# already small enough to pass through untouched.
PLATFORMS = (
    ("win", "windows-screenshots/shots", 1040),
    ("web", "webhttrack-screenshots/shots", 1024),
    ("droid", "android-screenshots/shots", 600),
    ("qt", "httraqt/screenshots", 1040),
)


def convert(src, dst, max_width, fmt):
    im = Image.open(src)
    if im.width > max_width:
        height = round(im.height * max_width / im.width)
        im = im.resize((max_width, height), Image.LANCZOS)
    if fmt == "webp":
        im.convert("RGB").save(dst, "WEBP", quality=88, method=6)
    else:
        # Median cut keeps the flat backgrounds that max coverage greys out.
        im.convert("RGB").quantize(colors=256, dither=Image.Dither.NONE).save(
            dst, "PNG", optimize=True
        )
    return im.size, os.path.getsize(dst)


def main():
    fmt = sys.argv[1] if len(sys.argv) > 1 else "webp"
    works = os.path.expanduser("~/git/httrack-works")
    out_root = os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "..", "html", "img"
    )

    total = 0
    for index, (platform, capture_set, max_width) in enumerate(PLATFORMS):
        os.makedirs(out_root, exist_ok=True)
        for name, stems in SCREENS.items():
            stem = stems[index]
            if stem is None:
                continue
            src = os.path.join(works, capture_set, stem + ".png")
            if not os.path.exists(src):
                sys.exit("missing capture: " + src)
            dst = os.path.join(out_root, "guide-%s-%s.%s" % (platform, name, fmt))
            size, written = convert(src, dst, max_width, fmt)
            total += written
            print(
                "%-6s %-22s %4dx%-5d %6dK"
                % (platform, name, size[0], size[1], written // 1024)
            )
    print("TOTAL %d K in %s" % (total // 1024, fmt))


if __name__ == "__main__":
    main()
