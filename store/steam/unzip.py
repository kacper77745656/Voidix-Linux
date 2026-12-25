# unzip.py FOLDER ZIP...: Valve's archives, whose names have \ between the folders
import os, sys, zipfile
to = sys.argv[1]
for a in sys.argv[2:]:
    z = zipfile.ZipFile(a)
    for i in z.infolist():
        n = i.filename.replace("\\", "/")
        if n.startswith("/") or ".." in n.split("/"):
            sys.exit("a file with the name " + n)
        p = os.path.join(to, n)
        if n.endswith("/"):
            os.makedirs(p, exist_ok=True)
            continue
        os.makedirs(os.path.dirname(p), exist_ok=True)
        d = z.read(i)
        if (i.external_attr >> 16) & 0o170000 == 0o120000:
            os.symlink(d.decode(), p)
            continue
        with open(p, "wb") as f:
            f.write(d)
        if d[:4] == b"\x7fELF" or d[:2] == b"#!":
            os.chmod(p, 0o755)
