#!/usr/bin/env python3
"""
Horizontally concatenate PDF pages, scaling all pages to the same height.

Usage:
    python concat_pdf.py page1.pdf page2.pdf ... -o output.pdf
    python concat_pdf.py page1.pdf:2 page2.pdf:1,3 -o output.pdf   # specific pages (1-indexed)
    python concat_pdf.py *.pdf -o output.pdf --height 800 --gap 10
"""

import argparse
import sys
from pathlib import Path

import fitz  # PyMuPDF


def parse_input(spec):
    """Parse 'file.pdf' or 'file.pdf:1,3-5' into [(path, page_index), ...]."""
    if ":" in spec:
        path, pages_str = spec.rsplit(":", 1)
        pages = []
        for part in pages_str.split(","):
            if "-" in part:
                lo, hi = part.split("-", 1)
                pages.extend(range(int(lo), int(hi) + 1))
            else:
                pages.append(int(part))
        return [(path, p - 1) for p in pages]  # convert to 0-indexed
    else:
        return [(spec, None)]  # None means all pages


def main():
    parser = argparse.ArgumentParser(description="Horizontally concatenate PDF pages")
    parser.add_argument("inputs", nargs="+", help="PDF files, optionally with :page specs")
    parser.add_argument("-o", "--output", default="concat_output.pdf", help="Output file")
    parser.add_argument("--height", type=float, default=None,
                        help="Target height in points (default: max page height)")
    parser.add_argument("--gap", type=float, default=0,
                        help="Horizontal gap between pages in points")
    parser.add_argument("--vgap", type=float, default=None,
                        help="Vertical gap between rows in points (default: same as --gap)")
    parser.add_argument("--layout", default=None,
                        help="Grid layout as ROWSxCOLS (e.g. 2x3). "
                             "Default: 1xN (single row)")
    parser.add_argument("--legend", default=None,
                        help="Legend PDF to place centered on top")
    parser.add_argument("--legend-width", type=float, default=-1,
                        help="Legend width as fraction of total width (0-1), "
                             "-1 keeps original size")
    parser.add_argument("--legend-spacing", type=float, default=0,
                        help="Vertical spacing between legend and content in points "
                             "(can be negative to overlap)")
    parser.add_argument("--legend-pos", choices=['top', 'bottom'], default='top',
                        help="Place legend at top or bottom (default: top)")
    parser.add_argument("--no-scale", action="store_true",
                        help="Do not scale pages; place at original size")
    parser.add_argument("--col-major", action="store_true",
                        help="Fill grid in column-major order instead of row-major")
    args = parser.parse_args()

    # Collect (doc, page_index) pairs
    pages = []
    docs = {}
    for spec in args.inputs:
        for path, page_idx in parse_input(spec):
            p = Path(path)
            if not p.exists():
                print(f"Error: {path} not found", file=sys.stderr)
                sys.exit(1)
            if path not in docs:
                docs[path] = fitz.open(path)
            doc = docs[path]
            if page_idx is None:
                for i in range(len(doc)):
                    pages.append((doc, i))
            else:
                if page_idx < 0 or page_idx >= len(doc):
                    print(f"Error: page {page_idx + 1} out of range for {path} "
                          f"(has {len(doc)} pages)", file=sys.stderr)
                    sys.exit(1)
                pages.append((doc, page_idx))

    if not pages:
        print("No pages to concatenate", file=sys.stderr)
        sys.exit(1)

    # Determine target height
    if args.no_scale:
        target_h = None
    elif args.height is not None:
        target_h = args.height
    else:
        target_h = max(doc[idx].rect.height for doc, idx in pages)

    # Parse layout
    if args.layout:
        nrows, ncols = [int(x) for x in args.layout.split('x')]
    else:
        nrows, ncols = 1, len(pages)

    vgap = args.vgap if args.vgap is not None else args.gap

    # Calculate scale factors and scaled dimensions
    scaled = []  # (doc, page_idx, scale, scaled_width, scaled_height)
    for doc, idx in pages:
        rect = doc[idx].rect
        if args.no_scale:
            scaled.append((doc, idx, 1.0, rect.width, rect.height))
        else:
            scale = target_h / rect.height
            sw = rect.width * scale
            scaled.append((doc, idx, scale, sw, target_h))

    # Reorder to column-major if requested (input order fills columns first)
    if args.col_major:
        reordered = [None] * len(scaled)
        for i, item in enumerate(scaled):
            col = i // nrows
            row = i % nrows
            idx_out = row * ncols + col
            if idx_out < len(scaled):
                reordered[idx_out] = item
        scaled = [x for x in reordered if x is not None]

    # Arrange into rows and compute per-row width, then find max row width
    rows = []
    for r in range(nrows):
        start = r * ncols
        end = min(start + ncols, len(scaled))
        rows.append(scaled[start:end])

    row_widths = []
    row_heights = []
    for row in rows:
        rw = sum(sw for _, _, _, sw, _ in row) + args.gap * (len(row) - 1)
        rh = max(sh for _, _, _, _, sh in row)
        row_widths.append(rw)
        row_heights.append(rh)
    total_w = max(row_widths)
    grid_h = sum(row_heights) + vgap * (nrows - 1)

    # Load legend if provided and compute its placed size
    legend_h = 0
    legend_doc = None
    legend_lw = 0
    if args.legend:
        lp = Path(args.legend)
        if not lp.exists():
            print(f"Error: legend {args.legend} not found", file=sys.stderr)
            sys.exit(1)
        legend_doc = fitz.open(args.legend)
        lr = legend_doc[0].rect
        if args.legend_width < 0:
            legend_lw = lr.width
            legend_h = lr.height
        else:
            legend_lw = total_w * args.legend_width
            legend_h = lr.height * (legend_lw / lr.width)

    # Compute total page height
    legend_band = legend_h + args.legend_spacing if legend_doc else 0
    page_h = grid_h + legend_band

    # Build output
    out = fitz.open()
    out_page = out.new_page(width=total_w, height=page_h)

    # White background
    out_page.draw_rect(fitz.Rect(0, 0, total_w, page_h), color=None, fill=(1, 1, 1))

    if args.legend_pos == 'top':
        content_y0 = legend_band
        legend_y = 0
    else:
        content_y0 = 0
        legend_y = grid_h + args.legend_spacing

    # Place legend centered
    if legend_doc:
        x_center = (total_w - legend_lw) / 2
        legend_dest = fitz.Rect(x_center, legend_y, x_center + legend_lw, legend_y + legend_h)
        out_page.show_pdf_page(legend_dest, legend_doc, 0)

    # Place pages in grid
    y_top = content_y0
    for r, row in enumerate(rows):
        x_offset = 0
        for doc, idx, scale, sw, sh in row:
            dest_rect = fitz.Rect(x_offset, y_top, x_offset + sw, y_top + sh)
            out_page.show_pdf_page(dest_rect, doc, idx)
            x_offset += sw + args.gap
        y_top += row_heights[r] + vgap

    out.save(args.output)
    out.close()
    if legend_doc:
        legend_doc.close()
    for d in docs.values():
        d.close()

    print(f"Saved {len(scaled)} pages ({nrows}x{ncols}) -> {args.output}  "
          f"({total_w:.0f} x {page_h:.0f} pt)")


if __name__ == "__main__":
    main()
