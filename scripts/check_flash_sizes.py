#!/usr/bin/env python3
"""Check ESP-IDF flash inputs before merging or writing them."""

import argparse
import json
import sys
from pathlib import Path


def check_images(build_dir: Path, manifest: dict, partitions, flash_bytes: int) -> None:
    limits = {part.offset: (part.name, part.size) for part in partitions}
    table_offset = int(manifest["partition-table"]["offset"], 0)
    limits[table_offset] = ("partition-table", 0x1000)
    if "bootloader" in manifest:
        boot_offset = int(manifest["bootloader"]["offset"], 0)
        limits[boot_offset] = ("bootloader", table_offset - boot_offset)

    for address, filename in manifest["flash_files"].items():
        offset = int(address, 0)
        if offset not in limits:
            raise ValueError(f"{filename}: no partition starts at {offset:#x}")
        label, capacity = limits[offset]
        size = (build_dir / filename).stat().st_size
        if size > capacity:
            raise ValueError(
                f"{label} at {offset:#x}: {filename} is {size} bytes, "
                f"partition size {capacity} bytes, overflow {size - capacity} bytes"
            )
        if offset + size > flash_bytes:
            raise ValueError(
                f"{label}: {filename} ends at {offset + size:#x}, "
                f"exceeding flash size {flash_bytes:#x}"
            )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--idf-path", type=Path, required=True)
    parser.add_argument("--flash-bytes", type=int, required=True)
    args = parser.parse_args()

    sys.path.insert(0, str(args.idf_path / "components/partition_table"))
    from gen_esp32part import PartitionTable

    manifest = json.loads((args.build_dir / "flasher_args.json").read_text(encoding="utf-8"))
    table = args.build_dir / manifest["partition-table"]["file"]
    partitions = PartitionTable.from_binary(table.read_bytes())
    partitions.verify_size_fits(args.flash_bytes)
    check_images(args.build_dir, manifest, partitions, args.flash_bytes)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, KeyError) as exc:
        sys.exit(f"Flash size check failed: {exc}")
