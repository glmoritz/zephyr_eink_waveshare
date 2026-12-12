# Restore the GUI state (camera, colours, visibility) of a Case-v2 file written headless.
#
# freecadcmd saves no GuiDocument.xml, so files from keyplates.py / wiring.py open with a
# junk camera and default grey parts. This runs in the FreeCAD GUI, copies every view
# setting from REF (the last file saved from the GUI) onto DOC by object name, shows only
# each body's tip, colours the new parts, puts back REF's camera and saves DOC in place.
#
#   DOC=Case-v2.FCStd REF=Case-v2.before-keyplates.FCStd freecad scripts/restore_gui.py
# (opens a FreeCAD window for a few seconds; it closes itself when done)
import os, re, html, zipfile, traceback
import FreeCAD as App, FreeCADGui as Gui

DOC = os.path.abspath(os.environ.get('DOC', 'Case-v2.FCStd'))
REF = os.path.abspath(os.environ.get('REF', 'Case-v2.before-keyplates.FCStd'))
LOG = os.environ.get('LOG')
COPY = ('ShapeAppearance', 'ShapeColor', 'Transparency', 'LineColor', 'LineWidth', 'PointColor',
        'PointSize', 'DisplayMode', 'DisplayModeBody', 'Selectable', 'DrawStyle', 'Lighting')
NEW_COLOURS = {                       # parts that REF does not have
    'TopKeyPlate': (0.96, 0.55, 0.15), 'FrontKeyPlateA': (0.96, 0.55, 0.15),
    'FrontKeyPlateB': (0.96, 0.55, 0.15), 'TopSwitchBar': (0.55, 0.70, 0.95),
    'I2CExpanderModule': (0.10, 0.50, 0.25),
}

def log(msg):
    print(msg)
    if LOG:
        with open(LOG, 'a') as f:
            f.write(msg + '\n')

def ref_camera(path):
    with zipfile.ZipFile(path) as z:
        xml = z.read('GuiDocument.xml').decode('utf-8', 'replace')
    m = re.search(r'<Camera settings="([^"]*)"', xml)
    return html.unescape(m.group(1)) if m else None

def copy_view(src_vo, dst_vo):
    for p in COPY:
        if p in src_vo.PropertiesList and p in dst_vo.PropertiesList:
            val = getattr(src_vo, p)
            if p == 'ShapeAppearance' and len(val) > 1:
                val = val[:1]                    # face count may have changed
            try:
                setattr(dst_vo, p, val)
            except Exception:
                pass

def main():
    ref = App.openDocument(REF)
    doc = App.openDocument(DOC)
    gref, gdoc = Gui.getDocument(ref.Name), Gui.getDocument(doc.Name)
    copied = 0
    for o in doc.Objects:
        r = ref.getObject(o.Name)
        if r is not None and gref.getObject(r.Name) and gdoc.getObject(o.Name):
            copy_view(gref.getObject(r.Name), gdoc.getObject(o.Name))
            gdoc.getObject(o.Name).Visibility = gref.getObject(r.Name).Visibility
            copied += 1
    for name, rgb in NEW_COLOURS.items():
        vo = gdoc.getObject(name)
        if vo:
            vo.ShapeColor = rgb
            vo.Visibility = True
    for b in doc.Objects:                        # one visible solid per body: its tip
        if b.TypeId != 'PartDesign::Body':
            continue
        for f in b.Group:
            vo = gdoc.getObject(f.Name)
            if vo and f.TypeId.startswith(('PartDesign::', 'Sketcher::', 'App::Origin')):
                vo.Visibility = (f == b.Tip)
    cam = ref_camera(REF)
    if cam:
        gdoc.activeView().setCamera(cam)
    App.closeDocument(ref.Name)
    doc.save()
    log('restore_gui: copied %d view providers, camera %s, saved %s' % (copied, 'restored' if cam else 'MISSING', DOC))

try:
    main()
except Exception:
    log(traceback.format_exc())
os._exit(0)
