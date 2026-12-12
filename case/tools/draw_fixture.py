# Draws assembly/wiring/wiring_details.png (module pocket, pin slots, sections) from the model.
#   DOC=Case-v2.FCStd OUT=assembly/wiring/wiring_details.png freecadcmd tools/draw_fixture.py
# Needs the file's GuiDocument.xml for visibility (see restore_gui.py). Board parts are drawn
# from measured boxes, not from the board STEP.
import os, re, zipfile, FreeCAD as App, Part
import matplotlib; matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.path import Path
from matplotlib.patches import PathPatch, Rectangle, Circle
V = App.Vector
F = os.path.abspath(os.environ.get('DOC', 'Case-v2.FCStd'))
OUT = os.path.abspath(os.environ.get('OUT', 'assembly/wiring/wiring_details.png'))
d = App.openDocument(F)
gui = zipfile.ZipFile(F).read('GuiDocument.xml').decode()
def visible(name):
    m = re.search(r'<ViewProvider name="%s".*?<Property name="Visibility".*?value="(\w+)"' % re.escape(name), gui, re.S)
    return m is None or m.group(1) == 'true'
STYLE = {'Body001': '#d9d9d9', 'Body003': '#f5e6a8', 'Body006': '#5c5c5c', 'Body004': '#ffc4c4',
         'Part__Feature': '#222222', 'Part__Feature001': '#222222', 'TopKeyPlate': '#f5ad45',
         'TopSwitchBar': '#a8c0f0', 'FrontKeyPlateA': '#f5ad45', 'FrontKeyPlateB': '#f5ad45',
         'I2CExpanderModule': '#80c090'}
parts = [(n, d.getObject(n).Shape, c) for n, c in STYLE.items() if visible(n) or n == 'Body004']
print('drawn:', [p[0] for p in parts])

def plane(axis, at):
    if axis == 'z': c = [V(-150, -200, at), V(250, -200, at), V(250, 200, at), V(-150, 200, at)]
    else: c = [V(at, -200, -100), V(at, 200, -100), V(at, 200, 100), V(at, -200, 100)]
    return Part.Face(Part.makePolygon(c + [c[0]]))
def faces2d(shape, axis, at):
    out = []
    for f in shape.common(plane(axis, at)).Faces:
        verts, codes = [], []
        for w in f.Wires:
            pts = w.discretize(Deflection=0.02)
            xy = [(p.x, p.y) if axis == 'z' else (p.y, p.z) for p in pts]
            verts += xy + [xy[0]]; codes += [Path.MOVETO] + [Path.LINETO] * (len(xy) - 1) + [Path.CLOSEPOLY]
        out.append(Path(verts, codes))
    return out
def draw(ax, axis, at, only=None):
    for n, s, c in parts:
        if only and n not in only: continue
        for p in faces2d(s, axis, at):
            ax.add_patch(PathPatch(p, fc=c, ec='k', lw=0.5, alpha=0.6 if n == 'I2CExpanderModule' and axis == 'z' else 1))

MX0, MX1, MY0, MY1 = 71.85, 98.85, -52.5, -31.5
PIN_X = [MX1 - 2.07 - 2.54 * k for k in range(10)]
ROWS = (-51.2, -48.66, -32.8)
fig, axs = plt.subplots(2, 2, figsize=(16, 11))
a = axs[0][0]
draw(a, 'z', 6.3, only=('Body003',))
a.add_patch(Rectangle((MX0, MY0), MX1 - MX0, MY1 - MY0, fc='#80c090', ec='g', alpha=0.3))
a.set_title('z 6.3: module pocket walls + 6 crush ribs (0.15 mm bite), 0.4 mm clearance', fontsize=9)
a = axs[0][1]
draw(a, 'z', 7.8, only=('Body003',))
a.add_patch(Rectangle((MX0, MY0), MX1 - MX0, MY1 - MY0, fc='none', ec='g', lw=1))
a.add_patch(Rectangle((MX0, -45.0), MX1 - MX0, 8.9, fc='none', ec='g', hatch='//', lw=0))
for y in ROWS:
    for x in PIN_X:
        a.add_patch(Circle((x, y), 1.0, fc='#c0c0c0', ec='k', lw=0.4)); a.plot(x, y, 'k.', ms=3)
a.text(85.35, -40.55, 'back face rests here only\n(y -45.0 .. -36.1)', ha='center', va='center', fontsize=8,
       bbox=dict(fc='white', ec='none', alpha=0.8))
a.set_title('z 7.8: through slots 7.5 / 4.6 mm over the pin rows; solder side need not be flat\n'
            '(grey = 2 mm solder fillets at the assumed pin positions)', fontsize=9)
for a in axs[0]:
    a.set_xlim(101, 69); a.set_ylim(-55, -29); a.set_aspect('equal'); a.grid(alpha=0.3)

def section(a, x, title, extra):
    draw(a, 'x', x)
    a.add_patch(Rectangle((-70, 14.6), 75, 1.6, fc='#9fcfb5', ec='k', lw=0.5, alpha=0.9))
    extra(a)
    a.set_xlim(-70, 3); a.set_ylim(-0.5, 21); a.set_aspect('equal'); a.grid(alpha=0.3)
    a.set_xlabel('y'); a.set_ylabel('z'); a.set_title(title, fontsize=9)
def x85(a):
    a.add_patch(Rectangle((-22.4, 12.75), 16.1, 1.85, fc='#c8a0d8', ec='k', lw=0.5))
    for y in ROWS:                                            # wire stubs, trimmed to 1.5 mm
        a.plot([y, y], [7.124, 8.624], color='#b04020', lw=1.5)
    a.annotate('solder + stubs <= 1.5 mm\nin open slots', (-48.66, 8.7), (-40, 11.6), fontsize=7,
               arrowprops=dict(arrowstyle='->', lw=0.6))
def x4775(a):
    a.add_patch(Rectangle((-42.6, 2.5), 24.6, 0.5, fc='#e87820', ec='none'))
    a.text(-30.3, 1.2, '0.5 mm foam tape', ha='center', fontsize=7)
section(axs[1][0], 85.0, 'section x 85: module back face on the support, chip 1.12 mm above the lid '
        '(3.5 mm module); purple = board parts', x85)
section(axs[1][1], 47.75, 'section x 47.75: battery top 11.9, lowest board part above it 13.6 (1.7 mm air)', x4775)
fig.tight_layout(); fig.savefig(OUT, dpi=100); print('saved', OUT)
