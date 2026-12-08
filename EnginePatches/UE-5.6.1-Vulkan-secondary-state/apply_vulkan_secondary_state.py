#!/usr/bin/env python3
"""Check, apply, or reverse the VulkanRHI fix for one exact Unreal source revision."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess


VERSION = {
    "MajorVersion": 5,
    "MinorVersion": 6,
    "PatchVersion": 1,
    "Changelist": 44394996,
    "CompatibleChangelist": 43139311,
    "BranchName": "++UE5+Release-5.6",
}
PATCH = Path(__file__).resolve().with_name("UE-5.6.1-Vulkan-secondary-state.patch")
PATCH_SHA256 = "7b161f423613e637cf4fb6cf0d43b032170c4e21923bfb3aec43e70fed7f81bc"
SOURCE_DIR = Path("Engine/Source/Runtime/VulkanRHI/Private")
SOURCE_HASHES = {
    "VulkanContext.cpp": (
        "12665d51c13a4a59cc8b3da40e8f439f3a1da68f6c69ed2e05f6822c4c00d175",
        "e9b25590023a235a5c394258de28b8c4805efc8d52fe37b95149bbbf4da5d8c8",
    ),
    "VulkanPendingState.h": (
        "f6e5bd02e78659587d6f8bac30d570c0a1574602f08a597afc3df88287cc82c3",
        "3004b99f1212182527794d28172baf985f4667fbcbeef0264c3e511490f678c1",
    ),
}


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_sources(root, patched):
    for name, digests in SOURCE_HASHES.items():
        relative = SOURCE_DIR / name
        path = root / relative
        if path.resolve() != path:
            raise ValueError(f"{relative} resolves outside its expected path; use a writable source checkout")
        actual = sha256(path)
        expected = digests[patched]
        if actual != expected:
            state = "patched" if patched else "stock"
            raise ValueError(f"{relative} does not match the {state} revision: expected {expected}, found {actual}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine_root", type=Path, help="Unreal checkout root containing Engine/")
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--check", action="store_true", help="verify pristine sources and patch applicability")
    modes.add_argument("--check-applied", action="store_true", help="verify that the exact patch is already present")
    modes.add_argument("--apply", action="store_true", help="apply the patch to pristine sources")
    modes.add_argument("--reverse", action="store_true", help="reverse the exact applied patch")
    args = parser.parse_args()
    try:
        root = args.engine_root.resolve(strict=True)
        version = json.loads((root / "Engine/Build/Build.version").read_text(encoding="utf-8-sig"))
        if not isinstance(version, dict):
            raise ValueError("unsupported Unreal revision: Engine/Build/Build.version is not an object")
        observed = {key: version.get(key) for key in VERSION}
        if observed != VERSION:
            raise ValueError(f"unsupported Unreal revision; expected {VERSION}, found {observed}")
        if sha256(PATCH) != PATCH_SHA256:
            raise ValueError(f"patch integrity check failed: {PATCH.name}")
        patched = args.check_applied or args.reverse
        verify_sources(root, patched)
        command = ["git", "-C", str(root), "apply"]
        if patched:
            command.append("--reverse")
        subprocess.run([*command, "--check", str(PATCH)], check=True)
        if args.apply or args.reverse:
            subprocess.run([*command, str(PATCH)], check=True)
            verify_sources(root, not patched)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"VulkanRHI repair: {error}\n")
    print("Verified UE 5.6.1 CL 44394996 VulkanRHI sources "
          f"({'patched' if args.apply or args.check_applied else 'stock'}).")


if __name__ == "__main__":
    main()
