#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
T=$(mktemp -d /tmp/voidix-rich.XXXXXX)
cc -O2 -Idesktop/vapps -Idesktop/vkit tests/writer/rich.c desktop/vapps/wdoc.c desktop/vapps/steps.c desktop/vapps/wdocx.c desktop/vapps/vzip.c desktop/vkit/vk_z.c -o "$T/rich"
python3 -I tests/writer/sample.py "$T/test.png"
cd "$T"
./rich
python3 -I - <<'PY'
from zipfile import ZipFile
from xml.etree import ElementTree as ET
with ZipFile('test.docx') as z:
    assert z.testzip() is None
    parts = {k:ET.fromstring(z.read(k)) for k in z.namelist() if k.endswith(('.xml','.rels'))}
    doc = parts['word/document.xml']
    for tag,count in [('tbl',1),('tr',2),('tc',4),('pageBreakBefore',1),('inline',1)]:
        assert len(doc.findall('.//{*}'+tag))==count, tag
    image = doc.find('.//{*}blip').get('{http://schemas.openxmlformats.org/officeDocument/2006/relationships}embed')
    target = parts['word/_rels/document.xml.rels'].find("*[@Id='%s']"%image).get('Target')
    assert z.read('word/'+target)==open('test.png','rb').read()
print('VXD1, VXD2, undo, invalid inputs, plain text and Word XML/media OK')
PY
