"""Package the PD-3050 Web Serial installer and its checked release image."""
from hashlib import sha256
from pathlib import Path
import re
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo


ROOT = Path(__file__).resolve().parent.parent
SITE = ROOT / 'build' / 'webinstaller'
IMAGES = ('pd3050-panel-j6.hex', 'pd3050-control.hex', 'pd3050-control-j6.hex')
ASSETS = (
    'index.html', 'style.css', 'app.js', 'serial.js', 'isp.js', 'flash.js', 'rotator.js',
    'app.webmanifest', 'icon-192.png', 'icon-512.png', 'sw.js',
)


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise SystemExit(f'Expected a single template marker: {old}')
    return text.replace(old, new)


files = {name: (ROOT / 'web' / name).read_bytes() for name in ASSETS}
page = files['index.html'].decode('utf-8')
checksums = ''
for name in IMAGES:
    image = (ROOT / 'firmware' / name).read_bytes()
    digest = sha256(image).hexdigest()
    checksums += f'{digest}  {name}\n'
    files[f'firmware/{name}'] = image
    page = replace_once(page, f'<option value="{name}">',
                        f'<option value="{name}" data-sha256="{digest}">')
if (ROOT / 'firmware' / 'SHA256SUMS').read_text(encoding='ascii') != checksums:
    raise SystemExit('Firmware checksums do not match firmware/SHA256SUMS')
files['firmware/SHA256SUMS'] = checksums.encode('ascii')
files['.nojekyll'] = b''
files['index.html'] = page.encode('utf-8')

# Change the PWA cache whenever a packaged asset changes. Cache the firmware
# alongside the HTML so a previously installed copy can still load its image.
cache_hash = sha256()
for name, contents in sorted(files.items()):
    cache_hash.update(name.encode('ascii') + b'\0' + sha256(contents).digest())
worker = files['sw.js'].decode('utf-8')
cache_marker = re.search(r"const cacheName = 'pd3050-panel-v\d+';", worker)
if not cache_marker:
    raise SystemExit('Missing service worker cache name')
worker = replace_once(worker, cache_marker[0],
                      f"const cacheName = 'pd3050-panel-{cache_hash.hexdigest()[:16]}';")
firmware_files = ', '.join(f"'./firmware/{name}'" for name in IMAGES)
files['sw.js'] = replace_once(worker, "'./icon-512.png'];",
                              f"'./icon-512.png', {firmware_files}];").encode('utf-8')

for path in SITE.rglob('*'):
    if path.is_file() and path.relative_to(SITE).as_posix() not in files:
        raise SystemExit(f'Unexpected file in publication directory: {path}')

archive = SITE.with_name('PD-3050-webinstaller.zip')
for name, contents in files.items():
    target = SITE / name
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(contents)

with ZipFile(archive, 'w') as output:
    for name, contents in sorted(files.items()):
        info = ZipInfo(name)
        info.external_attr = 0o100644 << 16
        output.writestr(info, contents, compress_type=ZIP_DEFLATED)

print(f'{SITE.relative_to(ROOT)} and {archive.relative_to(ROOT)}\n{checksums}', end='')
