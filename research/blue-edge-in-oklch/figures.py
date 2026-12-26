"""The figures of ../blue-edge-in-oklch.md, as SVG; `blue_edge.py --figures` runs this.

Each figure has its own light background, so that it reads the same on a light and a dark
page. Colors are #rrggbb, so a screen shows the sRGB ones only as well as it can.
"""
import base64
import math
import os
import struct
import zlib

import blue_edge as be
import spaces as sp

HERE = os.path.dirname(os.path.abspath(__file__))
INK, FAINT, PAGE = '#24292f', '#8c959f', '#f6f8fa'
LINES = {'sRGB': ('#b3261e', ''), 'P3': ('#0b63c5', '7 3'), 'Rec. 2020': ('#1a7f37', '2 3')}


class Picture:
    def __init__(self, name, width, height, title):
        self.name, self.size, self.title, self.parts = name, (width, height), title, []

    def add(self, text):
        self.parts.append(text)

    def text(self, x, y, words, anchor='start', size=12, color=INK, more=''):
        self.add('<text x="%.1f" y="%.1f" text-anchor="%s" font-size="%g" fill="%s"%s>%s</text>'
                 % (x, y, anchor, size, color, more, words))

    def path(self, points, color, dash='', width=1.8, more='fill="none"'):
        d = 'M' + 'L'.join('%.1f %.1f' % p for p in points)
        self.add('<path d="%s" stroke="%s" stroke-width="%g"%s %s/>' % (
            d, color, width, ' stroke-dasharray="%s"' % dash if dash else '', more))

    def dot(self, x, y, color, r=4):
        self.add('<circle cx="%.1f" cy="%.1f" r="%g" fill="%s" stroke="%s"/>'
                 % (x, y, r, color, INK))

    def image(self, x, y, w, h, rows):
        """ROWS of '#rrggbb', drawn W by H."""
        raw = b''.join(b'\0' + bytes.fromhex(''.join(c[1:] for c in r)) for r in rows)

        def chunk(kind, data):
            return (struct.pack('>I', len(data)) + kind + data
                    + struct.pack('>I', zlib.crc32(kind + data)))
        png = (b'\x89PNG\r\n\x1a\n'
               + chunk(b'IHDR', struct.pack('>IIBBBBB', len(rows[0]), len(rows), 8, 2, 0, 0, 0))
               + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))
        self.add('<image x="%g" y="%g" width="%g" height="%g" preserveAspectRatio="none" '
                 'style="image-rendering:pixelated" href="data:image/png;base64,%s"/>'
                 % (x, y, w, h, base64.b64encode(png).decode()))

    def write(self):
        w, h = self.size
        with open(os.path.join(HERE, self.name), 'w') as f:
            f.write('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" width="%d" '
                    'height="%d" font-family="system-ui, sans-serif">\n<title>%s</title>\n'
                    '<rect width="%d" height="%d" rx="6" fill="%s"/>\n%s\n</svg>\n'
                    % (w, h, w, h, self.title, w, h, PAGE, '\n'.join(self.parts)))


class Plot:
    """A box with axes: maps data to the picture."""

    def __init__(self, pic, box, xs, ys, xticks, yticks, xname, yname, form='%g'):
        self.pic, self.box, self.xs, self.ys = pic, box, xs, ys
        x, y, w, h = box
        self.clip = 'c%d' % len(pic.parts)
        pic.add('<clipPath id="%s"><rect x="%g" y="%g" width="%g" height="%g"/></clipPath>'
                % (self.clip, x, y, w, h))
        pic.add('<rect x="%g" y="%g" width="%g" height="%g" fill="#ffffff" stroke="%s"/>'
                % (x, y, w, h, FAINT))
        for t in xticks:
            px = self.at(t, 0)[0]
            pic.path([(px, y + h), (px, y + h + 4)], INK, width=1)
            pic.text(px, y + h + 17, form % t, 'middle', 11)
        for t in yticks:
            py = self.at(0, t)[1]
            pic.path([(x - 4, py), (x, py)], INK, width=1)
            pic.text(x - 7, py + 4, form % t, 'end', 11)
        pic.text(x + w / 2, y + h + 34, xname, 'middle')
        pic.text(x, y - 8, yname)

    def at(self, a, b):
        x, y, w, h = self.box
        return (x + w * (a - self.xs[0]) / (self.xs[1] - self.xs[0]),
                y + h - h * (b - self.ys[0]) / (self.ys[1] - self.ys[0]))

    def line(self, points, color, dash='', width=1.8, fill='none'):
        self.pic.path([self.at(*p) for p in points], color, dash, width,
                      'fill="%s" clip-path="url(#%s)"' % (fill, self.clip))

    def note(self, a, b, words, anchor='start', color=INK, dx=0, dy=0):
        x, y = self.at(a, b)
        self.pic.text(x + dx, y + dy, words, anchor, 12, color)

    def dot(self, a, b, color, r=4):
        self.pic.dot(*self.at(a, b), color, r)


def picked(space, light, hue):
    """The picker's color, at the first exit from sRGB, in hex."""
    c = be.first_exit(space, 'sRGB', light, hue)
    return be.hex_of(be.BACK[space]([light, c * math.cos(math.radians(hue)),
                                     c * math.sin(math.radians(hue))]))


def field():
    pic = Picture('field.svg', 760, 440, 'The picker\'s field, with the edge at blue')
    rows, cols = 50, 300
    pic.text(30, 24, 'Oklch, hue 0 to 360: at each place the color at the first exit from sRGB')
    pic.image(30, 34, 700, 150, [[picked('Oklab', 1 - (r + 0.5) / rows, (c + 0.5) * 360 / cols)
                                  for c in range(cols)] for r in range(rows)])
    for n, (space, name) in enumerate((('Oklab', 'Oklch'), ('CIELAB', 'CIELAB\'s LCh'))):
        light, _, h = be.corner(space, 'sRGB')
        top = 1 if space == 'Oklab' else 100
        x = 30 + n * 360
        pic.text(x, 224, '%s, 25 degrees on each side of blue\'s hue' % name)
        pic.image(x, 234, 340, 170, [[picked(space, top * (1 - (r + 0.5) / 60),
                                             h - 25 + (c + 0.5) * 50 / 100)
                                      for c in range(100)] for r in range(60)])
        y = 234 + 170 * (1 - light / top)
        pic.path([(x + 170, 404), (x + 170, 411)], INK)
        pic.text(x + 170, 425, 'blue\'s hue, %.0f' % h, 'middle', 11)
        pic.path([(x + 341, y), (x + 348, y)], INK)
    pic.text(30, 199, 'lightness goes up; below, the ticks at the right are at blue\'s own '
             'lightness', 'start', 11, '#57606a')
    x = 30 + 700 * 264.06 / 360
    pic.path([(x, 185), (x, 191)], INK)
    pic.text(x + 5, 199, 'hue 264', 'start', 11)
    pic.write()


def curves():
    pic = Picture('chroma-by-hue.svg', 760, 330, 'The first exit against hue near blue')
    wide = Plot(pic, (55, 40, 370, 235), (-30, 30), (0, 110), (-30, -20, -10, 0, 10, 20, 30),
                (0, 25, 50, 75, 100), 'degrees from blue\'s hue in Oklab',
                'first exit, chroma in % of the gamut\'s blue')
    near = Plot(pic, (485, 40, 250, 235), (-1.2, 1.2), (60, 104), (-1.2, -0.6, 0, 0.6, 1.2),
                (60, 70, 80, 90, 100), 'two columns of the picker', 'the same, near')
    for n, (gamut, (color, dash)) in enumerate(LINES.items()):
        green, red = be.walk('Oklab', gamut, 'green'), be.walk('Oklab', gamut, 'red')
        top = max(green, key=lambda p: p[1])
        side = [p for p in reversed(green) if p[2] <= top[2]] + [
            (0, top[1], be.at_degrees(red, top[1]))] + [p for p in red if p[1] > top[1]]
        for plot in (wide, near):
            plot.line([(h, 100 * c) for _, h, c in side], color, dash)
        wide.pic.path([(75, 62 + 18 * n), (105, 62 + 18 * n)], color, dash)
        pic.text(111, 66 + 18 * n, gamut)
        if gamut == 'sRGB':  # the largest chroma, where it is not the first exit
            near.line([(0, 100 * be.at_degrees(green[2:], 0)), (0, 100)]
                      + [(h, 100 * c) for _, h, c in red if h < top[1]], color, width=0.9)
    near.note(0.22, 89, 'the first exit jumps', color=LINES['sRGB'][0])
    near.note(0.06, 80, 'thin: the largest', color=LINES['sRGB'][0])
    near.note(0.06, 77, 'chroma jumps at 0', color=LINES['sRGB'][0])
    near.note(-0.55, 98.5, 'P3 climbs', 'end', LINES['P3'][0])
    pic.write()


def slices(space, name, title):
    pic = Picture(name, 760, 350, title)
    light, c, h = be.corner(space, 'sRGB')
    size = 0.36 if space == 'Oklab' else 145
    lab = 'Oklab' if space == 'Oklab' else 'CIELAB'
    ticks = (-0.3, -0.2, -0.1, 0, 0.1, 0.2) if space == 'Oklab' else (-120, -80, -40, 0, 40, 80)
    plot = Plot(pic, (55, 40, 290, 255), (-0.45 * size, 0.75 * size), (-size, 0.055 * size),
                [t for t in ticks if -0.45 * size < t < 0.75 * size],
                [t for t in ticks if t <= 0], 'a', 'b, at sRGB blue\'s %s lightness' % lab)
    outline = []
    for i in range(240):
        d = h + 0.2 + i * 1.5
        r = be.first_exit(space, 'sRGB', light, d)
        outline.append((r * math.cos(math.radians(d)), r * math.sin(math.radians(d))))
    for i, (p, q) in enumerate(zip(outline, outline[1:] + outline[:1])):
        color = picked(space, light, h + 0.2 + (i + 0.5) * 1.5)
        plot.line([(0, 0), p, q], color, fill=color, width=0.8)
    plot.line(outline + outline[:1], INK, width=1)
    a, b = math.cos(math.radians(h)), math.sin(math.radians(h))
    plot.line([(0, 0), (1.12 * c * a, 1.12 * c * b)], '#ffffff', width=3)
    plot.line([(0, 0), (1.12 * c * a, 1.12 * c * b)], INK, '5 3', 1.4)
    plot.dot(c * a, c * b, '#0000ff')
    plot.note(c * a, c * b, 'blue', 'end' if space == 'Oklab' else 'start',
              dx=-9 if space == 'Oklab' else 9, dy=4)
    lean = space == 'Oklab'
    near = Plot(pic, (430, 40, 300, 255), (-2, 1) if lean else (-10, 5), (60, 105),
                (-2, -1.5, -1, -0.5, 0, 0.5, 1) if lean else (-10, -5, 0, 5), (60, 70, 80, 90, 100),
                'degrees from the ray', 'the same corner unrolled: chroma, % of blue\'s')
    for gamut in ('sRGB', 'P3'):
        color, dash = LINES[gamut]
        green, red = be.walk(space, gamut, 'green'), be.walk(space, gamut, 'red')
        near.line([(d, 100 * r) for _, d, r in reversed(green)] + [
            (d, 100 * r) for _, d, r in red], color, dash)
    near.line([(0, 60), (0, 105)], INK, '5 3', 1.2)
    near.dot(0, 100, '#0000ff')
    if lean:
        near.note(-1.05, 66, 'sRGB: no red', 'start', LINES['sRGB'][0], dx=-68)
        near.note(-1.05, 93, 'P3: no red', 'end', LINES['P3'][0], dx=8)
        near.note(0.2, 90, 'leans over', 'start', LINES['sRGB'][0])
        near.note(0.45, 101.5, 'no green')
    else:
        near.note(-6, 67, 'sRGB', 'start', LINES['sRGB'][0], dx=4)
        near.note(-6, 74, 'P3', 'end', LINES['P3'][0], dx=-6)
    pic.write()


def diagram():
    pic = Picture('hue-lines.svg', 760, 440, 'Lines of one hue from blue in the x, y diagram')
    plot = Plot(pic, (60, 40, 440, 350), (0.12, 0.27), (0.04, 0.27),
                (0.12, 0.15, 0.18, 0.21, 0.24, 0.27), (0.05, 0.10, 0.15, 0.20, 0.25),
                'x', 'y (the CIE 1931 diagram, near blue)')
    for gamut, (_, g, b) in sp.PRIMARIES.items():
        far = (0.3 - b[1]) / (g[1] - b[1])
        plot.line([b, (b[0] + far * (g[0] - b[0]), 0.3)], *LINES[gamut], 2.4)
    styles = {'Oklab': ('#000000', 1.4), 'IPT': ('#8250df', 1.4), 'CAM16-UCS': ('#bf8700', 1.4),
              'CIELAB': ('#bc4c00', 1.4)}
    for space, (color, width) in styles.items():
        for start in ((0.15, 0.06), (0.131, 0.046)):
            if start[1] < 0.05 and space != 'Oklab':
                continue
            plot.line(hue_line(space, start), color, '', width)
    for part, v in zip(('1/4', '2/4', '3/4', 'all'), sp.hung_blue()):
        plot.dot(*sp.xy(v), '#ffffff', 4.5)
        plot.note(*sp.xy(v), part, dx=8, dy=4)
    y = 60
    pic.text(520, y, 'Sides of the gamuts, blue to green')
    for gamut, (color, dash) in LINES.items():
        y += 20
        pic.path([(520, y - 4), (555, y - 4)], color, dash, 2.4)
        pic.text(562, y, gamut)
    y += 34
    pic.text(520, y, 'One hue at one luminance')
    for space, (color, width) in styles.items():
        y += 20
        pic.path([(520, y - 4), (555, y - 4)], color, '', 1.8)
        pic.text(562, y, space)
    y += 34
    pic.dot(526, y - 4, '#ffffff', 4.5)
    pic.text(540, y, 'what observers called')
    pic.text(540, y + 16, 'the same blue, at parts')
    pic.text(540, y + 32, 'of its strength')
    pic.write()


def hue_line(space, start, light=0.1077):
    """The colors of START's hue at one luminance, as points in the x, y diagram. The luminance
    is that of the observers' blues, whose dots stand beside these lines."""
    f = sp.SPACES[space]
    h = be.polar(f(sp.xyz(*start, light)))[1]
    points, x = [start], start[0]
    for i in range(1, 60):
        y = start[1] + i * 0.0045
        lo, hi = x - 0.004, x + 0.03
        for _ in range(40):
            mid = (lo + hi) / 2
            below = be.turn(be.polar(f(sp.xyz(mid, y, light)))[1], h) < 0
            lo, hi = (mid, hi) if below else (lo, mid)
        x = lo
        if x > 0.29 or y > 0.29:
            break
        points.append((x, y))
    return points


def tints():
    rows = ('Oklab', 'JzAzBz', 'CAM16-UCS', 'CIELAB')
    pic = Picture('tints.svg', 760, 40 + 46 * len(rows) + 20, 'Blue made lighter at one hue')
    pic.text(30, 24, 'sRGB blue, made lighter along a line of one hue in four spaces')
    for n, space in enumerate(rows):
        y = 38 + 46 * n
        colors = [be.hex_of(be.tint(space, 0.0725 + 0.88 * (i / 59) ** 1.8)) for i in range(60)]
        pic.image(130, y, 600, 38, [['#0000ff'] * 3 + colors])
        pic.text(120, y + 24, space, 'end')
    pic.write()


def write_all():
    field()
    curves()
    slices('Oklab', 'slice-oklab.svg', 'The slice of sRGB at blue\'s lightness in Oklab')
    slices('CIELAB', 'slice-cielab.svg', 'The slice of sRGB at blue\'s lightness in CIELAB')
    diagram()
    tints()
