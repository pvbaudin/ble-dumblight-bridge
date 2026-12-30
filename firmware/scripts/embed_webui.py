"""Before each build: gzip ../webui/index.html into assets/, where the firmware embeds it from."""
import gzip
import os

Import("env")  # noqa: F821 - provided by PlatformIO

root = env.subst("$PROJECT_DIR")  # noqa: F821
src = os.path.join(root, "..", "webui", "index.html")
dst = os.path.join(root, "assets", "index.html.gz")
with open(src, "rb") as f:
    data = gzip.compress(f.read(), 9, mtime=0)
old = open(dst, "rb").read() if os.path.exists(dst) else None
if data != old:
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with open(dst, "wb") as f:
        f.write(data)
print(f"web UI: {len(data)} bytes gzipped")
