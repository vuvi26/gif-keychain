# Baut src/web_page.h aus den Dateien in diesem Ordner.
# Nur nötig, wenn du die Upload-Seite änderst:  python web/build_page.py
from pathlib import Path
d = Path(__file__).parent
codec = (d / 'gifcodec.js').read_text(encoding='utf-8').split('if (typeof module')[0]
html = (d / 'page_head.html').read_text(encoding='utf-8') + codec + (d / 'page_app.js').read_text(encoding='utf-8') + '</script></body></html>\n'
assert ')rawliteral' not in html
(d.parent / 'src' / 'web_page.h').write_text(
    '// Automatisch erzeugt von web/build_page.py – nicht direkt bearbeiten\n#pragma once\n#include <Arduino.h>\n'
    'const char INDEX_HTML[] PROGMEM = R"rawliteral(\n' + html + ')rawliteral";\n', encoding='utf-8')
print('web_page.h erzeugt,', len(html), 'Bytes')
