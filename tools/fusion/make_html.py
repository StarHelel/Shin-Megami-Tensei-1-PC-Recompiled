#!/usr/bin/env python3
"""Join app.html, engine.js, ui.js and the extracted data into one page:  python make_html.py DATA.json OUT.html [--touch]

--touch: the Android app's page (touch layout, see ".touch" in app.html)."""
import pathlib
import sys

here = pathlib.Path(__file__).resolve().parent
read = lambda n: (here / n).read_text(encoding="utf8")
page = read("app.html")
for mark, text in (("/*ENGINE*/", read("engine.js")), ("/*UI*/", read("ui.js")),
                   ("/*DATA*/null", pathlib.Path(sys.argv[1]).read_text(encoding="utf8").replace("</", "<\\/"))):
    assert page.count(mark) == 1, mark
    page = page.replace(mark, text)
if "--touch" in sys.argv[3:]:
    assert page.count('<html lang="en">') == 1
    page = page.replace('<html lang="en">', '<html lang="en" class="touch">')
pathlib.Path(sys.argv[2]).write_text(page, encoding="utf8")
print(f"{sys.argv[2]}: {len(page) / 1e3:.0f} kB")
