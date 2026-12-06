#!/usr/bin/env python3
"""Saves the AppStream metainfo's screenshots, as GNOME shows the window, against the fake tailscaled.

Run as `metainfo_screenshots.py TAILSPIN FOLDER POLICY [FONTS]` with an X display
that no window manager or compositing manager runs on, as `make
metainfo-screenshots` does under Xvfb,
TAILSPIN being the tests' build, which reads the administrator's policy at
POLICY. It runs the state of readme_images.py that shows the metainfo's pages,
with its checks and its tidier fake tailnet, in libadwaita's light style, as
GNOME's defaults have it: the title bar with close alone, and Adwaita Sans at
11 points, from FONTS, a folder that has its files, or from the fonts installed.
It stands in for GNOME Shell's compositing manager, which no window manager
needs to run for: it takes the X screen's compositing manager selection and
says the screen supports _GTK_FRAME_EXTENTS, so GTK draws the window's rounded
corners and its shadow, as it does under GNOME Shell, and takes what it said
back as it ends. It moves the pointer to the screen's far corner, off the
window and its shadow. It writes each picture
as FOLDER/NAME.png, compressed as readme_images.py's are, and removes the
folder's other PNG files. It fails if fontconfig doesn't find Adwaita Sans, if
Tailspin fails as screenshots.py has it, if a window manager or compositing
manager runs on the screen, or if a picture is over 150 KiB. CI
checks that the pictures committed are the ones it makes.
"""

import ctypes
import ctypes.util
import os
import sys
import tempfile
from xml.sax.saxutils import escape

import readme_images
import screenshots

# The metainfo's screenshots, in its order, by name, and the pages they are, as Tailspin names them.
PICTURES = [
    ("main-window", "connected"),
    ("exit-nodes", "automatic"),
    ("mini-window", "mini"),
    ("services", "services"),
    ("ping", "ping"),
    ("send-files", "send-to"),
]

# The README's state that shows them all.
STATES = [state for state in readme_images.STATES if "connected" in state[2]]

# GNOME's defaults, as org.gnome.desktop.interface and org.gnome.desktop.wm.preferences have them.
GTK_SETTINGS = """[Settings]
gtk-decoration-layout=appmenu:close
gtk-font-name=Adwaita Sans 11
gtk-xft-antialias=1
gtk-xft-hinting=1
gtk-xft-hintstyle=hintslight
gtk-xft-rgba=none
"""

FONTS_CONFIG = """<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <include ignore_missing="yes">/etc/fonts/fonts.conf</include>
  <dir>%s</dir>
  <cachedir>%s</cachedir>
</fontconfig>
"""

LIMIT = 150 * 1024


class Screen:
    """The X display's default screen, through Xlib, as the stand-in for a compositing manager."""

    def __init__(self):
        name = ctypes.util.find_library("X11")
        if name is None:
            raise OSError("there's no Xlib")
        x = ctypes.CDLL(name)
        x.XOpenDisplay.restype = ctypes.c_void_p
        x.XOpenDisplay.argtypes = [ctypes.c_char_p]
        x.XDefaultScreen.argtypes = [ctypes.c_void_p]
        x.XRootWindow.restype = ctypes.c_ulong
        x.XRootWindow.argtypes = [ctypes.c_void_p, ctypes.c_int]
        x.XDisplayWidth.argtypes = [ctypes.c_void_p, ctypes.c_int]
        x.XDisplayHeight.argtypes = [ctypes.c_void_p, ctypes.c_int]
        x.XInternAtom.restype = ctypes.c_ulong
        x.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
        x.XCreateSimpleWindow.restype = ctypes.c_ulong
        x.XCreateSimpleWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
                                          ctypes.c_uint, ctypes.c_uint, ctypes.c_uint, ctypes.c_ulong,
                                          ctypes.c_ulong]
        x.XDeleteProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong]
        x.XChangeProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong,
                                      ctypes.c_int, ctypes.c_int, ctypes.c_void_p, ctypes.c_int]
        x.XGetSelectionOwner.restype = ctypes.c_ulong
        x.XGetSelectionOwner.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        x.XSetSelectionOwner.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
        x.XWarpPointer.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
                                   ctypes.c_uint, ctypes.c_uint, ctypes.c_int, ctypes.c_int]
        x.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
        x.XCloseDisplay.argtypes = [ctypes.c_void_p]
        self.x = x
        self.display = x.XOpenDisplay(None)
        if not self.display:
            raise OSError("can't open the X display")
        self.screen = x.XDefaultScreen(self.display)
        self.root = x.XRootWindow(self.display, self.screen)
        self.standing_in = False

    def atom(self, name):
        return self.x.XInternAtom(self.display, name.encode(), 0)

    def stand_in(self):
        """Takes the screen's compositing manager selection, and says the screen supports
        _GTK_FRAME_EXTENTS, as GNOME Shell does, through a window of its own that it names as the
        window manager's, as the EWMH has it; GDK then takes the screen for one that draws the
        shadows clients draw. Fails if a window manager or compositing manager holds its
        selection."""
        x, display = self.x, self.display
        if x.XGetSelectionOwner(display, self.atom("WM_S%d" % self.screen)):
            raise OSError("a window manager runs on the X display")
        selection = self.atom("_NET_WM_CM_S%d" % self.screen)
        if x.XGetSelectionOwner(display, selection):
            raise OSError("a compositing manager already runs on the X display")
        self.standing_in = True
        window = x.XCreateSimpleWindow(display, self.root, -1, -1, 1, 1, 0, 0, 0)
        xa_atom, xa_window, replace = 4, 33, 0
        check = (ctypes.c_ulong * 1)(window)
        x.XChangeProperty(display, self.root, self.atom("_NET_SUPPORTING_WM_CHECK"), xa_window, 32, replace,
                          check, 1)
        x.XChangeProperty(display, window, self.atom("_NET_SUPPORTING_WM_CHECK"), xa_window, 32, replace,
                          check, 1)
        supported = (ctypes.c_ulong * 1)(self.atom("_GTK_FRAME_EXTENTS"))
        x.XChangeProperty(display, self.root, self.atom("_NET_SUPPORTED"), xa_atom, 32, replace, supported, 1)
        x.XSetSelectionOwner(display, selection, window, 0)
        x.XSync(display, 0)
        if x.XGetSelectionOwner(display, selection) != window:
            raise OSError("couldn't take the X display's compositing manager selection")

    def pointer_to_corner(self):
        """Moves the pointer to the screen's bottom right corner."""
        x = self.x
        x.XWarpPointer(self.display, 0, self.root, 0, 0, 0, 0, x.XDisplayWidth(self.display, self.screen) - 1,
                       x.XDisplayHeight(self.display, self.screen) - 1)
        x.XSync(self.display, 0)

    def close(self):
        """Takes back what the stand-in said of the screen, and closes the display, which lets the
        selection go."""
        if self.standing_in:
            for name in ("_NET_SUPPORTING_WM_CHECK", "_NET_SUPPORTED"):
                self.x.XDeleteProperty(self.display, self.root, self.atom(name))
        self.x.XCloseDisplay(self.display)


def font_family(config_file, name):
    """The family fontconfig gives for name, with the configuration at config_file, or the
    system's if None; None if fontconfig gives none."""
    library = ctypes.util.find_library("fontconfig")
    if library is None:
        return None
    fc = ctypes.CDLL(library)
    for function in ("FcInitLoadConfigAndFonts", "FcConfigCreate", "FcNameParse", "FcFontMatch"):
        getattr(fc, function).restype = ctypes.c_void_p
    fc.FcConfigParseAndLoad.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
    fc.FcConfigBuildFonts.argtypes = [ctypes.c_void_p]
    fc.FcConfigDestroy.argtypes = [ctypes.c_void_p]
    fc.FcNameParse.argtypes = [ctypes.c_char_p]
    fc.FcConfigSubstitute.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int]
    fc.FcDefaultSubstitute.argtypes = [ctypes.c_void_p]
    fc.FcFontMatch.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
    fc.FcPatternGetString.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int,
                                      ctypes.POINTER(ctypes.c_char_p)]
    fc.FcPatternDestroy.argtypes = [ctypes.c_void_p]
    if config_file is None:
        config = fc.FcInitLoadConfigAndFonts()
    else:
        config = fc.FcConfigCreate()
        if config and not (fc.FcConfigParseAndLoad(config, config_file.encode(), 1) and fc.FcConfigBuildFonts(config)):
            fc.FcConfigDestroy(config)
            config = None
    if not config:
        return None
    pattern = fc.FcNameParse(name.encode())
    fc.FcConfigSubstitute(config, pattern, 0)  # FcMatchPattern
    fc.FcDefaultSubstitute(pattern)
    result = ctypes.c_int()
    match = fc.FcFontMatch(config, pattern, ctypes.byref(result))
    family = ctypes.c_char_p()
    found = None
    if match and fc.FcPatternGetString(match, b"family", 0, ctypes.byref(family)) == 0:
        found = family.value.decode()
    if match:
        fc.FcPatternDestroy(match)
    fc.FcPatternDestroy(pattern)
    fc.FcConfigDestroy(config)
    return found


def environment(folder, fonts):
    """GNOME's settings, in folder, and Adwaita Sans from fonts, if given, for Tailspin."""
    gtk = os.path.join(folder, "config", "gtk-4.0")
    os.makedirs(gtk)
    with open(os.path.join(gtk, "settings.ini"), "w", encoding="utf-8") as f:
        f.write(GTK_SETTINGS)
    variables = {"ADW_DEBUG_COLOR_SCHEME": "prefer-light", "XDG_CONFIG_HOME": os.path.join(folder, "config")}
    if fonts:
        path = os.path.join(folder, "fonts.conf")
        with open(path, "w", encoding="utf-8") as f:
            f.write(FONTS_CONFIG % (escape(os.path.abspath(fonts)), escape(os.path.join(folder, "fontconfig"))))
        variables["FONTCONFIG_FILE"] = path
    return variables


def main():
    if len(sys.argv) not in (4, 5):
        sys.exit("usage: metainfo_screenshots.py TAILSPIN FOLDER POLICY [FONTS]")
    tailspin, folder, policy = sys.argv[1:4]
    fonts = sys.argv[4] if len(sys.argv) == 5 else ""
    sys.stdout.reconfigure(line_buffering=True)  # keep stdout in step with stderr in logs
    if fonts and not os.path.isfile(os.path.join(fonts, "AdwaitaSans-Regular.ttf")):
        sys.exit("metainfo_screenshots: %s doesn't have AdwaitaSans-Regular.ttf" % fonts)
    os.makedirs(folder, exist_ok=True)

    try:
        screen = Screen()
    except OSError as e:
        sys.exit("metainfo_screenshots: %s" % e)
    problems = []
    try:
        with tempfile.TemporaryDirectory(prefix="tailspin-metainfo-") as scratch:
            variables = environment(scratch, fonts)
            family = font_family(variables.get("FONTCONFIG_FILE"), "Adwaita Sans")
            if family != "Adwaita Sans":
                sys.exit("metainfo_screenshots: fontconfig gives %s for Adwaita Sans: set ADWAITA_FONTS to a folder "
                         "that has its files" % (family or "nothing"))
            try:
                screen.stand_in()
            except OSError as e:
                sys.exit("metainfo_screenshots: %s" % e)
            screen.pointer_to_corner()
            pages = os.path.join(scratch, "pages")
            os.makedirs(pages)
            problems = screenshots.run_states(tailspin, pages, policy, STATES, variables)
            if not problems:
                for name, page in PICTURES:
                    path = os.path.join(folder, name + ".png")
                    size = readme_images.optimise(os.path.join(pages, page + ".png"), path)
                    print(path)
                    if size > LIMIT:
                        problems.append("%s is %d KiB, over %d KiB" % (path, (size + 1023) // 1024, LIMIT // 1024))
    finally:
        screen.close()

    if not problems:
        # Pictures the metainfo no longer shows go, so that a folder that has them isn't up to date.
        made = {name + ".png" for name, _ in PICTURES}
        for name in sorted(os.listdir(folder)):
            if name.endswith(".png") and name not in made:
                os.remove(os.path.join(folder, name))
                print("removed " + os.path.join(folder, name))

    for problem in problems:
        print("metainfo_screenshots: " + problem, file=sys.stderr)
    if problems:
        return 1
    print("metainfo_screenshots: saved %d pictures in %s" % (len(PICTURES), folder))
    return 0


if __name__ == "__main__":
    sys.exit(main())
