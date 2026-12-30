#!/usr/bin/env python3
"""Compares two folders of the window's pages, as `make screenshots` saves them.

Run as `compare_screenshots.py BEFORE AFTER [--output FILE.png]`, each folder one
run's pictures, such as CI's `screenshots` artifact. It matches the pages by
their PNG files' names, and prints the pages missing from AFTER, the extra ones
only AFTER has, those whose size changed, and, for each other page that changed,
how many pixels did and the area they're in: its width and height, and its left
and top edges. With --output, it saves one picture with each of those areas,
BEFORE's on the left and AFTER's on the right, the pages one below the other.

Clock times, "N days ago" and measured latencies differ between any two runs, so
it fails only if it can't compare them, not if they differ. It reads the PNG
files itself: 8-bit RGB and RGBA, not interlaced, as GTK and cairo write them.
"""

import argparse
import concurrent.futures
import os
import struct
import sys
import zlib

from readme_images import chunk
from screenshots import PNG_SIGNATURE

# The bytes in a pixel, by the PNG colour types read: RGB and RGBA.
PIXEL_SIZES = {2: 3, 6: 4}
# Between the areas in the picture --output saves, and beside the narrower ones: grey, in RGBA.
FILL = b"\x80\x80\x80\xff"
GAP = 8


class PNG:
    """A PNG file's data: its size, and its rows, still filtered and compressed."""

    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            self.data = f.read()
        if self.data[:8] != PNG_SIGNATURE:
            raise ValueError("%s isn't a PNG file" % path)
        self.chunks = self.read_chunks()
        kind, header = next(self.chunks, (None, b""))
        if kind != b"IHDR" or len(header) != 13:
            raise ValueError("%s is damaged: it has no PNG header" % path)
        self.width, self.height, depth, colour, _, _, interlaced = struct.unpack(">IIBBBBB", header)
        if not self.width or not self.height:
            raise ValueError("%s is damaged: it has no pixels" % path)
        if depth != 8 or colour not in PIXEL_SIZES or interlaced:
            raise ValueError("%s isn't an 8-bit RGB or RGBA PNG file without interlacing" % path)
        self.pixel_size = PIXEL_SIZES[colour]

    def read_chunks(self):
        """Each chunk's kind and body, up to the picture's end."""
        i = 8
        while self.data[i + 4 : i + 8] != b"IEND":
            (length,) = struct.unpack(">I", self.data[i : i + 4].rjust(4, b"\0"))
            kind, body = self.data[i + 4 : i + 8], self.data[i + 8 : i + 8 + length]
            if self.data[i : i + 12 + length] != chunk(kind, body):
                raise ValueError("%s is damaged or cut short" % self.path)
            yield kind, body
            i += 12 + length

    def lines(self):
        """The rows as the file has them, each its filter's number, then its filtered bytes."""
        size = 1 + self.width * self.pixel_size
        image = b"".join(body for kind, body in self.chunks if kind == b"IDAT")
        try:
            image = zlib.decompressobj().decompress(image, size * self.height + 1)
        except zlib.error as error:
            raise ValueError("%s is damaged: %s" % (self.path, error)) from error
        if len(image) != size * self.height:
            raise ValueError("%s is damaged: its pixels don't fill its size" % self.path)
        lines = [image[i : i + size] for i in range(0, len(image), size)]
        if any(line[0] > 4 for line in lines):
            raise ValueError("%s is damaged: it has an unknown filter" % self.path)
        return lines


def unfilter(line, above, step):
    """A row's bytes, from its line in the file, the row above it and the bytes in a pixel."""
    kind, row = line[0], bytearray(line[1:])
    if kind == 1:  # Sub: each byte less the one a pixel to its left
        for i in range(step, len(row)):
            row[i] = (row[i] + row[i - step]) & 255
    elif kind == 2:  # Up: less the one above
        if not any(row):
            return above
        return bytes([(byte + up) & 255 for byte, up in zip(row, above)])
    elif kind == 3:  # Average: less the mean of those two
        for i, up in enumerate(above):
            left = row[i - step] if i >= step else 0
            row[i] = (row[i] + (left + up) // 2) & 255
    elif kind == 4:  # Paeth: less whichever of those two and the one above left predicts it best
        for channel in range(step):
            left = corner = 0
            for i in range(channel, len(row), step):
                up = above[i]
                if up == corner:
                    best = left
                elif left == corner:
                    best = up
                else:
                    to_left, to_up, to_corner = abs(up - corner), abs(left - corner), abs(left + up - 2 * corner)
                    if to_left <= to_up and to_left <= to_corner:
                        best = left
                    else:
                        best = up if to_up <= to_corner else corner
                row[i] = left = (row[i] + best) & 255
                corner = up
    return bytes(row)


def rgba(row, step):
    """A row's bytes as RGBA."""
    if step == 4:
        return row
    pixels = bytearray(b"\xff" * (len(row) // 3 * 4))
    for channel in range(3):
        pixels[channel::4] = row[channel::3]
    return bytes(pixels)


def row_pairs(before, after):
    """Each row of two pictures of one size, as RGBA; a row that's the same in both is one object."""
    old = bytes(before.width * before.pixel_size)
    new = old if before.pixel_size == after.pixel_size else bytes(after.width * after.pixel_size)
    for old_line, new_line in zip(before.lines(), after.lines()):
        # Undoing a filter is slow, and most rows are the same in both: do it once for those.
        same = old is new and old_line == new_line
        old = unfilter(old_line, old, before.pixel_size)
        new = old if same else unfilter(new_line, new, after.pixel_size)
        if old == new:
            new = old
        old_pixels = rgba(old, before.pixel_size)
        new_pixels = old_pixels if old is new else rgba(new, after.pixel_size)
        yield old_pixels, old_pixels if old_pixels == new_pixels else new_pixels


def compare(before_path, after_path, crop=False):
    """How two pictures differ: None if they don't, {"sizes"} if their sizes do, or else {"pixels",
    "area"}, how many pixels do and the area they're in, its left, top, width and height; with crop,
    {"before", "after"} too, that area's rows as RGBA, compressed, as many may be kept at once."""
    before, after = PNG(before_path), PNG(after_path)
    if before.data == after.data:
        return None
    sizes = (before.width, before.height), (after.width, after.height)
    if sizes[0] != sizes[1]:
        return {"sizes": sizes}
    pixels, left, right, changed = 0, before.width, 0, []
    rows = []
    for y, (old, new) in enumerate(row_pairs(before, after)):
        if crop:
            rows.append((old, new))
        if old is new:
            continue
        columns = [x for x, (a, b) in enumerate(zip(memoryview(old).cast("I"), memoryview(new).cast("I"))) if a != b]
        pixels += len(columns)
        left, right = min(left, columns[0]), max(right, columns[-1] + 1)
        changed.append(y)
    if not changed:
        return None
    top, bottom = changed[0], changed[-1] + 1
    difference = {"pixels": pixels, "area": (left, top, right - left, bottom - top)}
    if crop:
        for i, side in enumerate(("before", "after")):
            area = b"".join(pair[i][4 * left : 4 * right] for pair in rows[top:bottom])
            difference[side] = zlib.compress(area, 1)
    return difference


def save_side_by_side(path, differences):
    """Saves the areas that changed, as compare() cropped them, in one PNG file."""
    widest = max(difference["area"][2] for difference in differences)
    height = sum(difference["area"][3] + GAP for difference in differences) - GAP
    width = 2 * widest + GAP
    compress = zlib.compressobj()
    image = []
    for i, difference in enumerate(differences):
        if i:
            image.append(compress.compress((b"\0" + FILL * width) * GAP))
        size = 4 * difference["area"][2]
        fill = FILL * (widest - difference["area"][2])
        before, after = zlib.decompress(difference["before"]), zlib.decompress(difference["after"])
        for start in range(0, len(before), size):
            row = before[start : start + size] + fill + FILL * GAP + after[start : start + size] + fill
            image.append(compress.compress(b"\0" + row))
    image.append(compress.flush())
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(PNG_SIGNATURE + chunk(b"IHDR", header) + chunk(b"IDAT", b"".join(image)) + chunk(b"IEND", b""))


def pages(folder):
    """The names of the pages a folder has pictures of."""
    return {name[: -len(".png")] for name in os.listdir(folder) if name.endswith(".png")}


def run(before, after, output):
    """Compares the folders and prints how they differ."""
    old, new = pages(before), pages(after)
    both = sorted(old & new)
    for page in sorted(old - new):
        print("missing: %s" % page)
    for page in sorted(new - old):
        print("extra: %s" % page)

    # A page can take a second or more to read, so each processor takes some.
    with concurrent.futures.ProcessPoolExecutor() as pool:
        found = pool.map(compare, [os.path.join(before, page + ".png") for page in both],
                         [os.path.join(after, page + ".png") for page in both], [bool(output)] * len(both))
        differences = [(page, difference) for page, difference in zip(both, found) if difference]
    resized = [(page, difference["sizes"]) for page, difference in differences if "sizes" in difference]
    changed = [(page, difference) for page, difference in differences if "area" in difference]
    for page, sizes in resized:
        print("size changed: %s, from %dx%d to %dx%d" % ((page,) + sizes[0] + sizes[1]))
    for page, difference in changed:
        left, top, width, height = difference["area"]
        print("changed: %s, %d pixels in the %dx%d area at x=%d, y=%d" %
              (page, difference["pixels"], width, height, left, top))

    if not differences and old == new:
        print("compare_screenshots: nothing differs, pages compared: %d" % len(both))
    else:
        print("compare_screenshots: %d missing, %d extra, %d of another size, %d changed, %d the same" %
              (len(old - new), len(new - old), len(resized), len(changed), len(both) - len(differences)))
    if output and changed:
        save_side_by_side(output, [difference for _, difference in changed])
        print("compare_screenshots: saved the changed areas, in the order above, in %s" % output)
    elif output:
        print("compare_screenshots: no page has a changed area to show, so %s wasn't saved" % output)


def main():
    parser = argparse.ArgumentParser(description="Compares two folders of the window's pages.")
    parser.add_argument("before", metavar="BEFORE", help="the folder of one run's pictures")
    parser.add_argument("after", metavar="AFTER", help="the folder of another run's")
    parser.add_argument("--output", metavar="FILE.png", help="save the changed areas side by side in this file")
    arguments = parser.parse_args()
    try:
        run(arguments.before, arguments.after, arguments.output)
    except (OSError, ValueError) as error:
        sys.exit("compare_screenshots: %s" % error)


if __name__ == "__main__":
    main()
