#!/usr/bin/env python3
# Embeds a TTF as a C array header for the kiosk UI (see src/kiosk/ui/font_open_sans.h).
# Usage: embed_font.py <font.ttf> <out.h>
import sys, hashlib
src, out = sys.argv[1], sys.argv[2]
data = open(src, 'rb').read()
lines = []
lines.append('#ifndef DOSBOX_KIOSK_FONT_OPEN_SANS_H')
lines.append('#define DOSBOX_KIOSK_FONT_OPEN_SANS_H')
lines.append('')
lines.append('// Open Sans Regular 3.003 (contrib/fonts/OpenSans-Regular.ttf), embedded so the appliance does')
lines.append('// not depend on an install path. Copyright 2020 The Open Sans Project Authors; SIL Open Font')
lines.append('// License 1.1, see contrib/fonts/OpenSans-OFL.txt. Generated; regenerate with')
lines.append('//   python contrib/kiosk/tools/embed_font.py contrib/fonts/OpenSans-Regular.ttf src/kiosk/ui/font_open_sans.h')
lines.append('// SHA-256 of the source: ' + hashlib.sha256(data).hexdigest())
lines.append('// Include from one translation unit only (kiosk_ui.cpp): each includer gets its own copy.')
lines.append('')
lines.append('static const unsigned int kOpenSansRegularTtfSize = %du;' % len(data))
lines.append('static const unsigned char kOpenSansRegularTtf[%d] = {' % len(data))
row = []
cur = ''
for b in data:
    piece = '%d,' % b
    if len(cur) + len(piece) > 100:
        lines.append(cur)
        cur = ''
    cur += piece
if cur:
    lines.append(cur)
lines.append('};')
lines.append('')
lines.append('#endif // DOSBOX_KIOSK_FONT_OPEN_SANS_H')
open(out, 'wb').write(('\r\n'.join(lines) + '\r\n').encode('ascii'))
print(out, len(data), 'bytes')
