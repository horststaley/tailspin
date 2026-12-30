#!/usr/bin/env python3
"""Tests compare_screenshots.py, with pictures it makes itself in a temporary folder."""

import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

import compare_screenshots
from readme_images import chunk
from screenshots import PNG_SIGNATURE

SCRIPT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "compare_screenshots.py")
GREY = compare_screenshots.FILL


def picture(width, height, seed=0):
    """Rows of RGBA pixels, no two neighbours alike, with every kind of slope for the filters."""
    return [[(x * 37 + seed & 255, y * 91 + x * x & 255, x * y * 13 & 255, 255 - (x + y) % 3) for x in range(width)]
            for y in range(height)]


def predicted(kind, left, up, corner):
    """What a PNG filter subtracts from a byte, as the PNG specification has it."""
    if kind == 4:
        estimate = left + up - corner
        return min((left, up, corner), key=lambda byte: abs(estimate - byte))
    return (0, left, up, (left + up) // 2)[kind]


def encode(rows, filters=(0,), channels=4, header=(8, None, 0, 0, 0)):
    """A PNG file of the rows, each filtered with the next of filters in turn."""
    lines, above = [], bytes(len(rows[0]) * channels)
    for y, pixels in enumerate(rows):
        row = b"".join(bytes(pixel[:channels]) for pixel in pixels)
        kind = filters[y % len(filters)]
        line = [kind]
        for i, byte in enumerate(row):
            left, corner = (row[i - channels], above[i - channels]) if i >= channels else (0, 0)
            line.append((byte - predicted(kind, left, above[i], corner)) & 255)
        lines.append(bytes(line))
        above = row
    depth, colour, *rest = header
    colour = {3: 2, 4: 6}[channels] if colour is None else colour
    image = zlib.compress(b"".join(lines))
    # In two chunks, as large pictures are, after one a reader passes over.
    return b"".join([PNG_SIGNATURE,
                     chunk(b"IHDR", struct.pack(">IIBBBBB", len(rows[0]), len(rows), depth, colour, *rest)),
                     chunk(b"tEXt", b"Title\0A page"), chunk(b"IDAT", image[:9]), chunk(b"IDAT", image[9:]),
                     chunk(b"IEND", b"")])


def decode(path):
    """A PNG file's rows of RGBA pixels, as compare_screenshots.py reads them."""
    png = compare_screenshots.PNG(path)
    return [[tuple(old[i : i + 4]) for i in range(0, len(old), 4)] for old, _ in compare_screenshots.row_pairs(
        png, compare_screenshots.PNG(path))]


class CompareTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="tailspin-compare-")
        self.addCleanup(folder.cleanup)
        self.before, self.after = os.path.join(folder.name, "before"), os.path.join(folder.name, "after")
        self.output = os.path.join(folder.name, "changes.png")
        os.mkdir(self.before)
        os.mkdir(self.after)

    def save(self, folder, name, data):
        path = os.path.join(folder, name + ".png")
        with open(path, "wb") as f:
            f.write(data)
        return path

    def run_script(self, *arguments):
        return subprocess.run([sys.executable, SCRIPT, *arguments], capture_output=True, text=True, check=False)

    def lines(self, *arguments):
        """What the script prints, having succeeded."""
        result = self.run_script(self.before, self.after, *arguments)
        self.assertEqual((result.returncode, result.stderr), (0, ""))
        return result.stdout.splitlines()

    def test_filters(self):
        rows = picture(11, 10)
        opaque = [[pixel[:3] + (255,) for pixel in row] for row in rows]
        for filters in [(0,), (1,), (2,), (3,), (4,), (4, 3, 2, 1, 0), (1, 4, 2, 3)]:
            with self.subTest(filters=filters):
                self.assertEqual(decode(self.save(self.before, "rgba", encode(rows, filters))), rows)
                self.assertEqual(decode(self.save(self.before, "rgb", encode(rows, filters, 3))), opaque)

    def test_report(self):
        rows = picture(20, 12)
        changed = [list(row) for row in rows]
        for x, y in [(4, 3), (9, 3), (6, 8)]:
            changed[y][x] = (1, 2, 3, 4)
        opaque = [[pixel[:3] + (255,) for pixel in row] for row in rows]
        for folder, name, data in [
            (self.before, "gone", encode(rows)),
            (self.after, "new", encode(rows)),
            (self.before, "taller", encode(rows)),
            (self.after, "taller", encode(picture(20, 13))),
            (self.before, "same", encode(rows)),
            (self.after, "same", encode(rows)),
            (self.before, "filtered", encode(rows, (0,))),
            (self.after, "filtered", encode(rows, (4, 1, 3))),
            (self.before, "opaque", encode(opaque)),
            (self.after, "opaque", encode(rows, (2,), 3)),
            (self.before, "changed", encode(rows, (4, 3, 1, 2))),
            (self.after, "changed", encode(changed, (3, 4, 2))),
        ]:
            self.save(folder, name, data)
        with open(os.path.join(self.after, "notes.txt"), "w", encoding="utf-8"):
            pass
        self.assertEqual(self.lines(), [
            "missing: gone",
            "extra: new",
            "size changed: taller, from 20x12 to 20x13",
            "changed: changed, 3 pixels in the 6x6 area at x=4, y=3",
            "compare_screenshots: 1 missing, 1 extra, 1 of another size, 1 changed, 3 the same",
        ])

    def test_side_by_side(self):
        rows = picture(20, 12)
        small, large = [list(row) for row in rows], [list(row) for row in rows]
        small[0][19] = small[1][18] = (1, 2, 3, 4)
        for y in range(5, 8):
            large[y][2:7] = [(9, 8, 7, 6)] * 5
        for name, new in [("a", small), ("b", large), ("same", rows)]:
            self.save(self.before, name, encode(rows, (4,)))
            self.save(self.after, name, encode(new, (1, 2)))
        lines = self.lines("--output", self.output)
        self.assertEqual(lines[:2], ["changed: a, 2 pixels in the 2x2 area at x=18, y=0",
                                     "changed: b, 15 pixels in the 5x3 area at x=2, y=5"])
        self.assertIn(self.output, lines[-1])

        fill, gap = [tuple(GREY)] * 3, [tuple(GREY)] * compare_screenshots.GAP
        expected = [rows[y][18:20] + fill + gap + small[y][18:20] + fill for y in range(2)]
        expected += [[tuple(GREY)] * (10 + len(gap))] * len(gap)
        expected += [rows[y][2:7] + gap + large[y][2:7] for y in range(5, 8)]
        self.assertEqual(decode(self.output), expected)

    def test_nothing_differs(self):
        for folder in (self.before, self.after):
            self.save(folder, "same", encode(picture(5, 5)))
        lines = self.lines("--output", self.output)
        self.assertEqual(lines[0], "compare_screenshots: nothing differs, pages compared: 1")
        self.assertIn("wasn't saved", lines[1])
        self.assertFalse(os.path.exists(self.output))

    def test_failures(self):
        rows = picture(6, 6)
        good = encode(rows)
        self.save(self.before, "page", good)
        flipped = bytearray(good)
        flipped[-20] ^= 1
        short = encode(rows)[:33] + chunk(b"IDAT", zlib.compress(b"\0" * 25)) + chunk(b"IEND", b"")
        for name, data in [
            ("empty", b""),
            ("not a PNG", b"GIF89a" * 9),
            ("cut short", good[:-20]),
            ("damaged", bytes(flipped)),
            ("too few pixels", short),
            ("not compressed", good[:33] + chunk(b"IDAT", b"pixels") + chunk(b"IEND", b"")),
            ("16-bit", encode(rows, header=(16, None, 0, 0, 0))),
            ("palette", encode(rows, header=(8, 3, 0, 0, 0))),
            ("interlaced", encode(rows, header=(8, None, 0, 0, 1))),
        ]:
            with self.subTest(name):
                path = self.save(self.after, "page", data)
                with self.assertRaisesRegex(ValueError, "page.png"):
                    compare_screenshots.compare(os.path.join(self.before, "page.png"), path)
        # The last of them, through the script, then a folder that isn't there, and no folder at all.
        for arguments, said in [((self.before, self.after), "page.png isn't an 8-bit"),
                                ((self.before, self.after + "-none"), "after-none"),
                                ((self.before,), "usage:")]:
            result = self.run_script(*arguments)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(said, result.stderr)
            self.assertNotIn("Traceback", result.stderr)


if __name__ == "__main__":
    unittest.main()
