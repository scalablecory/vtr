#!/usr/bin/env python3
"""Independent reference values for color_test, computed with mpmath at 60 digits.

Written separately from the C++ (plain formulas, no matrix fusion, no double-double
math): it prints the vectors color_test.cpp compares against. Run it again after a
change of definitions and paste the output into the test's table.

    python3 -I libraries/media/color/tests/reference.py
"""
from mpmath import mp, mpf, matrix, cbrt, atan2, hypot, pi

mp.dps = 60


def xyz_of(x, y):
    x, y = mpf(x), mpf(y)
    return matrix([x / y, 1, (1 - x - y) / y])


D65 = (mpf('0.3127'), mpf('0.3290'))
D50 = (mpf('0.3457'), mpf('0.3585'))


def npm(r, g, b, w):
    p = matrix(3, 3)
    for j, c in enumerate((r, g, b)):
        v = xyz_of(*c)
        for i in range(3):
            p[i, j] = v[i]
    s = p ** -1 * xyz_of(*w)
    return p * matrix([[s[0], 0, 0], [0, s[1], 0], [0, 0, s[2]]])


SRGB = npm(('0.64', '0.33'), ('0.30', '0.60'), ('0.15', '0.06'), D65)
P3 = npm(('0.680', '0.320'), ('0.265', '0.690'), ('0.150', '0.060'), D65)
R2020 = npm(('0.708', '0.292'), ('0.170', '0.797'), ('0.131', '0.046'), D65)


def srgb_decode(v):
    v = mpf(v)
    a = abs(v)
    lin = (a / mpf('12.92') if a <= mpf('0.04045')
           else ((a + mpf('0.055')) / mpf('1.055')) ** mpf('2.4'))
    return lin if v >= 0 else -lin


def srgb_encode(l):
    a = abs(l)
    v = (a * mpf('12.92') if a <= mpf('0.0031308')
         else mpf('1.055') * a ** (1 / mpf('2.4')) - mpf('0.055'))
    return v if l >= 0 else -v


EPS = mpf(216) / 24389
KAPPA = mpf(24389) / 27


def lab_from_xyz(v, w):
    n = xyz_of(*w)

    def f(t):
        return cbrt(t) if t > EPS else (KAPPA * t + 16) / 116
    fx, fy, fz = f(v[0] / n[0]), f(v[1] / n[1]), f(v[2] / n[2])
    return [116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz)]


def bradford(src, dst):
    m = matrix([[mpf('0.8951'), mpf('0.2664'), mpf('-0.1614')],
                [mpf('-0.7502'), mpf('1.7135'), mpf('0.0367')],
                [mpf('0.0389'), mpf('-0.0685'), mpf('1.0296')]])
    s = m * xyz_of(*src)
    d = m * xyz_of(*dst)
    return m ** -1 * matrix([[d[0] / s[0], 0, 0], [0, d[1] / s[1], 0], [0, 0, d[2] / s[2]]]) * m


M1 = matrix([[mpf('0.4122214708'), mpf('0.5363325363'), mpf('0.0514459929')],
             [mpf('0.2119034982'), mpf('0.6806995451'), mpf('0.1073969566')],
             [mpf('0.0883024619'), mpf('0.2817188376'), mpf('0.6299787005')]])
M2 = matrix([[mpf('0.2104542553'), mpf('0.7936177850'), mpf('-0.0040720468')],
             [mpf('1.9779984951'), mpf('-2.4285922050'), mpf('0.4505937099')],
             [mpf('0.0259040371'), mpf('0.7827717662'), mpf('-0.8086757660')]])


def oklab_from_linear_srgb(rgb):
    lms = M1 * matrix(rgb)
    return list(M2 * matrix([cbrt(x) if x >= 0 else -cbrt(-x) for x in lms]))


def polar(v):
    h = atan2(v[2], v[1]) * 180 / pi
    if h < 0:
        h += 360
    return [v[0], hypot(v[1], v[2]), h]


def show(name, v):
    print('  {"%s", {%s}},' % (
        name, ', '.join(mp.nstr(x, 17, min_fixed=-30, max_fixed=30) for x in v)))


samples = [('red', ['1', '0', '0']), ('green', ['0', '1', '0']), ('blue', ['0', '0', '1']),
           ('orange', ['0.9', '0.6', '0.2']), ('gray', ['0.5', '0.5', '0.5']),
           ('dark', ['0.02', '0.01', '0.03']), ('outside', ['1.2', '-0.1', '0.5'])]

print('// srgb -> xyz<d65>, lab<d65>, lch<d65>, oklab, oklch, display_p3, lab<d50> (Bradford)')
for name, s in samples:
    lin = matrix([srgb_decode(x) for x in s])
    xyz = SRGB * lin
    lab65 = lab_from_xyz(xyz, D65)
    ok = oklab_from_linear_srgb(lin)
    p3lin = P3 ** -1 * xyz
    p3 = [srgb_encode(x) for x in p3lin]
    lab50 = lab_from_xyz(bradford(D65, D50) * xyz, D50)
    print('// %s %s' % (name, s))
    show('xyz', xyz)
    show('lab65', lab65)
    show('lch65', polar(lab65))
    show('oklab', ok)
    show('oklch', polar(ok))
    show('p3', p3)
    show('lab50', lab50)

print('// NPM sRGB, P3, 2020')
for m in (SRGB, P3, R2020):
    show('npm', [m[i, j] for i in range(3) for j in range(3)])
print('// Bradford D65 -> D50')
b = bradford(D65, D50)
show('bradford', [b[i, j] for i in range(3) for j in range(3)])


# Y'CbCr, by the standards' own equations (not a matrix inverse).
def ycbcr_from_rgb(rgb, kr, kb):
    r, g, b = (mpf(x) for x in rgb)
    kr, kb = mpf(kr), mpf(kb)
    y = kr * r + (1 - kr - kb) * g + kb * b
    return [y, (b - y) / (2 * (1 - kb)), (r - y) / (2 * (1 - kr))]


def rgb_from_ycbcr(v, kr, kb):
    y, cb, cr = (mpf(x) for x in v)
    kr, kb = mpf(kr), mpf(kb)
    r = y + 2 * (1 - kr) * cr
    b = y + 2 * (1 - kb) * cb
    return [r, (y - kr * r - kb * b) / (1 - kr - kb), b]


def bt709_decode(v):
    v = mpf(v)
    a = abs(v)
    lin = (a / mpf('4.5') if a < mpf('4.5') * mpf('0.018')
           else ((a + mpf('0.099')) / mpf('1.099')) ** (1 / mpf('0.45')))
    return lin if v >= 0 else -lin


print('// ycbcr_bt709 and ycbcr_bt2020 of the samples (as R\'G\'B\')')
for name, s in samples:
    print('// %s %s' % (name, s))
    show('ycbcr709', ycbcr_from_rgb(s, '0.2126', '0.0722'))
    show('ycbcr2020', ycbcr_from_rgb(s, '0.2627', '0.0593'))
print('// ycbcr_bt709 (0.5, 0.1, -0.05) -> srgb (same primaries and white)')
show('srgb', [srgb_encode(bt709_decode(x)) for x in rgb_from_ycbcr(
    ['0.5', '0.1', '-0.05'], '0.2126', '0.0722')])
print('// luma_from_primaries<srgb_definition> (Kr, Kb)')
show('luma709', [SRGB[1, 0], SRGB[1, 2]])

# BT.2100 PQ and HLG.
PQ_M1, PQ_M2 = mpf(2610) / 16384, mpf(2523) / 4096 * 128
PQ_C1, PQ_C2, PQ_C3 = mpf(3424) / 4096, mpf(2413) / 4096 * 32, mpf(2392) / 4096 * 32


def pq_inverse_eotf(nits):
    y = (mpf(nits) / 10000) ** PQ_M1
    return ((PQ_C1 + PQ_C2 * y) / (1 + PQ_C3 * y)) ** PQ_M2


def pq_eotf(e):
    p = mpf(e) ** (1 / PQ_M2)
    return 10000 * (max(p - PQ_C1, 0) / (PQ_C2 - PQ_C3 * p)) ** (1 / PQ_M1)


HLG_A = mpf('0.17883277')
HLG_B = 1 - 4 * HLG_A
HLG_C = mpf('0.5') - HLG_A * mp.log(4 * HLG_A)


def hlg_oetf(e):
    e = mpf(e)
    return mp.sqrt(3 * e) if e <= mpf(1) / 12 else HLG_A * mp.log(12 * e - HLG_B) + HLG_C


def hlg_inverse_oetf(v):
    v = mpf(v)
    return v * v / 3 if v <= mpf('0.5') else (mp.exp((v - HLG_C) / HLG_A) + HLG_B) / 12


print('// PQ: inverse EOTF of 0.1, 100, 203, 1000, 10000 cd/m^2; EOTF of 0.25, 0.5, 0.75')
show('pq_from_nits', [pq_inverse_eotf(x) for x in ('0.1', '100', '203', '1000', '10000')])
show('pq_to_nits', [pq_eotf(x) for x in ('0.25', '0.5', '0.75')])
print('// HLG: OETF of 0.01, 0.2, 0.5, 1; inverse OETF of 0.75')
show('hlg_oetf', [hlg_oetf(x) for x in ('0.01', '0.2', '0.5', '1')])
show('hlg_inverse', [hlg_inverse_oetf('0.75')])
print('// HLG 0.75 gray on a 1000 cd/m^2 display (gamma 1.2), in cd/m^2 (BT.2408: 203)')
show('hlg75', [1000 * hlg_inverse_oetf('0.75') ** mpf('1.2')])
print('// HLG OOTF, 1000 cd/m^2, of scene (0.5, 0.2, 0.1), in units of 203 cd/m^2')
e = [mpf('0.5'), mpf('0.2'), mpf('0.1')]
ys = mpf('0.2627') * e[0] + mpf('0.6780') * e[1] + mpf('0.0593') * e[2]
show('ootf', [1000 * ys ** mpf('0.2') * x / 203 for x in e])
print('// HLG system gamma at 400, 2000, 4000 cd/m^2')
show('gamma', [mpf('1.2') + mpf('0.42') * mp.log10(mpf(400) / 1000),
               mpf('1.2') + mpf('0.42') * mp.log10(mpf(2000) / 1000),
               mpf('1.2') * mpf('1.111') ** mp.log(mpf(4000) / 1000, 2)])
