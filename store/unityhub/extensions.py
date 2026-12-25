# extensions.py FOLDER ID=FILE.vsix...: puts VSCodium extensions in place (a .vsix is a zip) and writes the list VSCodium keeps of them
import json, os, sys, zipfile
to, home = sys.argv[1], "/home/app/.vscode-oss/extensions/"
listed = []
for a in sys.argv[2:]:
    name, f = a.split("=", 1)
    z = zipfile.ZipFile(f)
    version = json.loads(z.read("extension/package.json"))["version"]
    folder = name + "-" + version
    for i in z.infolist():
        n = i.filename
        if n == "extension.vsixmanifest":
            n = "extension/.vsixmanifest"
        if not n.startswith("extension/") or n.endswith("/") or ".." in n.split("/"):
            continue
        p = os.path.join(to, folder, n[len("extension/"):])
        os.makedirs(os.path.dirname(p), exist_ok=True)
        d = z.read(i)
        with open(p, "wb") as o:
            o.write(d)
        if (i.external_attr >> 16) & 0o111 or d[:4] == b"\x7fELF":
            os.chmod(p, 0o755)
    listed.append({"identifier": {"id": name}, "version": version, "location": {"$mid": 1, "path": home + folder, "scheme": "file"},
                   "relativeLocation": folder, "metadata": {"pinned": True, "source": "vsix"}})
with open(os.path.join(to, "extensions.json"), "w") as o:
    json.dump(listed, o)
