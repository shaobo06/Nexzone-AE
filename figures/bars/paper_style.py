"""Draw bar charts using the paper's layout and typography."""
from io import BytesIO
import json
from pathlib import Path

import matplotlib as mpl
mpl.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import Rectangle
import numpy as np


# The layout contains typesetting measurements in PDF points. It contains
# no bar heights or absolute bandwidth, page count, latency or accuracy values.
LAYOUTS = json.loads(Path(__file__).with_name("paper_layout.json").read_text())
NAVY = ("#264653", "\\\\")
TEAL = ("#2a9d8f", "xx")
YELLOW = ("#eca400", "-")
ORANGE = ("#f4a261", "//")
RED = ("#bb3e03", "")
GOLD = ("#eca400", "//")
DEFAULT = [NAVY, TEAL, YELLOW, ORANGE, RED]
STYLES = {
    8: [("#1e4174", "\\\\"), GOLD],
    15: [("#1e4174", ""), GOLD, ("#ca1261", "\\\\"), ("#00acc4", "xx")],
    16: DEFAULT[:4] + [("#9b2226", ".."), RED],
    18: [NAVY, GOLD, RED],
}
GRID_ALPHA = {8: .8, 9: .3, 10: .3}


def baseline_text(n, p, value):
    """Values use the units, rounding and spacing in the original annotation."""
    if n == 10:
        return f"{value:.0f} MB/s"
    if n == 13:
        return f"{value / 65536:.2f}GB"
    if n == 15:
        return (f"{value:.0f}MB/s", f"{value / 1000:.2f}ms", f"{value / 65536:.1f}GB")[p]
    if n == 18:
        return f"{value / 1000:.1f} ms"
    raise ValueError(f"No reference label for Figure {n}")


def make_chart(n, data, raw, subset=None):
    """Return a vector PDF. The original paper is not needed for this step."""
    layout = LAYOUTS[str(n)]
    fw, fh = layout["size"]
    styles = STYLES.get(n, DEFAULT)
    axes = layout["axes"]
    shape = (len(axes), len(axes[0]["groups"]), len(styles))
    if subset is not None:
        # A partial local run retains the full axes. Missing slots stay blank.
        all_values = np.full(shape, np.nan)
        all_raw = np.full(shape, np.nan)
        all_values[0][subset] = data[0]
        all_raw[0][subset] = raw[0]
        data, raw = all_values, all_raw
    if data.shape != shape or raw.shape != shape:
        raise ValueError(f"Figure {n} requires {shape} values")

    def label(x, y, angle, size, bold, string, **kwargs):
        if n == 16 and string == "NexZNS":
            string = "Ground truth"
        fig.text(x/fw, y/fh, string, rotation=angle, rotation_mode="anchor",
                 fontsize=size, fontweight="bold" if bold else "normal",
                 va="baseline", color="black", **kwargs)

    with mpl.rc_context({"font.family": "DejaVu Serif", "pdf.fonttype": 42,
                         "hatch.linewidth": .7 if n == 8 else 1.0,
                         "figure.facecolor": "white", "axes.facecolor": "white",
                         "savefig.bbox": None, "figure.autolayout": False}):
        fig = plt.figure(figsize=(fw / 72, fh / 72), dpi=72)
        for p, panel in enumerate(axes):
            x, y, w, h = panel["frame"]
            limit, step, width = panel["limit"], panel["step"], panel["width"]
            ax = fig.add_axes([x/fw, y/fh, w/fw, h/fh])
            ax.set(xlim=(x, x+w), ylim=(0, limit), xticks=[], yticks=[])
            for spine in ax.spines.values():
                spine.set_linewidth(.8 if n == 8 else .5)
                spine.set_zorder(1)
            for tick in np.arange(0, min(101, limit), step):
                ax.axhline(tick, color="#b0b0b0", alpha=GRID_ALPHA.get(n, .5),
                           linestyle="--", linewidth=.5, zorder=.5)
            for j, (color, hatch) in enumerate(styles):
                left = np.array(panel["groups"]) + j*width
                values = data[p, :, j]
                keep = np.isfinite(values)
                if not keep.any():
                    continue
                # Separate outlines allow white hatching and thin black edges.
                opts = dict(width=width, align="edge", zorder=2)
                ax.bar(left[keep], values[keep], facecolor=color, edgecolor="white",
                       linewidth=0, hatch=hatch, **opts)
                ax.bar(left[keep], values[keep], facecolor="none", edgecolor="black",
                       linewidth=1 if n == 8 else .5, **opts)
                for i in np.flatnonzero(keep):
                    v, bx = values[i], left[i]
                    if n == 8:
                        dx = -8.26475 if j == 0 else -3.36875
                        # When two measured percentages are close, keep both
                        # labels on their own side of the shared bar edge.
                        if abs(data[p, i, 0] - data[p, i, 1]) * h / limit < 4.5:
                            dx = -10.5 if j == 0 else 1.0
                        label(bx + dx, y + v*h/limit + 2.160106, 0, 5, True, f"{v:.1f}%")
                    if v > limit:
                        # Preserve the limit, and state the value like the overflow
                        # bars in Figure 13. A little white backing avoids clipping.
                        if n == 13:
                            label(bx + width + .61, y+h-4.286, 0, 5, False, f"{v:.1f}x")
                        else:
                            label(bx + width + .55, y+h-4.1, 0, 4.4, False, f"{v:.2f}x",
                                  bbox=dict(facecolor="white", edgecolor="none", pad=.12))

        for pos, (color, hatch) in zip(layout["legend"], styles):
            x, y, w, h = pos
            fig.add_artist(Rectangle((x/fw, y/fh), w/fw, h/fh, facecolor=color,
                                     edgecolor="white", hatch=hatch, linewidth=0,
                                     transform=fig.transFigure, zorder=4))
        for spec in layout["labels"]:
            label(*spec)
        for k, (x, y, size) in enumerate(layout["annotations"]):
            p, i = divmod(k, shape[1])
            if np.isfinite(raw[p, i, 0]):
                label(x, y, 90, size, False, baseline_text(n, p, raw[p, i, 0]))

        result = BytesIO()
        fig.savefig(result, format="pdf", metadata={"CreationDate": None})
        plt.close(fig)
        return result.getvalue()
