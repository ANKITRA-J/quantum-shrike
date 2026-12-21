"""Build a static site with board-only Studio without bundling the local API or device identifiers."""
from pathlib import Path
import shutil

root = Path(__file__).resolve().parents[1]
out = root / 'build/site'
(out / 'studio').mkdir(exist_ok=True, parents=True)
for name in ('index.html', 'site.js', 'site.css', 'shrike-fi.png', 'architecture.png', 'shrike.excalidraw'):
    shutil.copyfile(root / 'site' / name, out / name)
data = (root / 'docs/data/summary.json').read_text()
(out / 'measurements.js').write_text('const measurements=' + data.strip() + ';\n')
(out / 'studio/vendor').mkdir(exist_ok=True)
for name in ('engine.js', 'workbench.js', 'guide.js', 'workbench.css', 'board.js', 'serial.js', 'shrike-back.png', 'vicharak.png',
             'vendor/sha3.min.js', 'vendor/LICENSE.txt'):
    shutil.copyfile(root / 'host/studio' / name, out / 'studio' / name)
html = (root / 'host/studio/index.html').read_text()
(out / 'studio/index.html').write_text(html.replace('<head>', '<head>\n  <meta name="static-studio" content="web-serial">'))
report = (root / 'docs/TECHNICAL_REPORT.md').read_text()
url = "https://github.com/ANKITRA-J/quantum-shrike/blob/main/"
report = report.replace("](../host/", "]("+url+"host/").replace("](TESTING.md)", "]("+url+"docs/TESTING.md)")
(out / 'data').mkdir(exist_ok=True)
for name in ('board-v1.json', 'board-v2.json'):
    shutil.copyfile(root / 'docs/data' / name, out / 'data' / name)
(out / 'report.md').write_text(report)
print(out / 'index.html')
