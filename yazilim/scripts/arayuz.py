# arayuz/index.html dosyasını sıkıştırıp yazılımın içine koyar. Her derlemede kendiliğinden çalışır.
import gzip
import hashlib
import os

Import("env")  # noqa: F821

root = env.subst("$PROJECT_DIR")  # noqa: F821
src = os.path.join(root, os.pardir, "arayuz", "index.html")
out = os.path.join(env.subst("$BUILD_DIR"), "gen")  # noqa: F821
dst = os.path.join(out, "ui_gz.h")

with open(src, "rb") as f:
    raw = f.read()
gz = gzip.compress(raw, 9, mtime=0)
tag = hashlib.sha256(raw).hexdigest()[:16]
text = (
    "// scripts/arayuz.py üretir, elle değiştirme.\n#pragma once\n#include <stdint.h>\n"
    f'static const char kUiTag[] = "\\"{tag}\\"";\n'
    f"static const uint8_t kUiGz[{len(gz)}] = {{\n"
    + "\n".join(",".join(str(b) for b in gz[i : i + 32]) + "," for i in range(0, len(gz), 32))
    + "\n};\n"
)
os.makedirs(out, exist_ok=True)
old = None
if os.path.exists(dst):
    with open(dst, encoding="utf-8") as f:
        old = f.read()
if old != text:
    with open(dst, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
env.Append(CPPPATH=[out])  # noqa: F821
print(f"Arayuz: {len(raw)} bayt, sikistirilmis {len(gz)} bayt")
