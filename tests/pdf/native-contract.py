"""Run the real native layer and check the public-header/export boundary."""
from pathlib import Path
import re
import subprocess
import sys

binary, library, headers = sys.argv[1:]
subprocess.run([binary], check=True)
symbols = subprocess.check_output(
    (['nm', '-gU', '-C', library] if sys.platform == 'darwin' else
     ['nm', '-D', '--defined-only', '--demangle', library]), text=True)
leaks = [row for row in symbols.splitlines()
         if 'poppler::' in row or re.search(r'\b[TW] freej::Pdf(?:Document|PageController)::', row)]
assert not leaks, 'private PDF symbols escaped: ' + '\n'.join(leaks)
assert 'PDFLayer::open(char const*)' in symbols, 'native concrete layer is not exported'
public = list(Path(headers).glob('*.h'))
assert Path(headers, 'pdf_layer.h') in public
for header in public:
    assert not re.search(r'#\s*include[^\n]*[Pp]oppler|poppler::', header.read_text()), header
print(f'PDF SDK boundary: {len(public)} public headers, 0 backend API/Poppler exports')
