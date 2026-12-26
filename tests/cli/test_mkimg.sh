#!/bin/bash
set -euo pipefail
NEXTUFS=${NEXTUFS:-./nextufs}
WORK=$1
mkdir -p "$WORK"

compare_format_images()
{
	python3 - "$1" "$2" "$3" <<'PY'
import pathlib
import sys

first = bytearray(pathlib.Path(sys.argv[1]).read_bytes())
second = bytearray(pathlib.Path(sys.argv[2]).read_bytes())
offset = int(sys.argv[3]) + 8192 + 0x20
for image in (first, second):
    timestamp = bytes(image[offset:offset + 4])
    assert len(timestamp) == 4
    image[:] = image.replace(timestamp, bytes(4))
assert first == second, 'formatted images differ beyond creation timestamps'
PY
}
rm -f "$WORK"/mkimg-raw.img "$WORK"/mkimg-labeled.img \
	"$WORK"/mkimg-raw-full.img \
	"$WORK"/mkimg-raw-a.img "$WORK"/mkimg-raw-b.img \
	"$WORK"/mkimg-labeled-a.img "$WORK"/mkimg-labeled-b.img \
	"$WORK"/mkimg-overwrite.img "$WORK"/mkimg-dry-run.img \
	"$WORK"/mkimg-limit.raw "$WORK"/mkimg-too-large.raw \
	"$WORK"/mkimg-invalid.raw \
	"$WORK"/mkimg-labeled.inspect "$WORK"/mkimg-overwrite.err \
	"$WORK"/mkimg-raw-label.err "$WORK"/mkimg-invalid.err \
	"$WORK"/mkimg-too-large.err
"$NEXTUFS" mkimg --raw "$WORK"/mkimg-raw.img 64M >/dev/null
"$NEXTUFS" fsck -n "$WORK"/mkimg-raw.img >/dev/null
"$NEXTUFS" mkimg "$WORK"/mkimg-labeled.img 64M >/dev/null
"$NEXTUFS" fsck -n "$WORK"/mkimg-labeled.img >/dev/null
"$NEXTUFS" info "$WORK"/mkimg-labeled.img >"$WORK"/mkimg-labeled.inspect
grep -F 'Disk Label' "$WORK"/mkimg-labeled.inspect >/dev/null
grep -F 'slice base                     0x28000 (163840)' "$WORK"/mkimg-labeled.inspect >/dev/null
grep -F 'superblock base                0x2a000 (172032)' "$WORK"/mkimg-labeled.inspect >/dev/null
"$NEXTUFS" mkimg --raw "$WORK"/mkimg-raw-full.img 65536 63 16 8192 1024 16 10 60 2048 t >/dev/null
"$NEXTUFS" fsck -n "$WORK"/mkimg-raw-full.img >/dev/null
"$NEXTUFS" mkimg --raw "$WORK"/mkimg-raw-a.img 64M >/dev/null
"$NEXTUFS" mkimg --raw "$WORK"/mkimg-raw-b.img 64M >/dev/null
compare_format_images "$WORK"/mkimg-raw-a.img "$WORK"/mkimg-raw-b.img 0
"$NEXTUFS" mkimg --label repro "$WORK"/mkimg-labeled-a.img 64M >/dev/null
"$NEXTUFS" mkimg --label repro "$WORK"/mkimg-labeled-b.img 64M >/dev/null
compare_format_images "$WORK"/mkimg-labeled-a.img "$WORK"/mkimg-labeled-b.img 163840
"$NEXTUFS" mkimg --raw "$WORK"/mkimg-overwrite.img 64M >/dev/null
! "$NEXTUFS" mkimg --raw "$WORK"/mkimg-overwrite.img 64M >/dev/null 2>"$WORK"/mkimg-overwrite.err
grep -F 'cannot create' "$WORK"/mkimg-overwrite.err >/dev/null
"$NEXTUFS" mkimg --force-overwrite --raw "$WORK"/mkimg-overwrite.img 64M >/dev/null
"$NEXTUFS" mkimg --dry-run "$WORK"/mkimg-dry-run.img 64M >/dev/null
test ! -e "$WORK"/mkimg-dry-run.img
! "$NEXTUFS" mkimg --raw --label bad "$WORK"/mkimg-invalid.raw 64M >/dev/null 2>"$WORK"/mkimg-raw-label.err
grep -F -- '--label is not valid with --raw' "$WORK"/mkimg-raw-label.err >/dev/null
! "$NEXTUFS" mkimg --raw "$WORK"/mkimg-invalid.raw 64M 0 16 8192 1024 16 10 60 2048 t >/dev/null 2>"$WORK"/mkimg-invalid.err
test ! -e "$WORK"/mkimg-invalid.raw
grep -F 'unsupported filesystem geometry' "$WORK"/mkimg-invalid.err >/dev/null
"$NEXTUFS" mkimg --raw "$WORK"/mkimg-limit.raw 4194176 >/dev/null
"$NEXTUFS" fsck -n "$WORK"/mkimg-limit.raw >/dev/null
! "$NEXTUFS" mkimg --raw "$WORK"/mkimg-too-large.raw 4194177 >/dev/null 2>"$WORK"/mkimg-too-large.err
grep -F 'compatibility limit' "$WORK"/mkimg-too-large.err >/dev/null
"$NEXTUFS" info --json "$WORK"/mkimg-labeled.img >/dev/null
