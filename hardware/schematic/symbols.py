"""Schematic symbols that register the same pin coordinates they draw.

Keeping terminals and geometry in one helper lets the netlist verifier compare
the visible circuit with the intended component connections.
"""
from schematic_engine import Circle, Polygon, Rectangle, Sheet as BaseSheet


class Sheet(BaseSheet):
    def vcc(self, x, y, name, direction="u"):
        sign = 1 if direction == "u" else -1
        self.L((x, y), (x, y + sign * 1.0))
        self.L((x - 1.3, y + sign * 1.0), (x + 1.3, y + sign * 1.0), lw=1.6)
        self.T(x, y + sign * 2.1, name, ha="center", fs=6.6,
               color="#7A0000", fontweight="bold")
        self.pins.append(("NET:" + name, (float(x), float(y))))

    def npnm(self, ref, base, cx, label=""):
        bx, by = base
        bar = bx - 1.6
        collector, emitter = (cx, by + 3.5), (cx, by - 3.5)
        self.P(ref, "B", *base)
        self.P(ref, "C", *collector)
        self.P(ref, "E", *emitter)
        self.L(base, (bar, by))
        self.L((bar, by - 2), (bar, by + 2), lw=2)
        self.L((bar, by + 0.9), (cx, by + 2.6))
        self.L((bar, by - 0.9), (cx, by - 2.6))
        self.ax.annotate("", xy=(cx, by - 2.6), xytext=(bar - 0.5, by - 1.2),
                         arrowprops=dict(arrowstyle="-|>", lw=0.9, color="k"))
        self.ax.add_patch(Circle(((bar + cx) / 2 - 0.2, by), 2.9,
                                 fill=False, ec="k", lw=0.9, zorder=1))
        if label:
            self.T(cx - 1.0, by + 4.6, label, ha="right", fs=7.2)

    def term(self, ref, pin, x, y, label=None, lpos="u"):
        self.ax.add_patch(Circle((x, y), 0.65, fc="white", ec="k", lw=1.2, zorder=6))
        self.P(ref, pin, x, y)
        if label:
            self.T(x, y + (2 if lpos == "u" else -2), label,
                   ha="center", fs=7.2)

    def _two(self, ref, p1, p2, pins, body, label, side):
        x1, y1 = p1
        x2, y2 = p2
        self.P(ref, pins[0], x1, y1)
        self.P(ref, pins[1], x2, y2)
        vertical = abs(x1 - x2) < 1e-6
        if vertical:
            middle = (y1 + y2) / 2
            half = min(2.5, abs(y1 - y2) / 2 - 0.4)
            sign = 1 if y1 > y2 else -1
            self.L((x1, y1), (x1, middle + sign * half))
            self.L((x1, middle - sign * half), (x1, y2))
        else:
            middle = (x1 + x2) / 2
            half = min(2.5, abs(x1 - x2) / 2 - 0.4)
            sign = 1 if x2 > x1 else -1
            self.L((x1, y1), (middle - sign * half, y1))
            self.L((middle + sign * half, y1), (x2, y2))
        body(vertical, middle, half)
        if label:
            if vertical:
                self.T(x1 + (1.6 if side == "r" else -1.6), middle, label,
                       ha="left" if side == "r" else "right", fs=7.2)
            else:
                self.T(middle, y1 + (1.6 if side == "u" else -1.6), label,
                       ha="center", va="bottom" if side == "u" else "top", fs=7.2)

    def R(self, ref, p1, p2, label="", side="r", kind="res"):
        x0, y0 = p1

        def body(vertical, middle, half):
            if vertical:
                xy, size = (x0 - 0.9, middle - half), (1.8, 2 * half)
            else:
                xy, size = (middle - half, y0 - 0.9), (2 * half, 1.8)
            self.ax.add_patch(Rectangle(xy, *size, fc="white", ec="k",
                                        lw=1.2, zorder=4))
            if kind == "fuse":
                points = ((x0, middle - half), (x0, middle + half)) if vertical else (
                    (middle - half, y0), (middle + half, y0))
                self.L(*points, z=5)
            if kind == "mov":
                if vertical:
                    self.L((x0 - 1.5, middle - half - 0.6),
                           (x0 - 0.9, middle - half - 0.6),
                           (x0 + 0.9, middle + half + 0.6),
                           (x0 + 1.5, middle + half + 0.6), z=5)
                else:
                    self.L((middle - half - 0.6, y0 + 1.5),
                           (middle - half - 0.6, y0 + 0.9),
                           (middle + half + 0.6, y0 - 0.9),
                           (middle + half + 0.6, y0 - 1.5), z=5)

        self._two(ref, p1, p2, ("1", "2"), body, label, side)

    def C(self, ref, p1, p2, label="", side="r", polar=False):
        x0, y0 = p1

        def body(vertical, middle, _):
            if vertical:
                self.L((x0, p1[1]), (x0, middle + 0.5))
                self.L((x0, middle - 0.5), (x0, p2[1]))
                self.L((x0 - 1.5, middle + 0.5), (x0 + 1.5, middle + 0.5), lw=2, z=5)
                self.L((x0 - 1.5, middle - 0.5), (x0 + 1.5, middle - 0.5), lw=2, z=5)
                if polar:
                    self.T(x0 - 1.9, middle + 1.5, "+", fs=7)
            else:
                self.L((p1[0], y0), (middle - 0.5, y0))
                self.L((middle + 0.5, y0), (p2[0], y0))
                self.L((middle - 0.5, y0 - 1.5), (middle - 0.5, y0 + 1.5), lw=2, z=5)
                self.L((middle + 0.5, y0 - 1.5), (middle + 0.5, y0 + 1.5), lw=2, z=5)
                if polar:
                    self.T(middle - 1.6, y0 + 1.8, "+", fs=7)

        self._two(ref, p1, p2, ("+", "-") if polar else ("1", "2"),
                  body, label, side)

    def D(self, ref, anode, cathode, label="", side="r", kind="diode"):
        (x1, y1), (x2, y2) = anode, cathode
        vertical = abs(x1 - x2) < 1e-6
        middle = (y1 + y2) / 2 if vertical else (x1 + x2) / 2
        self.P(ref, "A", x1, y1)
        self.P(ref, "K", x2, y2)
        if vertical:
            direction = 1 if y2 > y1 else -1
            base, tip = middle - direction * 1.1, middle + direction * 1.0
            self.L((x1, y1), (x1, base))
            self.L((x1, tip), (x2, y2))
            self.ax.add_patch(Polygon([(x1 - 1.2, base), (x1 + 1.2, base),
                                       (x1, tip)], fc="white", ec="k", lw=1.2, zorder=4))
            self.L((x1 - 1.2, tip), (x1 + 1.2, tip), lw=1.5, z=5)
        else:
            direction = 1 if x2 > x1 else -1
            base, tip = middle - direction * 1.1, middle + direction * 1.0
            self.L((x1, y1), (base, y1))
            self.L((tip, y1), (x2, y2))
            self.ax.add_patch(Polygon([(base, y1 - 1.2), (base, y1 + 1.2),
                                       (tip, y1)], fc="white", ec="k", lw=1.2, zorder=4))
            self.L((tip, y1 - 1.2), (tip, y1 + 1.2), lw=1.5, z=5)
        if label:
            if vertical:
                x = x1 + (1.8 if side == "r" else -1.8)
                self.T(x, middle, label, ha="left" if side == "r" else "right", fs=7.2)
            else:
                self.T(middle, y1 + (1.8 if side == "u" else -1.8), label,
                       ha="center", va="bottom" if side == "u" else "top", fs=7.2)

    def coil(self, ref, p1, p2, label="", side="r"):
        x0 = p1[0]
        middle = (p1[1] + p2[1]) / 2
        self.P(ref, "1", *p1)
        self.P(ref, "2", *p2)
        self.L(p1, (x0, middle + 3))
        self.L((x0, middle - 3), p2)
        self.ax.add_patch(Rectangle((x0 - 1.5, middle - 3), 3, 6,
                                    fc="white", ec="k", lw=1.2, zorder=4))
        self.L((x0 - 1.5, middle - 3), (x0 + 1.5, middle + 3), z=5)
        if label:
            self.T(x0 + (2.2 if side == "r" else -2.2), middle, label,
                   ha="left" if side == "r" else "right", fs=7.2)

    def contact(self, ref, p1, p2, label=""):
        self.P(ref, "1", *p1)
        self.P(ref, "2", *p2)
        for point in (p1, p2):
            self.ax.add_patch(Circle(point, 0.55, fc="white", ec="k", zorder=5))
        if abs(p1[1] - p2[1]) < 1e-6:
            self.L((p1[0] + 0.5, p1[1] + 0.2), (p2[0] - 0.3, p2[1] + 1.8), lw=1.4)
        else:
            top, bottom = (p1, p2) if p1[1] > p2[1] else (p2, p1)
            self.L((top[0], top[1] - 0.5), (top[0] + 1.8, bottom[1] + 0.4), lw=1.4)
        if label:
            self.T((p1[0] + p2[0]) / 2, p1[1] + 3, label, ha="center", fs=7.2)

    def npn(self, ref, base, cx, label=""):
        bx, by = base
        bar = bx + 1.6
        collector, emitter = (cx, by + 3.5), (cx, by - 3.5)
        self.P(ref, "B", *base)
        self.P(ref, "C", *collector)
        self.P(ref, "E", *emitter)
        self.L(base, (bar, by))
        self.L((bar, by - 2), (bar, by + 2), lw=2)
        self.L((bar, by + 0.9), (cx, by + 2.6))
        self.L((bar, by - 0.9), (cx, by - 2.6))
        self.ax.annotate("", xy=(cx, by - 2.6), xytext=(bar + 0.5, by - 1.2),
                         arrowprops=dict(arrowstyle="-|>", lw=0.9, color="k"))
        self.ax.add_patch(Circle(((bar + cx) / 2 + 0.2, by), 2.9,
                                 fill=False, ec="k", lw=0.9, zorder=1))
        if label:
            self.T(cx + 1.0, by + 4.6, label, fs=7.2)

    def triac(self, ref, mt2, mt1, label=""):
        x1, y = mt2
        x2, _ = mt1
        gate = (x2 - 1.2, y - 5)
        self.P(ref, "MT2", *mt2)
        self.P(ref, "MT1", *mt1)
        self.P(ref, "G", *gate)
        left, right = x1 + 2.5, x2 - 2.5
        self.L(mt2, (left, y))
        self.L((right, y), mt1)
        self.L((left, y - 2.4), (left, y + 2.4), lw=1.6)
        self.L((right, y - 2.4), (right, y + 2.4), lw=1.6)
        self.ax.add_patch(Polygon([(left, y + 2.2), (left, y + 0.15),
                                   (right, y + 1.15)], fc="white", ec="k", lw=1.1, zorder=4))
        self.ax.add_patch(Polygon([(right, y - 2.2), (right, y - 0.15),
                                   (left, y - 1.15)], fc="white", ec="k", lw=1.1, zorder=4))
        self.L((right, y - 1.6), (gate[0], y - 3), gate)
        self.T(x1, y + 3.6, "MT2", fs=6.5)
        self.T(x2, y + 3.6, "MT1", ha="right", fs=6.5)
        self.T(gate[0] + 0.6, gate[1] + 0.3, "G", fs=6.5)
        if label:
            self.T(gate[0] - 1.4, y - 6.5, label, ha="right", va="top", fs=7.2)
        return gate

    def nmos(self, ref, x, y, side, label=""):
        drain, source, gate = (x, y + 4), (x, y - 4), (x + side * 4, y)
        self.P(ref, "D", *drain)
        self.P(ref, "S", *source)
        self.P(ref, "G", *gate)
        gx, cx = x + side * 2.4, x + side * 1.4
        self.L(gate, (gx, y))
        self.L((gx, y - 2.4), (gx, y + 2.4), lw=1.6)
        for a, b in ((y + 1.6, y + 2.6), (y - 0.5, y + 0.5), (y - 2.6, y - 1.6)):
            self.L((cx, a), (cx, b), lw=1.6)
        self.L((cx, y + 2.1), (x, y + 2.1))
        self.L((cx, y - 2.1), (x, y - 2.1))
        self.L((x, y), (x, y - 2.1))
        self.ax.annotate("", xy=(cx + 0.1 * side, y), xytext=(x, y),
                         arrowprops=dict(arrowstyle="-|>", lw=0.9, color="k"))
        dx = x - side * 1.8
        self.L((x, y + 3.2), (dx, y + 3.2), (dx, y + 0.9))
        self.L((dx, y - 0.9), (dx, y - 3.2), (x, y - 3.2))
        self.ax.add_patch(Polygon([(dx - 0.8, y - 0.9), (dx + 0.8, y - 0.9),
                                   (dx, y + 0.5)], fc="white", ec="k", lw=1, zorder=4))
        self.L((dx - 0.8, y + 0.6), (dx + 0.8, y + 0.6), lw=1.2)
        if label:
            self.T(dx - side * 1.2, y, label, ha="right" if side > 0 else "left", fs=7.5)

    def switch_nc(self, ref, top, bottom, label=""):
        self.P(ref, "1", *top)
        self.P(ref, "2", *bottom)
        for point in (top, bottom):
            self.ax.add_patch(Circle(point, 0.55, fc="white", ec="k", zorder=5))
        self.L((top[0], top[1] - 0.5), (top[0] + 1.6, bottom[1] - 0.3), lw=1.4)
        if label:
            self.T(top[0] + 2.2, (top[1] + bottom[1]) / 2, label, fs=6.8)

    def box(self, ref, x0, y0, x1, y1, title, pins, fc="#FFF8E6",
            tfs=7.6, sub=None, ty=None):
        self.ax.add_patch(Rectangle((x0, y0), x1 - x0, y1 - y0,
                                    fc=fc, ec="k", lw=1.3, zorder=1))
        self.T((x0 + x1) / 2, ty if ty is not None else y0 + 0.72 * (y1 - y0),
               title, ha="center", fs=tfs, fontweight="bold")
        if sub:
            self.T((x0 + x1) / 2, y0 + 0.25 * (y1 - y0), sub,
                   ha="center", fs=6.3, style="italic")
        for pin, (x, y, text, position) in pins.items():
            self.P(ref, pin, x, y)
            offsets = {"t": (0, -1.4), "b": (0, 1.4), "l": (1.0, 0), "r": (-1.0, 0)}
            aligns = {"t": "center", "b": "center", "l": "left", "r": "right"}
            dx, dy = offsets[position]
            self.T(x + dx, y + dy, text, ha=aligns[position], fs=6.4)

    def barrier(self, y, x0, x1, text_xy):
        self.L((x0, y), (x1, y), c="#C00000", ls=(0, (6, 3)), lw=1.6, z=1)
        self.T(*text_xy, "ISOLATION BARRIER\nreinforced, >= 8 mm creepage\n+ milled slot",
               fs=6.6, color="#C00000")
