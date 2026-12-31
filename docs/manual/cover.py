"""The cover: the turntable of the app icon under the title. Coordinates are in PDF points."""
from pathlib import Path

from reportlab.lib.colors import HexColor, white
from reportlab.pdfbase.pdfmetrics import stringWidth

# The pad colours of the Classic HOME grid. layout.py takes its chapter colours from them.
SPECTRUM = tuple(map(HexColor, (
    '#ff5245', '#ff6a2a', '#ff8e17', '#ffae20',
    '#ffcc34', '#ffe641', '#bde842', '#2de585',
    '#03dbbc', '#22d2df', '#30a8fd', '#677aff',
    '#906aff', '#ce5cec', '#fe59bd', '#ff4372',
)))
ICE = HexColor('#b9cfdb')
ART = Path(__file__).with_name('cover.jpg')  # a whole page, without the words


def tracked(c, x, y, words, font, size, spacing, color=white, right=False):
    if right:
        x -= stringWidth(words, font, size) + (len(words)-1)*spacing
    t = c.beginText(x, y)
    t.setFont(font, size)
    t.setCharSpace(spacing)
    t.setFillColor(color)
    t.textOut(words)
    t.setCharSpace(0)
    c.drawText(t)


def cover(c, version):
    c.bookmarkPage("cover")
    c.drawImage(str(ART), 0, 0, 612, 792)
    tracked(c, 47, 738, "TORAIZ SP-16", 'InterBold', 11.4, 1.3, ICE)
    tracked(c, 565, 738, "FOUR-DECK DJ MIXER", "Mono", 10.5, .68, ICE, True)
    c.setLineWidth(.6)
    c.setStrokeColor(HexColor('#425363'))
    c.line(47, 719, 565, 719)
    tracked(c, 39, 610, "DriftMix", "InterBold", 121, -5.5)
    tracked(c, 45, 562, "User Manual", "InterLight", 36, -.9, ICE)
    c.line(47, 85, 565, 85)
    tracked(c, 47, 55, "VERSION  "+version, "Mono", 10.25, .48, ICE)
    tracked(c, 565, 55, "4 DECKS  /  16 PADS", "Mono", 10.25, .48, ICE, True)
    c.showPage()
