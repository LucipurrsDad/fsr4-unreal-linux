#!/usr/bin/env python3
"""Summarise one validation run of the UE 5.6.1 Vulkan secondary-state repair.

usage: analyze_run.py LOG [IMAGE ...]

LOG    Unreal log of the run (with or without -vulkanvalidation).
IMAGE  PNG captures of the same camera sweep (optional; needs Pillow).

Prints JSON: counts of the two VUIDs this repair addresses (07831 invalidated viewport, 07832 invalidated
scissor), how many of those cite vkCmdExecuteCommands, other distinct VUIDs, and per-image mean luminance and
near-black fraction. Compare a stock and a patched executable on the same scene and camera path.
"""

import collections
import json
import re
import sys

TARGETS = tuple(f"VUID-{call}-None-{code}" for call in ("vkCmdDraw", "vkCmdDrawIndexed", "vkCmdDrawIndirect",
                                                        "vkCmdDrawIndexedIndirect") for code in ("07831", "07832"))


def scan_log(path):
    text = open(path, errors="replace").read()
    vuids = collections.Counter(re.findall(r"Validation\((VUID-[A-Za-z0-9_-]+)\)", text))
    lines = text.splitlines()
    # The layer's explanation ("It was invalidated by vkCmdExecuteCommands ...") follows on the next log line
    target_cites = sum(1 for i, line in enumerate(lines) if any(t + ")" in line for t in TARGETS)
                       and "vkCmdExecuteCommands" in " ".join(lines[i:i + 2]))
    return {
        "log": path,
        "validation_enabled": "-vulkanvalidation=" in text,
        "target_vuids": {t: vuids.get(t, 0) for t in TARGETS if vuids.get(t, 0)},
        "target_total": sum(vuids.get(t, 0) for t in TARGETS),
        "target_citing_vkCmdExecuteCommands": target_cites,
        "other_vuids": dict(sorted(((k, v) for k, v in vuids.items() if k not in TARGETS), key=lambda kv: -kv[1])[:25]),
        "device_lost": text.count("VK_ERROR_DEVICE_LOST"),
    }


def scan_image(path):
    from PIL import Image  # optional dependency

    image = Image.open(path).convert("RGB")
    pixels = list(image.get_flattened_data() if hasattr(image, "get_flattened_data") else image.getdata())
    luma = [0.2126 * r + 0.7152 * g + 0.0722 * b for r, g, b in pixels]
    return {"image": path, "mean_luma": round(sum(luma) / len(luma), 2),
            "near_black_fraction": round(sum(1 for v in luma if v < 8) / len(luma), 4)}


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    result = scan_log(sys.argv[1])
    result["images"] = [scan_image(path) for path in sys.argv[2:]]
    print(json.dumps(result, indent=1))
