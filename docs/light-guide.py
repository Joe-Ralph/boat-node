#!/usr/bin/env python3
"""Makes docs/light-guide.pdf: one A4 page for the crew, to print and keep on the boat. Needs reportlab.

The codes come from firmware/src/node/status_light.cpp; the reasons are in docs/boatnode-light.md.
"""
import os
from reportlab.lib.colors import HexColor
from reportlab.lib.pagesizes import A4
from reportlab.lib.styles import ParagraphStyle
from reportlab.lib.units import mm
from reportlab.pdfgen import canvas
from reportlab.platypus import Paragraph

INK, LINE, DARK = HexColor("#14202B"), HexColor("#C9D1D8"), HexColor("#14202B")
GREEN, BLUE, ORANGE, RED, WHITE = map(HexColor, ("#2EE66B", "#4B9BFF", "#FF9A2E", "#FF4438", "#FFFFFF"))
W, H = A4
LEFT, RIGHT, BOX = 14 * mm, W - 14 * mm, 50 * mm

# (what to draw: circles or bars as (colour, x, width) in mm, 0 = a dot), the name of the light, its meaning, what to do
EVERY_DAY = [
    ([(GREEN, 4, 0)], "Green, 1 flash", "Land has your position. You are being tracked.", ""),
    ([(BLUE, 4, 0), (BLUE, 12, 0)], "Blue, 2 flashes", "Another boat is passing your position to land.",
     "This is normal far out. Stay within reach of other boats."),
    ([(ORANGE, 4, 0), (ORANGE, 12, 0), (ORANGE, 20, 0)], "Orange, 3 flashes", "Nobody has confirmed your position.",
     "Start the journey in the app. Put the box outside, where it sees the sky, antenna up. Wait 5 minutes. "
     "Still orange? Go closer to land or to other boats."),
    ([(GREEN, 4, 0), (RED, 22, 18)], "Then 1 long red", "The battery is low. Charge the box.",
     "It comes after the green, blue or orange, which still counts."),
]
CALL = [
    ([(RED, x, 0) for x in range(4, 44, 6)], "Red, very fast", "Your SOS is calling.", "It calls again and again until land answers. Leave the box on."),
    ([(GREEN, 1, 42)], "Green, stays on", "Land has your call for help.", "Stay with the boat."),
]
OTHER = [
    ([(WHITE, x, 0) for x in range(4, 32, 6)], "White, fast, for 5 seconds", "Your phone has found this box.", ""),
    ([(RED, 1, 14), (RED, 29, 14)], "Red, slow, on and off", "The box is broken. Don't go to sea with it.", ""),
    ([(None, 4, 0)], "No light for 10 seconds", "The box is off, or its battery is empty.", ""),
]

BIG = ParagraphStyle("big", fontName="Helvetica-Bold", fontSize=13.5, leading=16, textColor=INK)
SMALL = ParagraphStyle("small", fontName="Helvetica", fontSize=11, leading=13.5, textColor=INK)


def para(c, text, style, x, top, width):
    p = Paragraph(text, style)
    _, h = p.wrap(width, 1000)
    p.drawOn(c, x, top - h)
    return h


def heading(c, y, text):
    c.setFillColor(INK)
    c.setFont("Helvetica-Bold", 12)
    c.drawString(LEFT, y - 12, text)
    c.setStrokeColor(INK)
    c.setLineWidth(1.4)
    c.line(LEFT, y - 17, RIGHT, y - 17)
    return y - 17


def row(c, y, lights, name, meaning, todo):
    x, width = LEFT + BOX + 7 * mm, RIGHT - LEFT - BOX - 7 * mm
    text = Paragraph(meaning, BIG).wrap(width, 1000)[1] + (3 + Paragraph(todo, SMALL).wrap(width, 1000)[1] if todo else 0)
    high = max(17 * mm, text + 5 * mm)
    box, mid = 14 * mm, y - high / 2
    c.setFillColor(DARK)
    c.roundRect(LEFT, mid - box / 2, BOX, box, 5, stroke=0, fill=1)
    for colour, at, wide in lights:
        cx, cy = LEFT + (at + 2.5) * mm, mid + 2.3 * mm
        if colour is None:
            c.setStrokeColor(HexColor("#8A97A6"))
            c.setLineWidth(1.2)
            c.circle(cx, cy, 2.4 * mm, stroke=1, fill=0)
            continue
        c.setFillColor(colour)
        if wide:
            c.roundRect(cx, cy - 2.4 * mm, wide * mm, 4.8 * mm, 2.4 * mm, stroke=0, fill=1)
        else:
            c.circle(cx, cy, 2.4 * mm, stroke=0, fill=1)
    c.setFillColor(WHITE)
    c.setFont("Helvetica", 10)
    c.drawString(LEFT + 3 * mm, mid - 5 * mm, name)
    top = mid + text / 2
    top -= para(c, meaning, BIG, x, top, width)
    if todo:
        para(c, todo, SMALL, x, top - 3, width)
    c.setStrokeColor(LINE)
    c.setLineWidth(0.6)
    c.line(LEFT, y - high, RIGHT, y - high)
    return y - high


def main():
    c = canvas.Canvas(os.path.join(os.path.dirname(os.path.abspath(__file__)), "light-guide.pdf"), pagesize=A4, invariant=1)
    c.setTitle("What the light on your box says")
    c.setFillColor(INK)
    c.setFont("Helvetica-Bold", 23)
    c.drawString(LEFT, H - 21 * mm, "What the light on your box says")
    c.setFont("Helvetica", 13)
    c.drawString(LEFT, H - 28 * mm, "Look at the light for 5 seconds and count the flashes.")
    y = H - 32 * mm
    for title, rows in (("Every day", EVERY_DAY), ("When you call for help", CALL), ("Now and then", OTHER)):
        y = heading(c, y - 11, title)
        for r in rows:
            y = row(c, y, *r)
    width = RIGHT - LEFT - 8 * mm
    lines = [("In danger: hold the button for 3 seconds, until the light flashes red very fast.", BIG),
             ("A mistake? While it flashes red, hold the button for 3 seconds again.", SMALL),
             ("Green doesn't mean that someone is watching you at this moment. In danger, always call.", SMALL)]
    high = sum(Paragraph(t, s).wrap(width, 1000)[1] + 3 for t, s in lines) + 5 * mm
    y -= 5 * mm
    c.setStrokeColor(HexColor("#B3261E"))
    c.setLineWidth(1.8)
    c.roundRect(LEFT, y - high, RIGHT - LEFT, high, 5, stroke=1, fill=0)
    top = y - 2.5 * mm
    for t, s in lines:
        top -= para(c, t, s, LEFT + 4 * mm, top, width) + 3
    y -= high + 3 * mm
    y -= para(c, "The first boxes can't measure their battery, so the long red may not come. Charge them before every trip.", SMALL, LEFT, y, RIGHT - LEFT)
    assert y > 8 * mm, "more than one page"
    c.save()


if __name__ == "__main__":
    main()
