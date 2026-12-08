#!/usr/bin/env python3
"""Measure mean luminance of bgfx TGA screenshots.

bgfx writes screenshots as uncompressed 32-bit BGRA TGA files. The script
computes per-pixel Rec.709 luminance and reports mean/min/max plus the
relative difference between two captures, which is used to verify that a
shadow-quality switch does not produce a visible brightness jump.
"""

import struct
import sys


def load_tga(path):
	with open(path, "rb") as handle:
		data = handle.read()

	id_length = data[0]
	colormap_type = data[1]
	image_type = data[2]
	colormap_first, colormap_len, colormap_size = struct.unpack_from("<HHB", data, 3)
	origin_x, origin_y = struct.unpack_from("<HH", data, 8)
	width, height, bpp, descriptor = struct.unpack_from("<HHHB", data, 12)

	if colormap_type != 0 or image_type != 2 or bpp != 32:
		raise ValueError("only uncompressed 32-bit truevision TGA is supported")

	offset = 18 + id_length + colormap_len * (colormap_size // 8)
	pixels = data[offset:offset + width * height * 4]

	top_origin = bool(descriptor & 0x20)

	return width, height, pixels, top_origin


def luminance_stats(path):
	width, height, pixels, _top_origin = load_tga(path)

	total = 0.0
	minimum = 255.0
	maximum = 0.0
	count = width * height

	for index in range(count):
		base = index * 4
		blue = pixels[base]
		green = pixels[base + 1]
		red = pixels[base + 2]

		luma = 0.2126 * red + 0.7152 * green + 0.0722 * blue
		total += luma
		minimum = min(minimum, luma)
		maximum = max(maximum, luma)

	mean = total / count
	return {"width": width, "height": height, "mean": mean, "min": minimum, "max": maximum}


def main(argv):
	if len(argv) not in (2, 3):
		print("usage: measure_tga.py <a.tga> [b.tga]")
		return 1

	stats_a = luminance_stats(argv[1])
	print(
		"%s %ux%u mean=%.4f min=%.2f max=%.2f"
		% (argv[1], stats_a["width"], stats_a["height"], stats_a["mean"], stats_a["min"], stats_a["max"])
	)

	if len(argv) == 3:
		stats_b = luminance_stats(argv[2])
		print(
			"%s %ux%u mean=%.4f min=%.2f max=%.2f"
			% (argv[2], stats_b["width"], stats_b["height"], stats_b["mean"], stats_b["min"], stats_b["max"])
		)

		denominator = max(stats_a["mean"], 1e-6)
		relative = abs(stats_b["mean"] - stats_a["mean"]) / denominator
		print("relative_mean_luminance_delta=%.6f (%.4f%%)" % (relative, relative * 100.0))

	return 0


if __name__ == "__main__":
	sys.exit(main(sys.argv))
