"""Run on Voidix with the path to the built Spotify .vx package."""
from pathlib import Path
from subprocess import check_output, run
import os
import sys
import tempfile

package = Path(sys.argv[1]).resolve(strict=True)
# Stage only this package in a temporary root. Check dependencies separately
# against the running generation since the temporary root has no base system.
root = tempfile.TemporaryDirectory()
dest = Path(root.name)
run(["vx", "--root", dest, "install", "--nodeps", package], check=True)
run(["vx", "--root", dest, "verify", "spotify"], check=True)
app = dest / "usr/lib/spotify"
entry = dest / "usr/share/apps/spotify.app"
fields = dict(line.split(" = ") for line in entry.read_text().splitlines())
assert fields["name"] == "Spotify"
assert fields["buttons"] == "160,32"
assert fields["command"] == "/usr/bin/spotify"
assert os.access(dest / fields["command"].lstrip("/"), os.X_OK)
assert (dest / fields["icon"].lstrip("/")).read_bytes().startswith(b"\x89PNG\r\n\x1a\n")
assert not {"trusted", "user", "network", "x11", "titlebar"} & fields.keys()
assert not (app / "apt-keys").exists()
policy = Path("chromium/policies/managed/voidix.json")
assert (dest / "usr/share/voidix/app-etc/spotify" / policy).read_bytes() == (
    Path("/usr/share/voidix/app-etc/chromium") / policy).read_bytes()

# Resolve the packaged ELF dependencies against this generation without installing.
def info(name):
    lines = check_output(["vx", "info", name], text=True).splitlines()
    return [tuple(line.split(maxsplit=1)) for line in lines if len(line.split()) >= 2]

installed = {line.split()[0] for line in check_output(["vx", "list"], text=True).splitlines()}
libraries = {v for name in installed for k, v in info(name) if k == "provides-lib"}
meta = info(package)
assert ("name", "spotify") in meta
assert any(key == "needs-lib" for key, _ in meta)
for key, value in meta:
    if key == "needs":
        assert value in installed, value
    if key == "needs-lib":
        assert value in libraries, value

# Substitute argument printers so no browser or Spotify account is involved.
helper = (app / "bin/xdg-open").read_text()
with tempfile.TemporaryDirectory() as tmp:
    probe = Path(tmp) / "probe"
    probe.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
    probe.chmod(0o700)
    script = helper.replace("/usr/bin/chromium", str(probe)).replace(
        "/usr/lib/spotify/spotify", str(probe))
    cmd = ["sh", "-c", script, "xdg-open"]
    url = "https://accounts.spotify.com/login?test=one&next=two"
    assert check_output(cmd + [url], text=True).splitlines() == ["--incognito", url]
    env = dict(os.environ, HOME=tmp, XDG_DATA_DIRS=str(app / "login") + ":/usr/share",
               XDG_DATA_HOME=tmp, XDG_CONFIG_HOME=tmp, LC_ALL="C")
    assert "spotify-auth.desktop" in check_output(
        ["gio", "mime", "x-scheme-handler/https"], text=True, env=env)
    for args in ([], [url, "--extra"], ["file:///tmp/test"], ["--help"],
                 ["https://accounts.spotify.com.invalid/"], ["spotify:track:test"]):
        assert run(cmd + args).returncode == 1, args
root.cleanup()
print("Spotify launcher, policies, dependencies and link routing passed")
