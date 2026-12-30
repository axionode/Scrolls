#!/usr/bin/env bash
# Downloads the vendored third-party sources and dictionaries (ADR-0001, ADR-0015).
# Run once when updating versions; the results are committed, the build never touches the network.
set -euo pipefail
cd "$(dirname "$0")/.."
TP=third_party; DICT=assets/dict
mkdir -p $TP/miniz $TP/pugixml $TP/md4c $TP/hunspell $DICT
tmp=$(mktemp -d)

# miniz 3.0.2 (MIT): ZIP and deflate
curl -fsSL -o $tmp/miniz.zip https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip
python3 -c "import zipfile,sys; z=zipfile.ZipFile('$tmp/miniz.zip'); [open('$TP/miniz/'+n,'wb').write(z.read(n)) for n in ('miniz.c','miniz.h','LICENSE')]"
echo "3.0.2" > $TP/miniz/VERSION

# pugixml 1.14 (MIT): XML
for f in src/pugixml.cpp src/pugixml.hpp src/pugiconfig.hpp LICENSE.md; do
  curl -fsSL -o $TP/pugixml/$(basename $f) https://raw.githubusercontent.com/zeux/pugixml/v1.14/$f; done
echo "1.14" > $TP/pugixml/VERSION

# md4c 0.5.2 (MIT): Markdown parser
for f in src/md4c.c src/md4c.h LICENSE.md; do
  curl -fsSL -o $TP/md4c/$(basename $f) https://raw.githubusercontent.com/mity/md4c/release-0.5.2/$f; done
echo "0.5.2" > $TP/md4c/VERSION

# Hunspell 1.7.2 (MPL 1.1 / GPL 2 / LGPL 2.1, used under MPL 1.1)
curl -fsSL -o $tmp/hunspell.tgz https://github.com/hunspell/hunspell/archive/refs/tags/v1.7.2.tar.gz
tar -xzf $tmp/hunspell.tgz -C $tmp
cp $tmp/hunspell-1.7.2/src/hunspell/*.cxx $tmp/hunspell-1.7.2/src/hunspell/*.hxx $tmp/hunspell-1.7.2/src/hunspell/*.h $TP/hunspell/ 2>/dev/null || true
for f in COPYING COPYING.LESSER COPYING.MPL license.hunspell license.myspell; do
  [ -f $tmp/hunspell-1.7.2/$f ] && cp $tmp/hunspell-1.7.2/$f $TP/hunspell/; done
echo "1.7.2" > $TP/hunspell/VERSION

# Dictionaries from LibreOffice (ru_RU: BSD-style, A. Lebedev; en_US: SCOWL)
D=https://raw.githubusercontent.com/LibreOffice/dictionaries/master
for f in ru_RU/ru_RU.aff ru_RU/ru_RU.dic ru_RU/README_ru_RU.txt en/en_US.aff en/en_US.dic en/README_en_US.txt cs_CZ/cs_CZ.aff cs_CZ/cs_CZ.dic; do
  curl -fsSL -o $DICT/$(basename $f) $D/$f; done
curl -fsSL -o $DICT/README_cs_CZ.txt $D/cs_CZ/README_en.txt
date -u +"LibreOffice/dictionaries master, fetched %Y-%m-%dT%H:%MZ" > $DICT/VERSION
# Hyphenation patterns of American English (hyph-utf8, G. Kuiken: free with the notice kept), see ADR-0029
H=https://raw.githubusercontent.com/hyphenation/tex-hyphen/master/hyph-utf8/tex/generic/hyph-utf8/patterns/txt
mkdir -p $TP/hyphen-en
for f in hyph-en-us.pat.txt hyph-en-us.hyp.txt; do curl -fsSL -o $TP/hyphen-en/$f $H/$f; done
python tools/gen_hyphen.py
rm -rf $tmp
echo done
