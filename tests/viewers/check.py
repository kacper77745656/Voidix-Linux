"""Run the viewer render probes on deterministic fixtures. Requires Pillow."""
from pathlib import Path
import subprocess
import sys
import tempfile

from PIL import Image, ImageChops, ImageOps


image_probe = Path(sys.argv[1]).resolve()
pdf_probe = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None

with tempfile.TemporaryDirectory() as work:
    root = Path(work)
    rendered = root / "rendered.png"
    picture = Image.new("RGBA", (31, 17))
    picture.putdata([(x * 8, y * 15, (x + y) * 5, x * 8) for y in range(17) for x in range(31)])
    picture.save(root / "alpha.png")
    picture.save(root / "lossless.webp", lossless=True)
    exif = Image.Exif()
    for orient in range(1, 9):
        exif[274] = orient
        picture.convert("RGB").save(root / f"oriented-{orient}.jpg", exif=exif, progressive=True, quality=96)
    for path in sorted(root.iterdir()):
        source = ImageOps.exif_transpose(Image.open(path)).convert("RGBA")
        white = Image.new("RGBA", source.size, (255, 255, 255, 255))
        white.alpha_composite(source)
        subprocess.run([image_probe, path, rendered], check=True)
        with Image.open(rendered) as result:
            difference = ImageChops.difference(white.convert("RGB"), result.convert("RGB"))
            assert result.size == source.size and difference.getbbox() is None, path
        rendered.unlink()
    damaged = root / "damaged.png"
    damaged.write_bytes((root / "alpha.png").read_bytes()[:-20])
    assert subprocess.run([image_probe, damaged, rendered], capture_output=True).returncode == 1
    assert not rendered.exists()
    print("PNG, WebP, 8 progressive JPEG orientations, and truncated input passed")
    if pdf_probe:
        path = root / "two-page.pdf"
        subprocess.run([pdf_probe, "--fixture", path], check=True)
        for page, dimensions, color in [(0, (120, 80), (255, 0, 0)), (1, (60, 100), (0, 0, 255))]:
            subprocess.run([pdf_probe, path, rendered, str(page)], check=True)
            with Image.open(rendered) as image:
                assert image.size == dimensions
                assert image.getpixel((10, 10)) == color
                assert image.getpixel((30, 30)) == (255, 255, 255)
        print("Two PDF pages passed")
