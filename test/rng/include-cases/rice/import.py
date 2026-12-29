"""Refresh the Rice case with python import.py STANDOC_MODELS METANORMA.

Sources: metanorma/standoc-models 61c605da and metanorma/metanorma 3b2a169.
Keep the relative include/externalRef tree from grammars/copy.sh. Apply the
same entry-point namespace and the one UnitsML substitution from #1256 so
the test can run independently of nsName support.
"""
from pathlib import Path
import shutil
import sys

models, metanorma = map(Path, sys.argv[1:])
dest = Path(__file__).parent
grammar = models / "grammars"
for filename in ("basicdoc.rng", "reqt.rng", "biblio.rng", "biblio-standoc.rng",
                 "metanorma-mathml.rng", "standoc.rng", "standoc-compile.rng",
                 *(p.name for p in grammar.glob("mathml4*.rng"))):
    data = (grammar / filename).read_bytes()
    if filename == "standoc-compile.rng":
        data = data.replace(b"<grammar ", b'<grammar ns="https://www.metanorma.org/ns/standoc" ', 1)
    if filename == "standoc.rng":
        units = b'<nsName ns="https://schema.unitsml.org/unitsml/1.0"/>'
        assert data.count(units) == 1
        data = data.replace(units, b"<anyName/>")
    (dest / filename).write_bytes(data)
shutil.copyfile(metanorma / "spec/fixtures/mko/iso-semantic.xml", dest / "iso-semantic.xml")
