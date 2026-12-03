"""Pack one native admin script for direct gzip delivery from flash."""
import gzip
import sys
from pathlib import Path

output, *sources = map(Path, sys.argv[1:])
output.write_bytes(gzip.compress(b"\n".join(path.read_bytes() for path in sources), compresslevel=9, mtime=0))
