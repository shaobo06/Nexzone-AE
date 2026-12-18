"""Read bar heights from the original paper for comparison."""

from pathlib import Path
import hashlib

import fitz
import numpy as np


def targets(paper):
    if hashlib.sha256(Path(paper).read_bytes()).hexdigest() != (
        "2450f36cc0335f10cc83e2ada17cb3ae9a89df82ccdd6ea5be4929d54e8acc49"
    ):
        raise ValueError("This comparison requires the original paper PDF.")

    def bars(page, x0, x1, bottom, width, shape):
        matches = []
        for obj in pdf[page - 1].get_drawings():
            rect = obj["rect"]
            if (obj["type"] in ("s", "fs") and len(obj["items"]) == 1
                    and x0 < rect.x0 < x1 and abs(rect.y1 - bottom) < 0.01
                    and abs(rect.width - width) < 0.02):
                matches.append((rect.x0, rect.height))
        return np.array([h for _, h in sorted(matches)]).reshape(shape)

    with fitz.open(paper) as pdf:
        # The tick spacing converts distances in points to percentages.
        acc = bars(7, 100, 265, 208.225, 7.99, (4, 2)) * 100 / (208.2249 - 179.1428)
        util = bars(9, 364, 540, 110.559, 5.26, (5, 5)) * 100 / (110.5585 - 74.8276)
        bw = bars(9, 362, 539, 182.362, 5.23, (5, 5))
        gc = bars(10, 365, 537, 214.405, 5.09, (5, 5))
        abl = bars(11, 65, 286, 124.845, 3.86, (3, 3, 4))
        mix = bars(11, 102, 275, 212.111, 3.65, (6, 6)) * 100 / (212.1107 - 180.3164)
        f2fs = bars(11, 336, 542, 246.852, 4.93, (3, 3, 3))
        f2fs[:2] /= f2fs[:2, :, :1].copy()
        f2fs[2] *= 50 / (246.8521 - 229.51067)

    return {8: acc, 9: util, 10: bw / bw[:, :1], 13: gc / gc[:, :1],
            15: abl / abl[:, :, :1], 16: mix, 18: f2fs}
