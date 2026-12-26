#!/bin/sh
set -eu

NEXTUFS=${NEXTUFS:-./nextufs}
WORK="${1:-.scratch}/resize"
mkdir -p "$WORK"

grow_and_check()
{
	image=$1
	sectors=$2
	"$NEXTUFS" resize grow "$image" "$sectors"
	test "$(wc -c < "$image")" -eq "$((sectors * 1024))"
	"$NEXTUFS" fsck -n "$image"
}

reject_growth()
{
	cp "$1" "$WORK/before.img"
	status=0
	output=$("$NEXTUFS" resize grow "$1" "$2" 2>&1) || status=$?
	if [ "$status" -ne 1 ] || [ "$output" != "nextufs resize: $3" ]; then
		echo "unexpected result growing $1 to $2 (exit $status)" >&2
		echo "expected: nextufs resize: $3" >&2
		echo "received: $output" >&2
		exit 1
	fi
	cmp "$WORK/before.img" "$1"
}

"$NEXTUFS" resize --help >/dev/null
"$NEXTUFS" resize grow --help >/dev/null

# The primary superblock stays at byte 8192 with 2 KiB fragments too.
# fs_sblkno * 512 incorrectly addresses byte 4096 for this geometry.
"$NEXTUFS" mkimg --raw --force-overwrite "$WORK/2k-fragments.raw" 64M 32 4 8192 2048 >/dev/null
grow_and_check "$WORK/2k-fragments.raw" 73728
"$NEXTUFS" info "$WORK/2k-fragments.raw" > "$WORK/2k-fragments.info"
grep -F 'filesystem size                75497472 bytes' "$WORK/2k-fragments.info" >/dev/null

# This formatter gives these raw images 8 MiB groups and 8 x 1 KiB fragments/block.
# Exercise every tail length, including converting seven free fragments to a block.
"$NEXTUFS" mkimg --raw --force-overwrite "$WORK/partial.raw" 65M >/dev/null
printf 'resize payload\n' > "$WORK/payload"
"$NEXTUFS" mkfile --from-file "$WORK/partial.raw" /payload "$WORK/payload" >/dev/null
for size in 66561 66562 66563 66564 66565 66566 66567 66568 66569; do
	grow_and_check "$WORK/partial.raw" "$size"
done
"$NEXTUFS" info "$WORK/partial.raw" > "$WORK/partial.info"
grep -F 'filesystem size                68166656 bytes (66569 1K sectors)' "$WORK/partial.info" >/dev/null
"$NEXTUFS" browse --raw "$WORK/partial.raw" /payload > "$WORK/payload.after"
cmp "$WORK/payload" "$WORK/payload.after"

"$NEXTUFS" mkimg --raw --force-overwrite "$WORK/base.raw" 64M >/dev/null

# A newly created full final group uses cg_ncyl == 0. On subsequent growth
# it becomes an interior group and must use fs_cpg instead.
cp "$WORK/base.raw" "$WORK/exact-new.raw"
grow_and_check "$WORK/exact-new.raw" 73728
grow_and_check "$WORK/exact-new.raw" 74752

# The same convention applies when extending an existing partial group,
# even just before the boundary when fs_ncyl has already rounded upward.
cp "$WORK/base.raw" "$WORK/exact-existing.raw"
grow_and_check "$WORK/exact-existing.raw" 66561
grow_and_check "$WORK/exact-existing.raw" 73727
grow_and_check "$WORK/exact-existing.raw" 73728
grow_and_check "$WORK/exact-existing.raw" 74752

# Labeled targets include the front porch; verify the image length and UFS.
"$NEXTUFS" mkimg --force-overwrite "$WORK/labeled.img" 64M >/dev/null
grow_and_check "$WORK/labeled.img" 66561
grow_and_check "$WORK/labeled.img" 66568

# A label can describe a valid slice inside a larger file. Growth must not
# discard or absorb the bytes following that slice.
"$NEXTUFS" mkimg --force-overwrite "$WORK/labeled-tail.img" 8M >/dev/null
cp "$WORK/labeled-tail.img" "$WORK/grown.img"
grow_and_check "$WORK/grown.img" 12288
truncate -s 12M "$WORK/labeled-tail.img"
printf 'preserve trailing bytes' | dd of="$WORK/labeled-tail.img" \
	bs=1 seek=$((11 * 1024 * 1024)) conv=notrunc status=none
for size in 10M 16M; do
	reject_growth "$WORK/labeled-tail.img" "$size" \
	    'labeled image has bytes beyond its UFS slice'
done
"$NEXTUFS" fsck -n "$WORK/labeled-tail.img" >/dev/null

# Simulate an interrupted label update. The first copy reaches EOF, but
# one or more checksummed copies still describe the shorter slice.
for copies in 1 3; do
	cp "$WORK/labeled-tail.img" "$WORK/conflict.img"
	dd if="$WORK/grown.img" of="$WORK/conflict.img" bs=7680 count="$copies" \
	    conv=notrunc status=none
	reject_growth "$WORK/conflict.img" 16M \
	    'disk label copies disagree on UFS slice boundaries'
done

# Give the last copy 2 KiB sectors without moving either slice boundary.
# An odd number of KiB would leave that copy behind during growth.
python3 - "$WORK/grown.img" <<'PY'
import struct
import sys

with open(sys.argv[1], 'r+b') as image:
    offset = 3 * 7680
    image.seek(offset)
    label = bytearray(image.read(0x230))
    assert label[:4] == b'dlV3'
    label[0x5e:0x60] = (2048).to_bytes(2, 'big')  # sector size
    label[0x70:0x72] = (160 // 2).to_bytes(2, 'big')  # front porch
    label[0xc3:0xc6] = ((12288 - 160) // 2).to_bytes(3, 'big')  # partition a
    # The V3 checksum excludes the label block number and checksum field.
    label[4:8] = bytes(4)
    checksum = sum(struct.unpack('>279H', label[:-2])) % 65535 or 65535
    label[-2:] = checksum.to_bytes(2, 'big')
    label[4:8] = (offset // 512).to_bytes(4, 'big')
    image.seek(offset)
    image.write(label)
PY
reject_growth "$WORK/grown.img" 12289 \
    'target size cannot be represented by all disk label copies'
grow_and_check "$WORK/grown.img" 12290

# An unlabeled UFS found after a prefix needs different size arithmetic.
# Reject it until that layout has an explicit, verified growth implementation.
"$NEXTUFS" mkimg --raw --force-overwrite "$WORK/offset-source.raw" 8M >/dev/null
"$NEXTUFS" mkfile "$WORK/offset-source.raw" /marker 'offset payload' >/dev/null
dd if=/dev/zero of="$WORK/offset.raw" bs=1024 count=160 status=none
cat "$WORK/offset-source.raw" >>"$WORK/offset.raw"
reject_growth "$WORK/offset.raw" 12M \
    'unlabeled filesystem does not start at byte zero'
"$NEXTUFS" browse --raw "$WORK/offset.raw" /marker > "$WORK/offset.payload"
test "$(cat "$WORK/offset.payload")" = 'offset payload'

# A new group must have room for its metadata. Reject before changing the image.
reject_growth "$WORK/base.raw" 65537 \
    'target ends before metadata for cylinder group 8'

echo 'resize regressions passed'
