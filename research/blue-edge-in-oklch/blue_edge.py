#!/usr/bin/env python3
"""Why a picker that goes out from grey to the end of the gamut has a hard edge at blue.

  blue_edge.py            print every number that ../blue-edge-in-oklch.md quotes
  blue_edge.py --figures  the same, and write the figures beside this file

Standard library only. The spaces and their sources are in spaces.py, the figures in
figures.py.
"""
import math
import os
import sys
import time

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import spaces as sp  # noqa: E402  (after the path)
from spaces import GAMUTS, PRIMARIES, SPACES, mul  # noqa: E402

CORNERS = {'red': (1, 0, 0), 'yellow': (1, 1, 0), 'green': (0, 1, 0), 'cyan': (0, 1, 1),
           'blue': (0, 0, 1), 'magenta': (1, 0, 1)}
COLUMN = 1.2  # degrees in one column of the picker that showed the edge


def polar(lab):
    return math.hypot(lab[1], lab[2]), math.degrees(math.atan2(lab[2], lab[1])) % 360


def turn(h, start):
    """The angle from START to H, from -180 to 180."""
    return (h - start + 540) % 360 - 180


def corner(space, gamut, name='blue'):
    lab = SPACES[space](mul(GAMUTS[gamut], CORNERS[name]))
    return (lab[0], *polar(lab))


# ---- Where a ray of one lightness and hue is inside the gamut, exactly.
#
# Along the ray each cone value of Oklab is a straight line in the chroma, cubed, so each light
# of the screen is a cubic in the chroma, and the ray crosses the gamut's walls at its roots.
# CIELAB is built the same way, but for a straight piece near black.

BACK = {'Oklab': sp.oklab_to_xyz, 'CIELAB': sp.cielab_to_xyz}
FROM_XYZ = {name: sp.inverse(m) for name, m in GAMUTS.items()}
KINK = 6 / 29  # CIELAB is a cube above this and a straight line below


def cubics(space, gamut, light, hue, m1=sp.OKLAB_M1, m2=sp.OKLAB_M2):
    """[(from, to, three cubics)]: red, green and blue light as polynomials in the chroma."""
    c, s = math.cos(math.radians(hue)), math.sin(math.radians(hue))
    if space == 'Oklab':
        lines = [(r[0] * light, r[1] * c + r[2] * s) for r in sp.inverse(m2)]
        weights, ends = sp.matmul(FROM_XYZ[gamut], sp.inverse(m1)), [0, 1]
    else:
        y = (light + 16) / 116
        lines = [(y, c / 500), (y, 0.0), (y, -s / 200)]
        weights = [[t * w for t, w in zip(r, sp.WHITE)] for r in FROM_XYZ[gamut]]
        bends = ((KINK - p) / q for p, q in lines if q)
        ends = sorted([0, 400] + [t for t in bends if 0 < t < 400])
    out = []
    for lo, hi in zip(ends, ends[1:]):
        cones = []
        for p, q in lines:
            if space == 'Oklab' or p + q * (lo + hi) / 2 > KINK:
                cones.append((p ** 3, 3 * p * p * q, 3 * p * q * q, q ** 3))
            else:
                cones.append((3 * KINK ** 2 * (p - 4 / 29), 3 * KINK ** 2 * q, 0, 0))
        out.append((lo, hi, [[sum(r[j] * cones[j][n] for j in range(3)) for n in range(4)]
                             for r in weights]))
    return out


def value(p, x):
    return ((p[3] * x + p[2]) * x + p[1]) * x + p[0]


def roots(p, lo, hi):
    """Where the cubic P is 0 between LO and HI: one halving in each piece that only rises or
    only falls."""
    a, b, c = 3 * p[3], 2 * p[2], p[1]
    root, turns = b * b - 4 * a * c, []
    if root > 0:
        q = -(b + math.copysign(math.sqrt(root), b)) / 2
        turns = [n / d for n, d in ((q, a), (c, q)) if d]
    cuts = [lo] + sorted(t for t in turns if lo < t < hi) + [hi]
    out = []
    for x, y in zip(cuts, cuts[1:]):
        rises = value(p, x) < 0
        if rises == (value(p, y) < 0):
            continue
        for _ in range(48):
            mid = (x + y) / 2
            x, y = (mid, y) if (value(p, mid) < 0) == rises else (x, mid)
        out.append((x + y) / 2)
    return out


def inside(space, gamut, light, hue, *matrices):
    """[[from, to]]: the chromas at which the ray is inside the gamut, from grey outwards. A
    corner that the ray only touches is a piece without length."""
    out = []
    for lo, hi, lights in cubics(space, gamut, light, hue, *matrices):
        cuts = {lo, hi}
        for p in lights:
            cuts.update(roots(p, lo, hi) + roots([p[0] - 1] + p[1:], lo, hi))
        cuts = sorted(cuts)

        def fits(x, slack, all_three=lights):
            return all(-slack <= value(p, x) <= 1 + slack for p in all_three)
        for x, y in zip(cuts, cuts[1:]):
            if fits((x + y) / 2, 0):
                if out and out[-1][1] >= x - 1e-12:
                    out[-1][1] = y
                else:
                    out.append([x, y])
            elif fits(y, 1e-9) and (not out or y - out[-1][1] > 1e-6):
                out.append([y, y])
    return out


def first_exit(space, gamut, light, hue):
    """The chroma at which the way out from grey leaves the gamut: what the picker shows."""
    return inside(space, gamut, light, hue)[0][1]


def largest(space, gamut, light, hue):
    """The largest chroma that the gamut has there, beyond a gap or not."""
    return inside(space, gamut, light, hue)[-1][1]


# ---- The gamut's side at one lightness, walked from a corner: works in any space.

def side(space, gamut, light, share, other):
    """The color of lightness LIGHT that is blue and SHARE of OTHER ('green' or 'red')."""
    f, m = SPACES[space], GAMUTS[gamut]
    rgb = [0, share, 1 - share] if other == 'green' else [share, 0, 1 - share]
    lo, hi = 0.0, 1 / max(rgb)
    for _ in range(50):
        mid = (lo + hi) / 2
        lo, hi = (mid, hi) if f(mul(m, [mid * t for t in rgb]))[0] < light else (lo, mid)
    return [hi * t for t in rgb]


def walk(space, gamut, other, light=None):
    """(share, degrees from blue's hue, chroma as a part of blue's) along a side."""
    top, blue_c, blue_h = corner(space, gamut)
    light = top if light is None else light
    out = [(0.0, 0.0, 1.0)]
    for s in (1e-5 * 1.045 ** i for i in range(262)):
        if s > 0.98:
            break
        c, h = polar(SPACES[space](mul(GAMUTS[gamut], side(space, gamut, light, s, other))))
        out.append((s, turn(h, blue_h), c / blue_c))
    return out


def at_degrees(points, degrees):
    """The chroma where the side last crosses DEGREES from blue's hue (the first exit)."""
    found = None
    for (_, h0, c0), (_, h1, c1) in zip(points, points[1:]):
        if min(h0, h1) <= degrees <= max(h0, h1) and h0 != h1:
            found = c0 + (c1 - c0) * (degrees - h0) / (h1 - h0)
    return found


# ---- The closed form.

def gradient(f, v, direction):
    e = 1e-6
    plus = f([a + e * b for a, b in zip(v, direction)])
    minus = f([a - e * b for a, b in zip(v, direction)])
    return [(p - m) / (2 * e) for p, m in zip(plus, minus)]


def column(gamut, i):
    return [GAMUTS[gamut][r][i] for r in range(3)]


def tangents(space, gamut, name):
    """The two sides of the slice at a corner's own lightness: (channels that move, chroma in
    % of the corner's per degree of hue, degrees turned)."""
    f, rgb = SPACES[space], CORNERS[name]
    v = mul(GAMUTS[gamut], rgb)
    lab = f(v)
    c, h = polar(lab)
    r = (math.cos(math.radians(h)), math.sin(math.radians(h)))
    grads = [[(1 - 2 * rgb[i]) * g for g in gradient(f, v, column(gamut, i))] for i in range(3)]
    out = []
    for i in range(3):
        for j in range(i):
            if grads[i][0] * grads[j][0] >= 0:
                continue
            wi, wj = abs(grads[j][0]), abs(grads[i][0])
            d = [wi * a + wj * b for a, b in zip(grads[i], grads[j])]
            radial = (d[1] * r[0] + d[2] * r[1]) / c * 100
            around = math.degrees((d[2] * r[0] - d[1] * r[1]) / c)
            out.append(('RGB'[j] + 'RGB'[i], radial / around, around))
    return sorted(out, key=lambda o: o[2])


def hue_covector(m1, m2, exponent, v):
    """n of the plane n . XYZ = 0 that touches, along the ray of V, the surface of the colors
    with V's hue, for a space that is matrix, power, matrix."""
    lms = mul(m1, v)
    lab = mul(m2, [sp.power(t, exponent) for t in lms])
    k = [lab[1] * m2[2][i] - lab[2] * m2[1][i] for i in range(3)]
    return [sum(k[i] * abs(lms[i]) ** (exponent - 1) * m1[i][j] for i in range(3))
            for j in range(3)]


def line_angle(n, at):
    """The direction in the x, y diagram, in degrees, of the line n . (x, y, 1 - x - y) = 0."""
    assert abs(n[0] * at[0] + n[1] * at[1] + n[2] * (1 - at[0] - at[1])) < 1e-9 * max(map(abs, n))
    return math.degrees(math.atan2(n[2] - n[0], n[1] - n[2])) % 180


def direction(space, at):
    """The same for any space, from its hue's slope in x and y at the space's own lightness."""
    f, e = SPACES[space], 1e-5
    bright = {0.060: 0.075, 0.046: 0.059}[at[1]]  # about the luminance of the gamut's blue
    lab = f(sp.xyz(*at, bright))
    light, h = lab[0], polar(lab)[1]

    def slope(x, y):
        lo, hi = bright * 0.9, bright * 1.1
        for _ in range(60):
            mid = (lo + hi) / 2
            lo, hi = (mid, hi) if f(sp.xyz(x, y, mid))[0] < light else (lo, mid)
        return turn(polar(f(sp.xyz(x, y, lo)))[1], h)
    return math.degrees(math.atan2(-slope(at[0] + e, at[1]), slope(at[0], at[1] + e))) % 180


def angle_to(p, q):
    return math.degrees(math.atan2(q[1] - p[1], q[0] - p[0])) % 180


# ---- What is printed.

def say(title):
    print('\n' + title)


def the_edge():
    say('1. The first exit at blue\'s own lightness, by degrees from its hue')
    offsets = (-10, -5, -2, -1, -0.1, 0.1, 0.5, 1, 2, 5, 10)
    print('  %-17s' % '' + ' '.join('%6g' % d for d in offsets))
    for space in ('Oklab', 'CIELAB'):
        for gamut in GAMUTS:
            light, c, h = corner(space, gamut)
            row = [first_exit(space, gamut, light, h + d) for d in offsets]
            print('  %-6s %-9s ' % (space, gamut)
                  + ' '.join('%6.*f' % (3 if space == 'Oklab' else 1, t) for t in row)
                  + '   blue: L %.4g C %.4g h %.2f' % (light, c, h))
    say('   The first exit and the largest chroma in Oklab, where they differ')
    for gamut in ('sRGB', 'Rec. 2020'):
        light, c, h = corner('Oklab', gamut)
        for d in (-0.1, -0.001, 0, 0.001, 0.01, 0.1, 0.15, 0.25):
            pieces = inside('Oklab', gamut, light, h + d)
            print('  %-9s %+6.3f degrees: first exit %.4f (%.1f %%), largest %.4f (%.1f %%)' % (
                gamut, d, pieces[0][1], 100 * pieces[0][1] / c, pieces[-1][1],
                100 * pieces[-1][1] / c))
    light, c, h = corner('Oklab', 'sRGB')
    lab = [t * 0.29 / c for t in sp.oklab(mul(GAMUTS['sRGB'], (0, 0, 1)))]
    rgb = mul(FROM_XYZ['sRGB'], sp.oklab_to_xyz([light, lab[1], lab[2]]))
    print('  on blue\'s own ray at chroma 0.29, linear RGB is %.5f %.5f %.5f' % tuple(rgb))
    cross_check()
    say('   The steepest slope of the first exit (chroma per degree, and % of blue\'s) by the '
        'interval it is taken over')
    widths = (COLUMN, 0.1, 0.01, 0.001)
    print('  %-17s' % '' + ' '.join('%15g' % w for w in widths))
    for space in ('Oklab', 'CIELAB'):
        for gamut in GAMUTS:
            print('  %-6s %-9s ' % (space, gamut) + ' '.join(
                '%8.*f (%3.0f%%)' % (3 if space == 'Oklab' else 1, *steepest(space, gamut, w))
                for w in widths))


def cross_check():
    """The roots against the walk along the sides, and against CSS's matrices."""
    worst = 0
    for space in ('Oklab', 'CIELAB'):
        for gamut in GAMUTS:
            light, c, h = corner(space, gamut)
            for other in ('green', 'red'):
                for _, d, part in walk(space, gamut, other)[1:]:
                    if abs(d) < 40:
                        ends = [e for piece in inside(space, gamut, light, h + d) for e in piece]
                        worst = max(worst, min(abs(e / c - part) for e in ends))
    print('  the roots and the walk along the sides differ by at most %.1g of blue\'s chroma'
          % worst)
    assert worst < 1e-6
    worst = 0
    for gamut in GAMUTS:
        light, _, h = corner('Oklab', gamut)
        blue = sp.oklab(mul(GAMUTS[gamut], (0, 0, 1)), sp.CSS_M1, sp.CSS_M2)
        for d in (-5, -1, -0.1, 0.1, 0.5, 5):
            other = inside('Oklab', gamut, blue[0], polar(blue)[1] + d, sp.CSS_M1, sp.CSS_M2)
            worst = max(worst, abs(other[0][1] - first_exit('Oklab', gamut, light, h + d)))
    print('  with CSS\'s matrices the first exits change by at most %.5f' % worst)


def steepest(space, gamut, width):
    """The steepest rise of the first exit over WIDTH degrees within 3 degrees of blue, a slope
    and its % of blue's chroma. From the walked sides, so that it is exact at a small width."""
    c = corner(space, gamut)[1]
    green, red = walk(space, gamut, 'green'), walk(space, gamut, 'red')
    lean = max(p[1] for p in green)

    def reach(d):
        return at_degrees(green, d) if d <= lean and at_degrees(green, d) else at_degrees(red, d)
    starts = [-3 + i * 0.05 for i in range(120)] + [
        lean - width * i / 20 for i in range(21)] + [-width * i / 20 for i in range(1, 21)]
    best = max(abs(reach(s + width) - reach(s)) for s in starts if s > -3) / width
    return best * c, 100 * best


def the_fold():
    say('2. The fold in Oklab: how far the green side leans over blue\'s hue, and the two jumps')
    for gamut in GAMUTS:
        green, red = walk('Oklab', gamut, 'green'), walk('Oklab', gamut, 'red')
        top = max(green, key=lambda p: p[1])
        if top[1] <= 0:
            print('  %-9s no fold' % gamut)
            continue
        print('  %-9s leans %.2f degrees; green light is %.2f %% there; the first exit jumps there '
              'from %.0f to %.0f %% of blue\'s chroma, the largest chroma at blue\'s hue from '
              '%.0f to 100 %%' % (gamut, top[1], 100 * top[0], 100 * top[2],
                                 100 * at_degrees(red, top[1]), 100 * at_degrees(green[2:], 0)))
    say('   Is there another? 80 by 80 colors on every wall of the gamut, looked at along the ray '
        'from grey')
    for gamut in GAMUTS:
        blue_h = corner('Oklab', gamut)[2]
        back = [v for v in walls() if not faces_out(gamut, v)]
        hues = [turn(polar(sp.oklab(mul(GAMUTS[gamut], v)))[1], blue_h) for v in back]
        print('  %-9s %d of them face inwards%s' % (gamut, len(back), back and (
            ', all without red: %s; %.2f to %.2f degrees from blue\'s hue'
            % (all(v[0] == 0 for v in back), min(hues), max(hues))) or ''))


def walls(n=80):
    """Colors on the six walls of a gamut, closer together towards the edges of each."""
    parts = [(1 - math.cos(math.pi * (i + 0.5) / n)) / 2 for i in range(n)]
    for wall in range(3):
        for end in (0, 1):
            for p in parts:
                for q in parts:
                    rgb = [p, q]
                    rgb.insert(wall, end)
                    yield rgb


def faces_out(gamut, rgb):
    """Whether a step away from grey, at one Oklab lightness and hue, leaves the gamut here.
    Next to white, where Oklab's grey is off by 4e-5, there is no telling: yes."""
    lms = mul(sp.OKLAB_M1, mul(GAMUTS[gamut], rgb))
    lab = mul(sp.OKLAB_M2, [t ** (1 / 3) for t in lms])
    if math.hypot(lab[1], lab[2]) < 1e-3:
        return True
    step = [r[1] * lab[1] + r[2] * lab[2] for r in sp.OKLAB_M2_INVERSE]
    lights = mul(FROM_XYZ[gamut], mul(sp.OKLAB_M1_INVERSE,
                                      [d * t ** (2 / 3) for d, t in zip(step, lms)]))
    wall = next(i for i, t in enumerate(rgb) if t in (0, 1))
    return lights[wall] < 0 if rgb[wall] == 0 else lights[wall] > 0


def picked(light, hue):
    c = first_exit('Oklab', 'sRGB', light, hue)
    return sp.oklab_to_xyz([light, c * math.cos(math.radians(hue)),
                            c * math.sin(math.radians(hue))])


def differences(va, vb):
    return (math.dist(sp.oklab(va), sp.oklab(vb)), sp.ciede2000(sp.cielab(va), sp.cielab(vb)),
            math.dist(sp.cam16_ucs(va), sp.cam16_ucs(vb)), math.dist(sp.jzazbz(va), sp.jzazbz(vb)))


def the_sides():
    say('3. How strong is the other side? Pairs of sRGB colors at blue\'s Oklab lightness')
    light, c, h = corner('Oklab', 'sRGB')
    lean = max(p[1] for p in walk('Oklab', 'sRGB', 'green'))
    pairs = [('across the jump, 0.02 degrees', lean - 0.01, lean + 0.01),
             ('at blue\'s hue, first exit and blue', 0, None),
             ('one degree with the jump in it', lean - 0.5, lean + 0.5),
             ('the degree before the jump', lean - 1.01, lean - 0.01),
             ('the degree from -5', -5, -4), ('the degree from +5', 5, 6),
             ('from -5 to just past the jump', -5, lean + 0.01),
             ('from just past the jump to +5', lean + 0.01, 5)]
    print('  %-33s %7s %9s %10s %8s' % ('', 'Oklab', 'CIEDE2000', 'CAM16-UCS', 'JzAzBz'))
    for name, p, q in pairs:
        va = picked(light, h + p)
        vb = mul(GAMUTS['sRGB'], (0, 0, 1)) if q is None else picked(light, h + q)
        print('  %-33s %7.3f %9.2f %10.2f %8.4f   %s %s' % (
            name, *differences(va, vb), hex_of(va), hex_of(vb)))
    va, vb = picked(light, h + lean - 0.01), picked(light, h + lean + 0.01)
    for s, f in SPACES.items():
        (ca, ha), (cb, hb) = polar(f(va)), polar(f(vb))
        print('    the pair across the jump in %-9s: chroma %.4g and %.4g (%.0f %% more), hue '
              '%.1f and %.1f' % (s, ca, cb, 100 * cb / ca - 100, ha, hb))
    row = [picked(light, d) for d in range(361)]
    steps = sorted((sp.ciede2000(sp.cielab(a), sp.cielab(b)), d)
                   for d, (a, b) in enumerate(zip(row, row[1:])))
    print('  CIEDE2000 of one degree along the row: median %.2f, largest %.2f at %d, next away '
          'from blue %.2f at %d' % (steps[180][0], *steps[-1],
                                    *[r for r in steps if abs(r[1] - 264) > 6][-1]))


def the_condition():
    say('4. The closed form: which way the line of blue\'s hue leaves blue in the x, y diagram')
    for gamut, (_, green, blue) in PRIMARIES.items():
        n = hue_covector(sp.OKLAB_M1, sp.OKLAB_M2, 1 / 3, sp.xyz(*blue))
        line, edge = line_angle(n, blue), angle_to(blue, green)
        x = blue[0] + (green[1] - blue[1]) / math.tan(math.radians(line))
        print('  Oklab %-9s hue line %.2f, side to green %.2f, apart %+.2f degrees; the line '
              'passes y = %.3f at x = %.3f, green is at %.3f' % (
                  gamut, line, edge, edge - line, green[1], x, green[0]))
    for space in SPACES:
        print('  %-10s' % space + ', '.join('%s: line %.1f, side %+.1f' % (
            g, direction(space, p[2]), angle_to(p[2], p[1]) - direction(space, p[2]))
            for g, p in PRIMARIES.items()))
    right = sum((angle_to(p[2], p[1]) < direction(s, p[2]))
                == (max(q[1] for q in walk(s, g, 'green')) > 0)
                for s in SPACES for g, p in PRIMARIES.items())
    print('  a side below the line (minus) leans over blue\'s hue and one above does not, in %d of '
          'the %d' % (right, len(SPACES) * len(PRIMARIES)))
    say('   The side\'s slope at blue, % of blue\'s chroma per degree: closed form, and the '
        'walk\'s first step')
    for space in SPACES:
        for gamut in GAMUTS:
            text = []
            for channels, slope, _ in sorted(tangents(space, gamut, 'blue')):
                other = 'green' if 'G' in channels else 'red'
                w = walk(space, gamut, other)[4]
                text.append('%s side %+.1f (walk %+.1f)' % (other, slope, 100 * (w[2] - 1) / w[1]))
            print('  %-9s %-9s %s' % (space, gamut, ', '.join(text)))


def the_greens():
    say('5. Sweep in Oklab: sRGB with its green moved, and P3 with its blue moved')
    for x in (0.24, 0.265, 0.28, 0.29, 0.295, 0.30, 0.31, 0.33, 0.36):
        print('  green at (%.3f, 0.600): %s' % (x, sweep([(0.64, 0.33), (x, 0.6), (0.15, 0.06)])))
    for x, y in ((0.150, 0.060), (0.145, 0.055), (0.140, 0.050), (0.135, 0.046), (0.131, 0.046)):
        print('  P3, blue at (%.3f, %.3f): %s' % (
            x, y, sweep([(0.68, 0.32), (0.265, 0.69), (x, y)])))


def sweep(primaries):
    GAMUTS['trial'] = sp.rgb_to_xyz(primaries)
    w = walk('Oklab', 'trial', 'green')
    del GAMUTS['trial']
    n = hue_covector(sp.OKLAB_M1, sp.OKLAB_M2, 1 / 3, sp.xyz(*primaries[2]))
    return 'side %+.2f degrees from the line, leans %.2f, keeps %.0f %% at 0.2 and %.0f %% at 1' % (
        angle_to(primaries[2], primaries[1]) - line_angle(n, primaries[2]),
        max(p[1] for p in w), *(100 * at_degrees(w, d) for d in (-0.2, -1)))


def the_corners():
    say('6. Every corner at its own lightness: change of chroma, in % of the corner\'s per degree, '
        'on its two sides')
    for space in ('Oklab', 'CIELAB'):
        for gamut in GAMUTS:
            print('  %-7s %-9s ' % (space, gamut) + ', '.join('%s %s' % (name, ' '.join(
                '%+.1f' % s[1] for s in tangents(space, gamut, name))) for name in CORNERS))
    print('  corners with both sides on one side of the ray, so that one leans: %s' % ', '.join(
        '%s in %s' % (name, gamut) for name in CORNERS for gamut in GAMUTS
        if len({turned > 0 for _, _, turned in tangents('Oklab', gamut, name)}) == 1))
    say('   Chroma left 1 degree below and above the corner (sRGB)')
    for space in ('Oklab', 'CIELAB'):
        for name in CORNERS:
            light, c, h = corner(space, 'sRGB', name)
            print('  %-7s %-8s h %6.2f: %.0f %% and %.0f %%' % (space, name, h, *(
                100 * first_exit(space, 'sRGB', light, h + d) / c for d in (-1, 1))))


def the_spaces():
    say('7. Seven spaces: chroma left 0.2, 1 and 5 degrees on the green side of blue, in % of '
        'blue\'s, and the lean; then the hue of what observers called one blue')
    for space in SPACES:
        text = []
        for gamut in GAMUTS:
            w = walk(space, gamut, 'green')
            text.append('%s %s (%.2f)' % (gamut, ' '.join('%.0f' % (100 * at_degrees(w, d))
                                                          for d in (-0.2, -1, -5)),
                                          max(p[1] for p in w)))
        print('  %-10s' % space + ', '.join(text) + '; ' + observers(space))
    for name, adapting, surround in (('dim room, 4 cd/m^2', 4, (0.9, 0.59, 0.9)),
                                     ('average room, 100 cd/m^2', 100, (1.0, 0.69, 1.0))):
        SPACES['CAM16-UCS'] = lambda v, a=adapting, s=surround: sp.cam16_ucs(v, a, s)
        w = walk('CAM16-UCS', 'sRGB', 'green')
        print('  CAM16-UCS, %s: sRGB blue J\' %.1f M\' %.1f h %.1f; keeps %.0f and %.0f; %s' % (
            name, *corner('CAM16-UCS', 'sRGB'), *(100 * at_degrees(w, d) for d in (-0.2, -1)),
            observers('CAM16-UCS')))
    SPACES['CAM16-UCS'] = sp.cam16_ucs
    kept = sp.PAPER_WHITE
    for sp.PAPER_WHITE in (48, 100, 203, 400, 1000):
        print('  white at %4d cd/m^2, sRGB: ' % sp.PAPER_WHITE + '; '.join(
            '%s leans %.3f, green side %+.0f %% per degree, %s' % (
                s, max(p[1] for p in walk(s, 'sRGB', 'green')),
                next(t[1] for t in tangents(s, 'sRGB', 'blue') if 'G' in t[0]),
                observers(s).split(', ')[-1]) for s in ('JzAzBz', 'ICtCp')))
    sp.PAPER_WHITE = kept


def observers(space):
    first, second = ([polar(SPACES[space](v))[1] for v in sp.hung_blue(rows)]
                     for rows in (sp.HUNG_BLUE, sp.HUNG_BLUE_BY_LIGHTNESS))
    return ('at 1/4, 2/4, 3/4 and all of the chroma %s, at lightness 20 to 90 %s, sd %.1f and %.1f'
            % (' '.join('%.0f' % h for h in first), ' '.join('%.0f' % h for h in second),
               deviation(first), deviation(second)))


def deviation(hues):
    mean = sum(hues) / len(hues)
    return math.sqrt(sum((h - mean) ** 2 for h in hues) / (len(hues) - 1))


def the_crease():
    say('   The crease: at blue\'s lightness, 20 and 5 degrees from blue on the green side, blue, '
        '5 and 20 on the red side')
    for space in ('Oklab', 'CIELAB', 'CAM16-UCS'):
        light, _, _ = corner(space, 'sRGB')
        green, red = walk(space, 'sRGB', 'green'), walk(space, 'sRGB', 'red')
        chroma, lum = [], []
        for w, d, other in ((green, -20, 'green'), (green, -5, 'green'), (green, 0, 'green'),
                            (red, 5, 'red'), (red, 20, 'red')):
            share = 0 if d == 0 else min(w[1:], key=lambda p: abs(p[1] - d))[0]
            v = mul(GAMUTS['sRGB'], side(space, 'sRGB', light, share, other))
            lum.append(v[1])
            chroma.append(polar(SPACES[space](v))[0] / corner(space, 'sRGB')[1])
        print('  %-10s chroma %s %%; luminance %s' % (
            space, ' '.join('%.0f' % (100 * c) for c in chroma), ' '.join('%.3f' % t for t in lum)))


def the_eye():
    say('8. Without any space: the observers\' blues in the x, y diagram against the sides')
    points = [sp.xy(v) for v in sp.hung_blue()]
    for name, p in zip(('1/4', '2/4', '3/4', 'reference'), points):
        text = []
        for gamut in ('sRGB', 'P3'):
            _, g, b = PRIMARIES[gamut]
            text.append('%s\'s side at that y: x %.4f' % (
                gamut, b[0] + (p[1] - b[1]) * (g[0] - b[0]) / (g[1] - b[1])))
        print('  %-9s x %.4f y %.4f; %s' % (name, *p, ', '.join(text)))
    _, green, blue = PRIMARIES['sRGB']
    for name, how in sp.ADAPTATIONS.items():
        off = [x - blue[0] - (y - blue[1]) * (green[0] - blue[0]) / (green[1] - blue[1])
               for x, y in map(sp.xy, sp.hung_blue(how=how))]
        print('  white converted as in %-9s: 2/4 and 3/4 are %+.4f and %+.4f in x from sRGB\'s side'
              % (name, off[1], off[2]))
    print('  direction from the reference to 3/4: %.1f degrees, to 2/4: %.1f; sides: sRGB %.1f, P3 '
          '%.1f, Rec. 2020 %.1f' % (angle_to(points[3], points[2]), angle_to(points[3], points[1]),
                                    *(angle_to(p[2], p[1]) for p in PRIMARIES.values())))


def tint(space, luminance):
    """The strongest sRGB color of LUMINANCE that has SPACE's hue of sRGB blue: full blue with
    some red and green in it."""
    f, m = SPACES[space], GAMUTS['sRGB']
    h = corner(space, 'sRGB')[2]
    lo, hi = 0.0, 1.0
    for _ in range(50):
        red = (lo + hi) / 2
        green = (luminance - m[1][0] * red - m[1][2]) / m[1][1]
        if green < 0:
            hi = red
        elif green > 1 or turn(polar(f(mul(m, (red, green, 1))))[1], h) < 0:
            lo = red
        else:
            hi = red
    return mul(m, (red, max(green, 0), 1))


def the_price():
    say('9. The strongest sRGB tint at blue\'s hue, by luminance')
    levels = (0.12, 0.2, 0.35, 0.55, 0.75)
    print('  %-10s' % '' + ' '.join('%18g' % t for t in levels))
    for space in ('Oklab', 'IPT', 'JzAzBz', 'CIELUV', 'CAM16-UCS', 'CIELAB'):
        colors = [tint(space, t) for t in levels]
        print('  %-10s' % space + ' '.join('%s (Oklab %3.0f)' % (
            hex_of(v), polar(sp.oklab(v))[1]) for v in colors))


def the_remedies():
    say('10. A lower limit, sRGB at blue\'s lightness')
    sides = walk('Oklab', 'sRGB', 'green') + walk('Oklab', 'sRGB', 'red')
    for step in (1, 2, 5, 10):
        print('  a limit that climbs at most %d %% of blue\'s chroma a degree lets blue keep '
              '%.0f %%' % (step, min(100 * c + step * abs(d) for _, d, c in sides)))
    light, c, _ = corner('Oklab', 'sRGB')
    even, at = min((first_exit('Oklab', 'sRGB', light, d / 4), d / 4) for d in range(1440))
    print('  one limit for the whole row: chroma %.3f (set at hue %.0f), %.0f %% of blue\'s'
          % (even, at, 100 * even / c))


def hex_of(v):
    out = []
    for t in mul(FROM_XYZ['sRGB'], v):
        t = min(max(t, 0), 1)
        out.append(round(255 * (12.92 * t if t <= 0.0031308 else 1.055 * t ** (1 / 2.4) - 0.055)))
    return '#%02x%02x%02x' % tuple(out)


def main():
    start = time.time()
    print('0. The formulas against published values')
    sp.check()
    for part in (the_edge, the_fold, the_sides, the_condition, the_greens, the_corners,
                 the_spaces, the_crease, the_eye, the_price, the_remedies):
        part()
    if '--figures' in sys.argv[1:]:
        import figures
        figures.write_all()
    print('\n%.0f seconds' % (time.time() - start))


if __name__ == '__main__':
    main()
