"""Random clicks, keys and drags all over V-Music, in a made-up home: it must never end by itself. Best with a build that stops at the first
mistake (APP=the trap build's vmusic). The same numbers give the same clicks: after "failed: 17 900x640" run it with 17 900x640.
Words on the command line: numbers to try and window sizes. Run with B pointing to a plain build."""
import random
import sys
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from vmusic_player import player

STEPS = 470                         # (hh takes 512 lines)
SIZES = [(1440, 900), (1000, 640), (700, 800), (420, 640)]
ESC, ENTER, CTRL, SHIFT = 1, 28, 29, 42
KEYS = [2, 3, 6, 11, 12, 13, 14, 57, 102, 103, 104, 105, 106, 107, 108, 109, 111]   # ratings, volume, space, arrows, pages, Delete
WITH_CTRL = [24, 30, 33, 49, 105, 106]                                               # O, A, F, N, previous, next


def home():
    songs = [(f"Song {i:02}", "ABC"[i % 3], "XYZ"[i % 3] if i % 5 else "", i % 7) for i in range(24)]
    p = player(songs, ("Evening", "Gym"))
    sound = "1 120 2 0 0 30 3 140 0 45 0 -30 0 "+" ".join(["0"]*30)
    text = "V-Music albums 1\n"
    for name, some in (("Mine", range(0, 12, 2)), ("Short", [3]), ("Nothing", [])):
        text += f"A\t\t{name}\n"+"".join(f"S\t{p.paths[i]}\n"+(f"O\t{sound}\n" if i % 4 == 0 else "") for i in some)
    (p.root/".vmusic-library-v2.albums").write_text(text)
    return p


def clicks(seed, width, height):
    """Mostly where there is something: the sidebar, the tools above the list, its rows, the player, an open panel or menu."""
    r, lines, at = random.Random(seed), [], 400
    x = y = 300

    def place():
        where = r.random()
        if where < .17:
            return r.randint(10, 210), r.randint(50, height-100)          # the sidebar
        if where < .38:
            return r.randint(8, width-8), r.randint(56, 84)               # the tools
        if where < .44:
            return r.randint(90, width-8), r.randint(8, 40)               # the strip, without the window's buttons
        if where < .52:
            return r.randint(8, width-8), r.randint(height-92, height-6)  # the player
        if where < .68:
            return min(width-8, max(90, x+r.randint(-60, 200))), min(height-8, max(50, y+r.randint(-40, 260)))   # a menu just opened
        return r.randint(8, width-8), r.randint(50, height-100)
    while len(lines) < STEPS:
        what = r.random()
        if what < .12:
            # To a page, and then a few things there: an album of one's own, a playlist, or any row of the sidebar.
            lines.append(f"{at} key {ESC}")
            if width < 690:
                lines.append(f"{at+10} click 240 24")
            goal = r.random()
            lines.append(f"{at+20} click 100 {110 if goal < .5 else r.choice([480, 520]) if goal < .7 else r.randrange(70, 400, 40)}")
            left = 230
            if width < 690:
                lines.append(f"{at+30} click 240 24")
                left = 10
            if goal < .5:
                lines.append(f"{at+40} click {left+r.choice([60, 60, 60, 230])} 160")
            at += 50
            for _ in range(r.randint(1, 4)):
                x, y = r.randint(left, width-8), r.choice([70, 70, 70, r.randint(100, height-100)])
                lines.append(f"{at} {r.choice(['click', 'click', 'click', 'rclick'])} {x} {y}")
                at += 30
        elif what < .58:
            x, y = place()
            lines.append(f"{at} click {x} {y}")
            if r.random() < .2:
                lines.append(f"{at+25} click {x} {y}")
        elif what < .70:
            x, y = place()
            lines.append(f"{at} rclick {x} {y}")
        elif what < .78:
            lines.append(f"{at} key {r.choice(KEYS+[ENTER, ENTER, ESC, ESC])}")
        elif what < .83:
            lines.append(f"{at} chord {r.choice([CTRL, CTRL, SHIFT])} {r.choice(WITH_CTRL+[103, 108])}")
        elif what < .87:
            lines.append(f"{at} type {r.choice(['so', 'a', 'mine', '7', 'zz'])}")
        elif what < .93:
            lines.append(f"{at} wheel {r.choice([-3, -1, 1, 3])}")
        else:
            a, b = place(), place()
            lines += [f"{at} move {a[0]} {a[1]}", f"{at+6} down {a[0]} {a[1]}", f"{at+14} move {(a[0]+b[0])//2} {(a[1]+b[1])//2}", f"{at+22} move {b[0]} {b[1]}", f"{at+30} up"]
            x, y = b
        at += r.choice([30, 30, 30, 50, 100])
    return "\n".join(lines)+f"\n{at+300} quit\n", at/1000


def main():
    words = sys.argv[1:]
    sizes = [tuple(map(int, word.split("x"))) for word in words if "x" in word] or SIZES
    seeds = [int(word) for word in words if "x" not in word] or range(1, 5)
    failed, turn = [], threading.Semaphore(5)

    def one(seed, size):
        with turn:
            script, seconds = clicks(seed*1000+size[0], *size)
            try:
                home().run(script, longest=seconds+9, size=size)
            except BaseException as error:
                failed.append(f"{seed} {size[0]}x{size[1]}")
                print(f"failed: {failed[-1]} ({type(error).__name__}: {str(error)[:120]})", flush=True)
    threads = [threading.Thread(target=one, args=(seed, size)) for seed in seeds for size in sizes]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()
    print(f"random input: {len(threads)-len(failed)} of {len(threads)} passed")
    sys.exit(bool(failed))


main()
