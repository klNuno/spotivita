"""Login and media requests must share certificate verification on every host."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
options = []
for path in (root / "src").glob("*.cpp"):
    options.extend(re.findall(r"CURLOPT_SSL_VERIFY(HOST|PEER),\s*([^;]+?)\);", path.read_text()))
assert sorted(options) == [("HOST", "2L"), ("PEER", "1L")], options
print("PASS single TLS policy with host and chain verification")
