"""A chessboard folded over the case: the pattern's maths, shared by the shell and the screensaver.

Coordinates: model axes, mm. The front face is z = ZF, seen with x right and y up.
Lattice coordinates (u, v): every integer point is a square's centre, one unit is one square.

Why there is no seam. The board is tilted by a knight's move (2 across, 1 up), and the
case is 3 knight moves long and 2 wide, so all four front corners fall on square centres.
A checkerboard looks the same after a 90 degree turn about a square centre, so where two
side walls meet, the pattern closes by itself. Squares are stretched by at most 3.4 %.
"""
import math

XL, XR, YB, YT, ZF = -5.0, 103.5, -70.94, 3.9, 20.0   # OuterShell's outside
A = (6, 3)     # lattice step along the bottom edge, left to right: 3 x (2, 1)
C = (-2, 4)    # lattice step along the left edge, bottom to top: 2 x (-1, 2)
# Bottom-left corner dark, bottom-right light: "white on the right".

EX = (A[0] / (XR - XL), A[1] / (XR - XL))
EY = (C[0] / (YT - YB), C[1] / (YT - YB))
PITCH = 1 / math.sqrt(EX[0] * EY[1] - EX[1] * EY[0])     # mean square side, mm
_n = math.hypot(*A) * PITCH
DR = (A[0] / _n, A[1] / _n)          # lattice step per mm going down the right wall
DT = (-DR[1], DR[0])                 # ... down the top wall: DR turned by 90 degrees


def is_dark(i, j):
    return (i + j) % 2 == 0


def front(x, y):
    return ((x - XL) * EX[0] + (y - YB) * EY[0], (x - XL) * EX[1] + (y - YB) * EY[1])


def frames():
    """face -> (origin, per mm along the edge, per mm of depth) in lattice units."""
    def o(x, y, e):
        u = front(x, y)
        t0 = y if e is EY else x
        return (u[0] - t0 * e[0], u[1] - t0 * e[1])
    neg = lambda p: (-p[0], -p[1])
    return {
        "front": (front(0, 0), EX, EY),
        "right": (o(XR, YB, EY), EY, DR),
        "left": (o(XL, YB, EY), EY, neg(DR)),
        "top": (o(XL, YT, EX), EX, DT),
        "bottom": (o(XL, YB, EX), EX, neg(DT)),
    }


def dark_cells(face, p_range, q_range, shrink=0.0):
    """Dark squares of a face as quads in its own (p, q) coordinates: (x, y) on the
    front, (position along the edge, depth below the front) on a wall."""
    (ou, ov), (a, c), (b, d) = frames()[face]
    det = a * d - b * c

    def inv(u, v):
        u, v = u - ou, v - ov
        return ((d * u - b * v) / det, (a * v - c * u) / det)
    corners = [(ou + p * a + q * b, ov + p * c + q * d) for p in p_range for q in q_range]
    iu = range(math.floor(min(c[0] for c in corners)) - 1, math.ceil(max(c[0] for c in corners)) + 2)
    iv = range(math.floor(min(c[1] for c in corners)) - 1, math.ceil(max(c[1] for c in corners)) + 2)
    h = 0.5 - shrink / PITCH
    out = []
    for i in iu:
        for j in iv:
            if not is_dark(i, j):
                continue
            quad = [inv(i + su * h, j + sv * h) for su, sv in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
            if max(p for p, _ in quad) < p_range[0] or min(p for p, _ in quad) > p_range[1] or \
               max(q for _, q in quad) < q_range[0] or min(q for _, q in quad) > q_range[1]:
                continue
            out.append(quad)
    return out
