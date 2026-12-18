"""Keep the original vector chart and the data-driven plot in separate panels."""
from pathlib import Path

import fitz

CAPTIONS = {
    8: "The accuracy of NexAgent.",
    9: "The benefit of NexZNS in storage utilization.",
    10: "I/O bandwidth of the storage workloads.",
    13: "Number of valid page copies during GC.",
    15: "Performance breakdown of NexZNS.",
    16: "Storage utilization with colocated workloads.",
    18: "Performance of F2FS on NexZNS.",
}


def paper_charts(path):
    """Isolate the seven vector charts, leaving the source PDF untouched."""
    result = fitz.open()
    with fitz.open(path) as pdf:
        objects = {key: xref for i in [6, 8, 9, 10]
                   for xref, key, *_ in pdf[i].get_xobjects() if key.startswith("Im")}
        for n in CAPTIONS:
            xref = objects[f"Im{n}"]
            box = pdf.xref_get_key(xref, "BBox")[1]
            left, bottom, w, h = map(float, box[1:-1].split())
            if left != 0 or bottom != 0:
                raise ValueError(f"Unexpected paper coordinates for Figure {n}")
            page = pdf.new_page(width=w, height=h)
            pdf.xref_set_key(page.xref, "Resources", pdf.xref_get_key(xref, "Resources")[1])
            content = pdf.get_new_xref()
            pdf.update_object(content, "<<>>")
            pdf.update_stream(content, pdf.xref_stream(xref))
            page.set_contents(content)
            result.insert_pdf(pdf, from_page=page.number, to_page=page.number)
    return result


def center(page, mid, y, text, size, font="tiro"):
    width = fitz.get_text_length(text, fontname=font, fontsize=size)
    page.insert_text((mid - width / 2, y), text, fontname=font, fontsize=size)


def pair(n, original, redraw, heading, note):
    page_id = list(CAPTIONS).index(n)
    size = original[page_id].rect
    if abs(size.width-redraw[0].rect.width) > .01 or abs(size.height-redraw[0].rect.height) > .01:
        raise ValueError(f"Chart dimensions changed for Figure {n}")
    doc = fitz.open()
    margin, gap, width = 22, 28, 512
    top = 35
    height = size.height * width / size.width
    total = 2 * (width + margin) + gap
    bottom = top + height
    page = doc.new_page(width=total, height=bottom+55)
    for x, caption, src, index in [(margin, "Paper", original, page_id),
                                  (margin+width+gap, heading, redraw, 0)]:
        center(page, x+width/2, 22, caption, 15, "tibo")
        page.show_pdf_page(fitz.Rect(x, top, x+width, bottom), src, index)
    center(page, total/2, bottom + 21, f"Figure {n}.  {CAPTIONS[n]}", 13, "tibo")
    center(page, total/2, bottom + 39, note, 11)
    return doc


class ChartBook:
    def __init__(self, out, paper):
        self.out = Path(out)
        self.original = paper_charts(paper) if paper else None
        self.pairs = fitz.open()
        self.charts = fitz.open()
        self.toc = []

    def add(self, n, name, content, heading, note):
        individual = self.out / f"{name}.pdf"
        with fitz.open(stream=content, filetype="pdf") as chart:
            self.charts.insert_pdf(chart)
            self.toc.append([1, f"Figure {n}   {heading}", len(self.charts)])
            if self.original is None:
                individual.write_bytes(content)
            else:
                with pair(n, self.original, chart, heading, note) as page:
                    self.pairs.insert_pdf(page)
                    page.save(individual, garbage=4, deflate=True)

    def save(self):
        if not self.toc:
            raise ValueError("No plottable data")
        main = self.out / "bar-charts.pdf"
        self.charts.set_toc(self.toc)
        self.charts.save(self.out / "redrawn.pdf" if self.original else main, garbage=4, deflate=True)
        if self.original:
            self.pairs.set_toc(self.toc)
            self.pairs.save(main, garbage=4, deflate=True)
            self.original.close()
        self.charts.close()
        self.pairs.close()
