"""The color spaces, gamuts, color differences and observers' data that `blue_edge.py` uses.

Colors are XYZ under D65 with Y = 1 for white; a space is a function from XYZ to (lightness,
a, b). Standard library only. `check()` compares every space with a published value.

Sources (which of them were read is in the document): the RGB primaries are those of IEC 61966-2-1
(sRGB), SMPTE ST 2113 (P3 with D65) and ITU-R BT.2020-2; Oklab's matrices are from
https://bottosson.github.io/posts/oklab/ (the version of 2021-01-25); CIELAB and CIELUV are CIE
15's; ICtCp is ITU-R BT.2100's (PQ); JzAzBz is Safdar et al., Optics Express 25(13), 2017; IPT is
Ebner and Fairchild, 1998; CAM16 is Li et al., Color Res. Appl. 42(6), 2017, with CAM02-UCS's
coefficients (Luo et al., 2006); CIEDE2000 is as Sharma, Wu and Dalal wrote it down in 2005. The
constants of ICtCp, JzAzBz, IPT, CAM16 and Bradford were compared with those of the `colour` library
(colour-science, develop branch, 2026-12-24), and the test values below are the ones in its tests.
"""
import math

WHITE_XY = (0.3127, 0.3290)


def mul(m, v):
    return [sum(r[k] * v[k] for k in range(3)) for r in m]


def matmul(a, b):
    return [[sum(r[k] * b[k][j] for k in range(3)) for j in range(3)] for r in a]


def inverse(m):
    (a, b, c), (d, e, f), (g, h, i) = m
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    return [[(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det],
            [(f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det],
            [(d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det]]


def xyz(x, y, light=1.0):
    return [light * x / y, light, light * (1 - x - y) / y]


def xy(v):
    return v[0] / sum(v), v[1] / sum(v)


WHITE = xyz(*WHITE_XY)


def rgb_to_xyz(primaries):
    """The matrix from linear RGB to XYZ: each primary scaled so that together they make
    white."""
    cols = [xyz(*p) for p in primaries]
    m = [[cols[j][i] for j in range(3)] for i in range(3)]
    s = mul(inverse(m), WHITE)
    return [[m[i][j] * s[j] for j in range(3)] for i in range(3)]


PRIMARIES = {
    'sRGB': [(0.640, 0.330), (0.300, 0.600), (0.150, 0.060)],
    'P3': [(0.680, 0.320), (0.265, 0.690), (0.150, 0.060)],
    'Rec. 2020': [(0.708, 0.292), (0.170, 0.797), (0.131, 0.046)],
}
GAMUTS = {name: rgb_to_xyz(p) for name, p in PRIMARIES.items()}

OKLAB_M1 = [[0.8189330101, 0.3618667424, -0.1288597137],
            [0.0329845436, 0.9293118715, 0.0361456387],
            [0.0482003018, 0.2643662691, 0.6338517070]]
OKLAB_M2 = [[0.2104542553, 0.7936177850, -0.0040720468],
            [1.9779984951, -2.4285922050, 0.4505937099],
            [0.0259040371, 0.7827717662, -0.8086757660]]
# The same two matrices with more digits, as CSS Color 4 prints them.
CSS_M1 = [[0.8190224379967030, 0.3619062600528904, -0.1288737815209879],
          [0.0329836539323885, 0.9292868615863434, 0.0361446663506424],
          [0.0481771893596242, 0.2642395317527308, 0.6335478284694309]]
CSS_M2 = [[0.2104542683093140, 0.7936177747023054, -0.0040720430116193],
          [1.9779985324311684, -2.4285922420485799, 0.4505937096174110],
          [0.0259040424655478, 0.7827717124575296, -0.8086757549230774]]


def power(x, e):
    return math.copysign(abs(x) ** e, x)


def oklab(v, m1=OKLAB_M1, m2=OKLAB_M2):
    return mul(m2, [power(t, 1 / 3) for t in mul(m1, v)])


OKLAB_M1_INVERSE, OKLAB_M2_INVERSE = inverse(OKLAB_M1), inverse(OKLAB_M2)


def oklab_to_xyz(lab):
    return mul(OKLAB_M1_INVERSE, [t ** 3 for t in mul(OKLAB_M2_INVERSE, lab)])


def cie_f(t):
    return t ** (1 / 3) if t > (6 / 29) ** 3 else t / (3 * (6 / 29) ** 2) + 4 / 29


def cielab(v):
    x, y, z = (cie_f(v[i] / WHITE[i]) for i in range(3))
    return [116 * y - 16, 500 * (x - y), 200 * (y - z)]


def cielab_to_xyz(lab):
    fy = (lab[0] + 16) / 116

    def g(t):
        return t ** 3 if t > 6 / 29 else 3 * (6 / 29) ** 2 * (t - 4 / 29)
    return [WHITE[0] * g(fy + lab[1] / 500), g(fy), WHITE[2] * g(fy - lab[2] / 200)]


def cieluv(v):
    d, dn = v[0] + 15 * v[1] + 3 * v[2], WHITE[0] + 15 + 3 * WHITE[2]
    light = 116 * cie_f(v[1]) - 16
    u, w = 4 * (v[0] / d - WHITE[0] / dn), 9 * (v[1] / d - 1 / dn)
    return [light, 13 * light * u, 13 * light * w]


def pq(nits, gain=78.84375):
    """SMPTE ST 2084's inverse EOTF; JzAzBz uses 1.7 times its last exponent."""
    p = (max(nits, 0) / 10000) ** (2610 / 16384)
    return ((3424 / 4096 + 2413 / 128 * p) / (1 + 2392 / 128 * p)) ** gain


# These two take light in cd/m^2. White is put at 203, BT.2408's reference white.
PAPER_WHITE = 203


def jzazbz_absolute(v):
    x, y, z = v
    lms = mul([[0.41478972, 0.579999, 0.0146480], [-0.2015100, 1.120649, 0.0531008],
               [-0.0166008, 0.264800, 0.6684799]],
              [1.15 * x - 0.15 * z, 0.66 * y + 0.34 * x, z])
    i, a, b = mul([[0.5, 0.5, 0], [3.524000, -4.066708, 0.542708],
                   [0.199076, 1.096799, -1.295875]], [pq(t, 1.7 * 2523 / 32) for t in lms])
    return [0.44 * i / (1 - 0.56 * i) - 1.6295499532821566e-11, a, b]


def ictcp_of_rgb(rgb):
    lms = mul([[1688 / 4096, 2146 / 4096, 262 / 4096], [683 / 4096, 2951 / 4096, 462 / 4096],
               [99 / 4096, 309 / 4096, 3688 / 4096]], rgb)
    return mul([[0.5, 0.5, 0], [6610 / 4096, -13613 / 4096, 7003 / 4096],
                [17933 / 4096, -17390 / 4096, -543 / 4096]], [pq(t) for t in lms])


TO_2020 = inverse(GAMUTS['Rec. 2020'])


def jzazbz(v):
    return jzazbz_absolute([t * PAPER_WHITE for t in v])


def ictcp(v):
    return ictcp_of_rgb([t * PAPER_WHITE for t in mul(TO_2020, v)])


def ipt(v):
    lms = mul([[0.4002, 0.7075, -0.0807], [-0.2280, 1.1500, 0.0612], [0, 0, 0.9184]], v)
    return mul([[0.4, 0.4, 0.2], [4.4550, -4.8510, 0.3960], [0.8056, 0.3572, -1.1628]],
               [power(t, 0.43) for t in lms])


def cam16_jmh(v, white, adapting, background=20.0, surround=(1.0, 0.69, 1.0)):
    """Lightness J, colorfulness M and hue h in degrees of CAM16; V and WHITE have Y = 100
    for white. ADAPTING is the light that the eye is used to, in cd/m^2."""
    f, c, nc = surround
    m = [[0.401288, 0.650173, -0.051461], [-0.250268, 1.204414, 0.045854],
         [-0.002079, 0.048952, 0.953127]]
    cone_white = mul(m, white)
    d = min(max(f * (1 - math.exp((-adapting - 42) / 92) / 3.6), 0), 1)
    scale = [d * white[1] / t + 1 - d for t in cone_white]
    k = 1 / (5 * adapting + 1)
    fl = 0.2 * k ** 4 * 5 * adapting + 0.1 * (1 - k ** 4) ** 2 * (5 * adapting) ** (1 / 3)
    n = background / white[1]
    nbb, z = 0.725 * n ** -0.2, 1.48 + math.sqrt(n)

    def respond(cone):
        out = []
        for t, s in zip(cone, scale):
            p = (fl * abs(t * s) / 100) ** 0.42
            out.append(math.copysign(400 * p / (p + 27.13), t))
        return out
    r, g, b = respond(mul(m, v))
    rw, gw, bw = respond(cone_white)
    a1, b1 = r - 12 * g / 11 + b / 11, (r + g - 2 * b) / 9
    h = math.atan2(b1, a1)
    j = 100 * (max(2 * r + g + b / 20, 0) / (2 * rw + gw + bw / 20)) ** (c * z)
    t = (50000 / 13 * nc * nbb * 0.25 * (math.cos(h + 2) + 3.8) * math.hypot(a1, b1)
         / (r + g + 1.05 * b + 0.305))
    chroma = t ** 0.9 * math.sqrt(j / 100) * (1.64 - 0.29 ** n) ** 0.73
    return j, chroma * fl ** 0.25, math.degrees(h) % 360


SCREEN_IN_A_ROOM = 64 / math.pi / 5  # 64 lux, a fifth of it reflected: 4.07 cd/m^2


def cam16_ucs(v, adapting=SCREEN_IN_A_ROOM, surround=(1.0, 0.69, 1.0)):
    j, m, h = cam16_jmh([100 * t for t in v], [100 * t for t in WHITE], adapting, 20.0, surround)
    m = math.log(1 + 0.0228 * m) / 0.0228
    h = math.radians(h)
    return [1.7 * j / (1 + 0.007 * j), m * math.cos(h), m * math.sin(h)]


SPACES = {'Oklab': oklab, 'IPT': ipt, 'ICtCp': ictcp, 'JzAzBz': jzazbz, 'CIELUV': cieluv,
          'CIELAB': cielab, 'CAM16-UCS': cam16_ucs}


def ciede2000(p, q):
    (l1, a1, b1), (l2, a2, b2) = p, q
    mean = (math.hypot(a1, b1) + math.hypot(a2, b2)) / 2
    g = 0.5 * (1 - math.sqrt(mean ** 7 / (mean ** 7 + 25 ** 7)))
    c1, c2 = math.hypot(a1 * (1 + g), b1), math.hypot(a2 * (1 + g), b2)
    h1 = math.degrees(math.atan2(b1, a1 * (1 + g))) % 360
    h2 = math.degrees(math.atan2(b2, a2 * (1 + g))) % 360
    dh = (h2 - h1 + 540) % 360 - 180
    if c1 * c2 == 0:
        dh = 0
    d_hue = 2 * math.sqrt(c1 * c2) * math.sin(math.radians(dh / 2))
    lm, cm, hm = (l1 + l2) / 2, (c1 + c2) / 2, (h1 + dh / 2) % 360 if c1 * c2 else h1 + h2

    def cosd(x):
        return math.cos(math.radians(x))
    t = (1 - 0.17 * cosd(hm - 30) + 0.24 * cosd(2 * hm) + 0.32 * cosd(3 * hm + 6)
         - 0.20 * cosd(4 * hm - 63))
    sl = 1 + 0.015 * (lm - 50) ** 2 / math.sqrt(20 + (lm - 50) ** 2)
    sc, sh = 1 + 0.045 * cm, 1 + 0.015 * cm * t
    rt = (-2 * math.sqrt(cm ** 7 / (cm ** 7 + 25 ** 7))
          * math.sin(math.radians(60 * math.exp(-((hm - 275) / 25) ** 2))))
    dl, dc, dh = (l2 - l1) / sl, (c2 - c1) / sc, d_hue / sh
    return math.sqrt(dl * dl + dc * dc + dh * dh + rt * dc * dh)


# What observers called the same hue. Hung and Berns, "Determination of constant hue loci for
# a CRT gamut and their predictions using color appearance spaces", Color Res. Appl. 20(5),
# 1995: Table III's blue, all of one luminance, from a quarter of the reference's CIELUV chroma
# to the reference itself. White is illuminant C (Table I). As kept at Zenodo, record 3367463.
HUNG_WHITE = xyz(0.3101, 0.3163, 100.0)
HUNG_BLUE = [(10.77, 10.77, 23.69), (11.53, 10.77, 39.05), (14.36, 10.77, 59.71),
             (21.68, 10.77, 105.09)]
# Table IV's blue, their second experiment: the same reference, matched at L* 20, 30 ... 90.
HUNG_BLUE_BY_LIGHTNESS = [
    (5.20, 2.99, 23.94), (11.35, 6.24, 54.22), (20.31, 11.25, 96.15), (22.80, 18.42, 92.90),
    (30.05, 28.12, 101.82), (39.46, 40.75, 105.02), (53.22, 56.68, 107.06),
    (71.87, 76.30, 109.79)]
BRADFORD = [[0.8951, 0.2664, -0.1614], [-0.7502, 1.7135, 0.0367], [0.0389, -0.0685, 1.0296]]
ADAPTATIONS = {
    'Bradford': BRADFORD,
    'CAT16': [[0.401288, 0.650173, -0.051461], [-0.250268, 1.204414, 0.045854],
              [-0.002079, 0.048952, 0.953127]],
    'von Kries': [[0.40024, 0.7076, -0.08081], [-0.2263, 1.16532, 0.0457], [0, 0, 0.91822]],
}


def hung_blue(rows=None, how=BRADFORD):
    """Blues as the tables list them, adapted from illuminant C to D65, with Y = 1 for white;
    by default the four of Table III, palest first."""
    old, new = mul(how, HUNG_WHITE), mul(how, WHITE)
    return [mul(inverse(how), [t * n / o for t, n, o in zip(mul(how, v), new, old)])
            for v in rows or HUNG_BLUE]


def check():
    """Every formula against a published value: (name, what came out, what is published)."""
    red = [0.20654008, 0.12197225, 0.05136952]
    blue = mul(GAMUTS['sRGB'], [0, 0, 1])
    _, a, b = oklab(blue)
    out = [
        ('sRGB matrix, Y row', GAMUTS['sRGB'][1], [0.2126, 0.7152, 0.0722], 1e-4),
        ('sRGB blue in Oklch', [oklab(blue)[0], math.hypot(a, b),
                                math.degrees(math.atan2(b, a)) % 360],
         [0.452, 0.313, 264.05], 0.01),
        # CIELAB from the reference of vtr's color library (mpmath); CIELUV's lightness and
        # chroma from Wikipedia's "Shades of blue".
        ('sRGB blue in CIELAB', cielab(blue), [32.300873, 79.195270, -107.855466], 0.001),
        ('sRGB blue in CIELUV, L and C', [cieluv(blue)[0], math.hypot(*cieluv(blue)[1:])],
         [32, 131], 0.5),
        ('Oklab, X alone (Ottosson)', oklab([1, 0, 0]), [0.450, 1.236, -0.019], 1e-3),
        ('Oklab, Z alone (Ottosson)', oklab([0, 0, 1]), [0.153, -1.415, -0.449], 1e-3),
        ('JzAzBz', jzazbz_absolute(red), [0.00535048, 0.00924302, 0.00526007], 1e-7),
        ('ICtCp', ictcp_of_rgb([0.45620519, 0.03081071, 0.04091952]),
         [0.07351364, 0.00475253, 0.09351596], 1e-7),
        ('IPT', ipt(red), [0.38426191, 0.38487306, 0.18886838], 1e-7),
        ('CIEDE2000, pair 1', [ciede2000((50, 2.6772, -79.7751), (50, 0, -82.7485))],
         [2.0425], 1e-4),
        ('CIEDE2000, pair 19', [ciede2000((50, 2.5, 0), (58, 24, 15))], [19.4535], 1e-4),
    ]
    j, m, h = cam16_jmh([19.01, 20.00, 21.78], [95.05, 100.0, 108.88], 318.31)
    out.append(('CAM16', [j, m, h], [41.73120791, 0.10743677, 217.06795977], 1e-6))
    for name, got, want, slack in out:
        good = all(abs(a - b) <= slack for a, b in zip(got, want))
        print('  %-28s %s %s' % (name, ' '.join('%.6g' % t for t in got),
                                 'ok' if good else 'WRONG, published ' + str(want)))
        assert good, name
