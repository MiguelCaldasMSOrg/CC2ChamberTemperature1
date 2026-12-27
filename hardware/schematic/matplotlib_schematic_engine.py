"""Matplotlib-backed schematic primitives and a geometric connectivity check.

The verifier checks drawn endpoints, junction dots, and expected pin groups;
it does not analyze component ratings, PCB layout, or electrical safety.
"""
import html
import itertools
import math
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import Circle as MplCircle
from matplotlib.patches import Polygon as MplPolygon
from matplotlib.patches import Rectangle as MplRectangle

FS = 8.0
EPS = 1e-6


def _color(value, fallback="none"):
    if value is None:
        return fallback
    names = {"k": "#000000", "white": "#ffffff", "none": "none"}
    if value in names:
        return names[value]
    if isinstance(value, str) and value.startswith("#"):
        return value
    try:
        shade = max(0, min(255, round(float(value) * 255)))
        return "#%02x%02x%02x" % (shade, shade, shade)
    except (TypeError, ValueError):
        return fallback


class Rectangle:
    def __init__(self, xy, width, height, fill=True, lw=1, ec="k", fc="none",
                 ls="-", zorder=1, **_):
        self.xy = xy
        self.width = width
        self.height = height
        self.fill = fill
        self.lw = lw
        self.ec = ec
        self.fc = fc
        self.ls = ls
        self.zorder = zorder


class Polygon:
    def __init__(self, points, fill=True, lw=1, ec="k", fc="none", ls="-",
                 zorder=1, **_):
        self.points = points
        self.fill = fill
        self.lw = lw
        self.ec = ec
        self.fc = fc
        self.ls = ls
        self.zorder = zorder


class Circle:
    def __init__(self, xy, radius, fill=True, lw=1, ec=None, fc=None,
                 color=None, ls="-", zorder=1, **_):
        self.xy = xy
        self.radius = radius
        self.fill = fill
        self.lw = lw
        self.ec = ec if ec is not None else color
        self.fc = fc if fc is not None else color
        self.ls = ls
        self.zorder = zorder


class SvgAxis:
    def __init__(self, sheet):
        self.sheet = sheet

    def set_xlim(self, *_):
        return None

    def set_ylim(self, *_):
        return None

    def set_aspect(self, *_):
        return None

    def axis(self, *_):
        return None

    def add_patch(self, patch):
        self.sheet.elements.append((getattr(patch, "zorder", 1), patch))

    def plot(self, xs, ys, **options):
        points = list(zip(xs, ys))
        self.sheet.elements.append((options.get("zorder", 3),
                                    ("line", points, options)))

    def text(self, x, y, value, **options):
        self.sheet.elements.append((options.get("zorder", 6),
                                    ("text", x, y, str(value), options)))

    def annotate(self, text, xy, xytext, arrowprops=None, **options):
        props = arrowprops or {}
        self.sheet.elements.append((options.get("zorder", 3),
                                    ("arrow", xytext, xy, props)))


class SvgFigure:
    def __init__(self, sheet):
        self.sheet = sheet

    def savefig(self, filename, **_):
        self.sheet.save_figure(filename)


class Sheet:
    def __init__(self, title, w=120, h=80, y0=-8):
        self.width = w
        self.height = h
        self.y0 = y0
        self.scale = 20.0
        self.elements = []
        self.pins = []
        self.segs = []
        self.dots = []
        self.title = title
        self.fig = SvgFigure(self)
        self.ax = SvgAxis(self)
        self.ax.set_xlim(0, w)
        self.ax.set_ylim(y0, y0 + h)
        self.ax.set_aspect("equal")
        self.ax.axis("off")
        self.ax.add_patch(Rectangle((0.3, y0 + 0.3), w - 0.6, h - 0.6,
                                    fill=False, lw=0.8, ec="0.5"))
        self.ax.text(1.5, y0 + h - 1.5, title, fontsize=10,
                     fontweight="bold", va="top")

    def _x(self, value):
        return value * self.scale

    def _y(self, value):
        return (self.y0 + self.height - value) * self.scale

    def _stroke_width(self, value):
        return max(0.35, float(value) * self.scale * 10.5 / 72.0)

    def _dash(self, value):
        if value in (None, "-", "solid"):
            return ""
        if value == "--":
            return ' stroke-dasharray="8,5"'
        if value == ":":
            return ' stroke-dasharray="1,4"'
        if isinstance(value, tuple) and len(value) == 2:
            return ' stroke-dasharray="%s"' % ",".join(
                str(float(v) * self.scale) for v in value[1])
        return ""

    def _render_patch(self, patch):
        stroke = _color(patch.ec, "none") if patch.ec is not None else "none"
        fill = _color(patch.fc, "none") if patch.fill else "none"
        width = self._stroke_width(patch.lw)
        dash = self._dash(patch.ls)
        if isinstance(patch, Rectangle):
            x, y = patch.xy
            return ('<rect x="%.2f" y="%.2f" width="%.2f" height="%.2f" '
                    'fill="%s" stroke="%s" stroke-width="%.2f"%s/>' %
                    (self._x(x), self._y(y + patch.height),
                     patch.width * self.scale, patch.height * self.scale,
                     fill, stroke, width, dash))
        if isinstance(patch, Circle):
            x, y = patch.xy
            return ('<circle cx="%.2f" cy="%.2f" r="%.2f" fill="%s" '
                    'stroke="%s" stroke-width="%.2f"%s/>' %
                    (self._x(x), self._y(y), patch.radius * self.scale,
                     fill, stroke, width, dash))
        if isinstance(patch, Polygon):
            points = " ".join("%.2f,%.2f" % (self._x(x), self._y(y))
                              for x, y in patch.points)
            return ('<polygon points="%s" fill="%s" stroke="%s" '
                    'stroke-width="%.2f"%s/>' %
                    (points, fill, stroke, width, dash))
        raise TypeError("unsupported SVG patch: %s" % type(patch).__name__)

    def _render_line(self, points, options):
        if len(points) < 2:
            return ""
        color = _color(options.get("color", options.get("c", "k")), "#000000")
        width = self._stroke_width(options.get("lw", 1.0))
        dash = self._dash(options.get("ls", "-"))
        coords = " ".join("%.2f,%.2f" % (self._x(x), self._y(y))
                          for x, y in points)
        return ('<polyline points="%s" fill="none" stroke="%s" '
                'stroke-width="%.2f" stroke-linecap="round" '
                'stroke-linejoin="round"%s/>' % (coords, color, width, dash))

    def _render_text(self, x, y, value, options):
        fontsize = float(options.get("fontsize", options.get("fs", FS)))
        size = fontsize * self.scale / 7.5
        color = _color(options.get("color", options.get("c", "k")), "#000000")
        anchor = {"left": "start", "center": "middle", "right": "end"}.get(
            options.get("ha", "left"), "start")
        baseline = {"top": "hanging", "center": "central",
                    "bottom": "text-after-edge"}.get(options.get("va", "center"),
                                                     "central")
        lines = value.split("\n")
        px, py = self._x(x), self._y(y)
        bbox = options.get("bbox")
        output = []
        if bbox:
            max_width = max((len(line) for line in lines), default=0) * size * 0.61
            text_height = max(1, len(lines)) * size * 1.2
            pad = 4.0
            bx = px - max_width / 2 if anchor == "middle" else (
                px - max_width if anchor == "end" else px)
            if "pad=" in bbox.get("boxstyle", ""):
                try:
                    pad = float(bbox["boxstyle"].split("pad=", 1)[1].split(",")[0]) * self.scale
                except ValueError:
                    pass
            fill = _color(bbox.get("fc", "white"), "#ffffff")
            stroke = _color(bbox.get("ec", "none"), "none")
            output.append('<rect x="%.2f" y="%.2f" width="%.2f" height="%.2f" '
                          'rx="4" fill="%s" stroke="%s" stroke-width="%.2f"/>' %
                          (bx - pad, py - text_height / 2 - pad,
                           max_width + 2 * pad, text_height + 2 * pad,
                           fill, stroke, self._stroke_width(bbox.get("lw", 0.8))))
        weight = "bold" if options.get("fontweight") == "bold" else "normal"
        style = "italic" if options.get("style") == "italic" else "normal"
        output.append('<text x="%.2f" y="%.2f" fill="%s" font-family="Arial,sans-serif" '
                      'font-size="%.2f" font-weight="%s" font-style="%s" '
                      'text-anchor="%s" dominant-baseline="%s">' %
                      (px, py, color, size, weight, style, anchor, baseline))
        for index, line in enumerate(lines):
            output.append('<tspan x="%.2f" dy="%s">%s</tspan>' %
                          (px, "0" if index == 0 else "%.2f" % (size * 1.1),
                           html.escape(line)))
        output.append("</text>")
        return "".join(output)

    def _render_arrow(self, start, end, props):
        color = _color(props.get("color", "k"), "#000000")
        width = self._stroke_width(props.get("lw", 1.0))
        return ('<line x1="%.2f" y1="%.2f" x2="%.2f" y2="%.2f" '
                'stroke="%s" stroke-width="%.2f" marker-end="url(#arrow)"/>' %
                (self._x(start[0]), self._y(start[1]), self._x(end[0]),
                 self._y(end[1]), color, width))

    def save_figure(self, filename):
        figure, axis = plt.subplots(figsize=(self.width / 10.5, self.height / 10.5))
        axis.set_xlim(0, self.width)
        axis.set_ylim(self.y0, self.y0 + self.height)
        axis.set_aspect("equal")
        axis.axis("off")
        for _, item in sorted(enumerate(self.elements),
                              key=lambda pair: (pair[1][0], pair[0])):
            element = item[1]
            if isinstance(element, Rectangle):
                axis.add_patch(MplRectangle(
                    element.xy, element.width, element.height,
                    fill=element.fill, linewidth=element.lw, edgecolor=element.ec,
                    facecolor=element.fc, linestyle=element.ls, zorder=element.zorder))
            elif isinstance(element, Circle):
                axis.add_patch(MplCircle(
                    element.xy, element.radius, fill=element.fill,
                    linewidth=element.lw, edgecolor=element.ec, facecolor=element.fc,
                    linestyle=element.ls, zorder=element.zorder))
            elif isinstance(element, Polygon):
                axis.add_patch(MplPolygon(
                    element.points, closed=True, fill=element.fill,
                    linewidth=element.lw, edgecolor=element.ec, facecolor=element.fc,
                    linestyle=element.ls, zorder=element.zorder))
            elif element[0] == "line":
                axis.plot([point[0] for point in element[1]],
                          [point[1] for point in element[1]], **element[2])
            elif element[0] == "text":
                options = dict(element[4])
                options.pop("zorder", None)
                options.pop("fs", None)
                axis.text(element[1], element[2], element[3], **options)
            elif element[0] == "arrow":
                axis.annotate("", xy=element[2], xytext=element[1],
                              arrowprops=element[3])
        figure.savefig(filename, dpi=200, bbox_inches="tight")
        plt.close(figure)

    def W(self, *points, draw=True):
        for a, b in zip(points, points[1:]):
            if abs(a[0] - b[0]) > EPS and abs(a[1] - b[1]) > EPS:
                raise ValueError("non-orthogonal wire %s %s" % (a, b))
            self.segs.append((tuple(map(float, a)), tuple(map(float, b))))
        if draw:
            self.ax.plot([point[0] for point in points],
                         [point[1] for point in points], color="k", lw=1.2,
                         solid_capstyle="round", zorder=2)

    def L(self, *points, lw=1.2, c="k", ls="-", z=3):
        self.ax.plot([point[0] for point in points],
                     [point[1] for point in points], color=c, lw=lw,
                     ls=ls, zorder=z)

    def T(self, x, y, text, ha="left", va="center", fs=FS, **options):
        self.ax.text(x, y, text, ha=ha, va=va, fontsize=fs, zorder=6,
                     **options)

    def P(self, ref, pin, x, y):
        self.pins.append((ref + "." + pin, (float(x), float(y))))

    def dot(self, x, y):
        self.dots.append((float(x), float(y)))
        self.ax.add_patch(Circle((x, y), 0.45, color="k", zorder=5))

    def label(self, name, x, y, side="r"):
        ha = {"r": "left", "l": "right", "u": "center", "d": "center"}[side]
        dx = {"r": 0.5, "l": -0.5, "u": 0, "d": 0}[side]
        dy = {"r": 0, "l": 0, "u": 1.3, "d": -1.3}[side]
        self.ax.text(x + dx, y + dy, name, ha=ha, va="center", fontsize=FS - 0.8,
                     zorder=7, bbox=dict(boxstyle="round,pad=0.22", fc="#EAF2FB",
                                         ec="#2B5797", lw=0.8))
        self.pins.append(("NET:" + name, (float(x), float(y))))

    def nc(self, x, y, ref, pin):
        self.L((x - 0.6, y - 0.6), (x + 0.6, y + 0.6))
        self.L((x - 0.6, y + 0.6), (x + 0.6, y - 0.6))
        self.pins.append(("NC:" + ref + "." + pin, (x, y)))

    def gnd(self, x, y):
        self.L((x, y), (x, y - 0.8))
        self.L((x - 1.4, y - 0.8), (x + 1.4, y - 0.8), lw=1.5)
        self.L((x - 0.9, y - 1.35), (x + 0.9, y - 1.35))
        self.L((x - 0.4, y - 1.9), (x + 0.4, y - 1.9))
        self.pins.append(("NET:GND", (float(x), float(y))))

    def save(self, filename):
        self.fig.savefig(filename)

    def nets(self):
        # Connectivity follows the drawing convention: collinear joins connect,
        # while a crossing between different axes needs an explicit junction dot.
        segment_count = len(self.segs)
        parent = list(range(segment_count + len(self.pins)))

        def find(index):
            while parent[index] != index:
                parent[index] = parent[parent[index]]
                index = parent[index]
            return index

        def union(left, right):
            parent[find(left)] = find(right)

        def on(point, a, b):
            return (min(a[0], b[0]) - EPS <= point[0] <= max(a[0], b[0]) + EPS and
                    min(a[1], b[1]) - EPS <= point[1] <= max(a[1], b[1]) + EPS and
                    abs((b[0] - a[0]) * (point[1] - a[1]) -
                        (b[1] - a[1]) * (point[0] - a[0])) < EPS)

        points = {point for segment in self.segs for point in segment}
        points.update(point for _, point in self.pins)
        points.update(self.dots)
        dotset = set(self.dots)
        issues = []
        pin_indices = {}
        for index, (_, point) in enumerate(self.pins):
            pin_indices.setdefault(point, []).append(segment_count + index)

        for point in points:
            containing = [index for index, (a, b) in enumerate(self.segs)
                          if on(point, a, b)]
            endpoints = [index for index in containing
                         if point in self.segs[index]]
            interiors = [index for index in containing if index not in endpoints]
            component_pins = [index for index in pin_indices.get(point, [])
                              if not self.pins[index - segment_count][0].startswith(("NET:", "NC:"))]
            degree = sum(1 if index in endpoints else 2 for index in containing)
            degree += len(component_pins)
            if point in dotset:
                for index in containing[1:]:
                    union(containing[0], index)
            elif containing and all(
                    abs(self.segs[index][0][1] - self.segs[index][1][1]) < EPS
                    for index in containing):
                for index in containing[1:]:
                    union(containing[0], index)
            elif containing and all(
                    abs(self.segs[index][0][0] - self.segs[index][1][0]) < EPS
                    for index in containing):
                for index in containing[1:]:
                    union(containing[0], index)
            elif not interiors and len(endpoints) == 2:
                union(endpoints[0], endpoints[1])
            elif len(endpoints) >= 3:
                issues.append("missing junction dot at %s" % (point,))
            elif endpoints and interiors:
                issues.append("unmarked wire crossing at %s (not connected)" % (point,))

            pins_here = pin_indices.get(point, [])
            if pins_here:
                if point in dotset:
                    attach = containing
                elif not interiors:
                    attach = endpoints
                else:
                    attach = endpoints
                for pin_index in pins_here:
                    for segment_index in attach:
                        union(pin_index, segment_index)
                for pin_index in pins_here[1:]:
                    union(pins_here[0], pin_index)
            if point in dotset and degree < 3:
                issues.append("dot without junction at %s" % (point,))

        endpoint_points = {point for segment in self.segs for point in segment}
        for point in endpoint_points:
            containing = [index for index, (a, b) in enumerate(self.segs)
                          if on(point, a, b)]
            if len(containing) == 1 and point not in pin_indices:
                issues.append("dangling wire end at %s" % (point,))
        for index, (name, point) in enumerate(self.pins):
            if name.startswith("NC:"):
                continue
            if (not any(on(point, a, b) for a, b in self.segs) and
                    len(pin_indices.get(point, [])) == 1):
                issues.append("unconnected pin %s at %s" % (name, point))

        groups = {}
        for index, (name, _) in enumerate(self.pins):
            groups.setdefault(find(segment_count + index), []).append(name)
        return list(groups.values()), issues


def verify(sheets, expected):
    """Merge NET labels across sheets and compare geometry to expected pins.

    This guards schematic transcription errors only; it is not an electrical
    simulation or a safety review.
    """
    all_groups = []
    issues = []
    for sheet in sheets:
        groups, sheet_issues = sheet.nets()
        all_groups += [set(group) for group in groups]
        issues += [sheet.title[:30] + ": " + issue for issue in sheet_issues]
    changed = True
    while changed:
        changed = False
        for i, j in itertools.combinations(range(len(all_groups)), 2):
            if (all_groups[i] and all_groups[j] and
                    any(name.startswith("NET:") and name in all_groups[j]
                        for name in all_groups[i])):
                all_groups[i] |= all_groups[j]
                all_groups[j] = set()
                changed = True
    got = [frozenset(name for name in group
                     if not name.startswith(("NET:", "NC:")))
           for group in all_groups if group]
    got = [group for group in got if len(group) > 1]
    expected_sets = {name: frozenset(pins) for name, pins in expected.items()}
    got_set = set(got)
    expected_set = set(expected_sets.values())
    for name, pins in expected_sets.items():
        if pins not in got_set:
            near = [group for group in got if group & pins]
            issues.append("NET %s expected %s ; found %s" %
                          (name, sorted(pins), [sorted(group) for group in near]))
    for group in got:
        if group not in expected_set:
            issues.append("UNEXPECTED net %s" % sorted(group))
    return issues
