"""Provenance of the scalar vector math headers against their pinned upstream
git blobs (vectormath-scalar-manifest.tsv).  Forms:
  verbatim    the committed file is the upstream blob;
  crlf        upstream has CRLF line endings, stored LF: restore CRLF, compare;
  crlf+copy   as crlf, plus the one local change (the SIMD copies got the
              same edit in 1d380928a / 8dcaee6d1): the user-declared by-value
              copy assignment of the class is removed, declaration and
              definition, so copying is the implicit member-wise copy.  The
              check puts exactly that declaration and definition back, then
              restores CRLF and compares, so nothing else may differ.
Also refuses any file under scalar/ that the manifest does not pin.
usage: vectormath-scalar-provenance.py ROOT
"""
import hashlib
import os
import sys

NL = chr(10)
CR = chr(13)
root = sys.argv[1]
here = os.path.join(root, 'tests', 'sdk')
base = os.path.join(root, 'sdk', 'include', 'vectormath', 'scalar')
COMMENT = ('    // Copying is the implicit, trivial member-wise copy (a user-declared' + NL +
           '    // copy assignment made the implicit copy constructor deprecated).' + NL)


def blob_id(data):
    return hashlib.sha1(b'blob %d\0' % len(data) + data).hexdigest()


def undo_copy_change(text, cls):
    """Put back the declaration and definition the local change removed."""
    if text.count(COMMENT) != 1:
        raise ValueError('copy-change comment found %d times' % text.count(COMMENT))
    text = text.replace(COMMENT, '    inline %s& operator = (%s vec);' % (cls, cls) + NL, 1)
    anchor = 'inline' + NL + '%s&' % cls + NL + '%s::operator *= (' % cls
    if cls == 'boolInVec':
        anchor = 'inline' + NL + '%s&' % cls + NL + '%s::operator &= (' % cls
    if text.count(anchor) != 1:
        raise ValueError('definition anchor found %d times' % text.count(anchor))
    defn = ('inline' + NL + '%s&' % cls + NL + '%s::operator = (%s vec)' % (cls, cls) + NL +
            '{' + NL + '    mData = vec.mData;' + NL + '    return *this;' + NL + '}' + NL + NL)
    return text.replace(anchor, defn + anchor, 1)


rows = []
for line in open(os.path.join(here, 'vectormath-scalar-manifest.tsv'), encoding='utf-8'):
    if line.startswith('#') or not line.strip():
        continue
    rows.append(line.rstrip(NL).split('\t'))
bad = 0
for rel, blob, form in rows:
    path = os.path.join(base, rel)
    if not os.path.isfile(path):
        print('    missing %s' % rel)
        bad += 1
        continue
    data = open(path, 'rb').read()
    try:
        if form in ('crlf', 'crlf+copy'):
            text = data.decode('utf-8')
            if CR in text:
                raise ValueError('stored file has CR')
            if form == 'crlf+copy':
                text = undo_copy_change(text, os.path.splitext(os.path.basename(rel))[0])
            data = text.replace(NL, CR + NL).encode('utf-8')
        elif form != 'verbatim':
            raise ValueError('unknown form %s' % form)
    except ValueError as e:
        print('    %s: %s' % (rel, e))
        bad += 1
        continue
    got = blob_id(data)
    if got != blob:
        print('    %s (%s): %s, upstream %s' % (rel, form, got, blob))
        bad += 1
pinned = {r[0] for r in rows}
for d, _, files in os.walk(base):
    for f in files:
        rel = os.path.relpath(os.path.join(d, f), base).replace(os.sep, '/')
        if rel not in pinned:
            print('    unpinned file %s' % rel)
            bad += 1
forms = {}
for r in rows:
    forms[r[2]] = forms.get(r[2], 0) + 1
print('%d headers, %d problem(s) (%s)' % (len(rows), bad, ', '.join('%s %d' % kv for kv in sorted(forms.items()))))
sys.exit(1 if bad or not rows else 0)
