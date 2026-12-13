"""Build one local HTML file from the same assets used by the served PWA."""
import base64
import sys
from pathlib import Path

web = Path(__file__).resolve().parent.parent / "web"
output = Path(sys.argv[1])
page = (web / "index.html").read_text(encoding="utf-8")
styles = (web / "style.css").read_text(encoding="utf-8")
icon = base64.b64encode((web / "icon-192.png").read_bytes()).decode("ascii")
page = page.replace('<link rel="stylesheet" href="./style.css">', f'<style>\n{styles}</style>')
page = page.replace('  <link rel="manifest" id="manifest">\n', '')
page = page.replace('./icon-192.png', f'data:image/png;base64,{icon}')

scripts = []
for name in ("serial.js", "isp.js", "flash.js", "rotator.js", "app.js"):
    tag = f'  <script defer src="./{name}"></script>\n'
    if tag not in page:
        raise SystemExit(f"Missing script tag for {name}")
    page = page.replace(tag, "")
    scripts.append((web / name).read_text(encoding="utf-8"))

inline_scripts = ''.join(f'<script>\n{code}</script>\n' for code in scripts)
page = page.replace('</body>', inline_scripts + '</body>')
output.parent.mkdir(parents=True, exist_ok=True)
output.write_text(page, encoding="utf-8")
