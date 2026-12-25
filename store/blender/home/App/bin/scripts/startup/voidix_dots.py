"""Room for Voidix's three window dots in the top-left corner. They are drawn over Blender's window, on top of its menus.
With the Home icon installed (its .app file says "buttons = X,Y") they lie in the top bar; without it, lower, on the edge between
the top bar and the editor below, so that editor's header starts further right too."""
import bpy

WIDTH = 3.3     # in Blender's units (20 pixels at size 1)


def _in_top_bar():
    try:
        with open('/usr/share/apps/blender.app') as f:
            return any(l.split('=')[0].strip() == 'buttons' for l in f)
    except OSError:
        return False


def _room(layout):
    r = layout.row()
    r.ui_units_x = WIDTH
    r.label(text='')


def _top_bar(self, context):
    if context.region.alignment != 'RIGHT' and not context.window.screen.show_fullscreen:
        _room(self.layout)


def _corner(self, context):
    a, w = context.area, context.window
    if a and a.x < 20 and a.y + a.height > w.height - 45 * context.preferences.system.ui_scale and context.region.alignment == 'TOP':
        _room(self.layout)


def _headers():
    return [c for c in bpy.types.Header.__subclasses__()
            if getattr(c, 'bl_region_type', 'HEADER') == 'HEADER' and c.bl_space_type not in {'TOPBAR', 'STATUSBAR'}]


def register():
    bpy.types.TOPBAR_HT_upper_bar.prepend(_top_bar)
    if not _in_top_bar():
        for c in _headers():
            c.prepend(_corner)


def unregister():
    bpy.types.TOPBAR_HT_upper_bar.remove(_top_bar)
    if not _in_top_bar():
        for c in _headers():
            c.remove(_corner)
