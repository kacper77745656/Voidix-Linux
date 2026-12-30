"""Files opens a recording from another folder in V-Media: no copy of it may stay in Downloads, saved or not.
The real Files, V-Media and compositor on a private desktop, with a stand-in for vinit's launch socket. About 25 seconds.
As root. Usage: python3 -I tests/vcomp-headless/file-once.py [CASE...]      (B = the build folder; after bd.sh plain and build.sh)"""
import array, math, os, shutil, socket, struct, subprocess as sp, sys, tempfile, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
from vmedia_song import vmedia_song

repo = Path(__file__).resolve().parents[2]
build = Path(os.environ.get('B', Path.home()/'vwork/plain'))
base = Path(tempfile.mkdtemp(prefix='voidix-once.'))
tone = [int(9000*math.sin(i*.05)) for i in range(48000)]

def wav(bits):
    pcm = array.array('h', tone).tobytes() if bits == 16 else bytes(128+t//256 for t in tone)
    fmt = struct.pack('<HHIIHH', 1, 1, 48000, 48000*bits//8, bits//8, bits)
    return b'RIFF'+struct.pack('<I', 36+len(pcm))+b'WAVEfmt '+struct.pack('<I', 16)+fmt+b'data'+struct.pack('<I', len(pcm))+pcm

def desktop(case, app, name, data, folder='Gallery', save=False, before=()):
    """Opens home/FOLDER/NAME from Files with Enter; returns the path it was launched with and what is in Downloads then."""
    d = base/case
    home, root = d/'home', d/'root'
    for sub in ('home/Gallery', 'home/Downloads', 'root/usr/share/apps', 'root/run/vinit', 'sock', 'look'):
        (d/sub).mkdir(parents=True)
    (d/'look/look').write_text('anim off\npalette 4\n')
    (d/'alsa').write_text('pcm.!default { type null }\n')
    shutil.copy(repo/f'desktop/apps/{app}.app', root/'usr/share/apps')
    song = home/folder/name
    song.write_bytes(data)
    for other in before:
        (home/'Downloads'/other).write_bytes(b'x')
    script = ['900 click 455 255', '1000 key 28', *(['3000 chord 29 31', '3250 key 28'] if save else []), '4200 info', '4300 quit']
    (d/'script').write_text('\n'.join(script)+'\n')
    env = dict(PATH='/usr/bin:/bin', XDG_RUNTIME_DIR=str(d/'sock'), WAYLAND_DISPLAY='wayland-0', HOME=str(home), HH_LOOK=str(d/'look'),
               VWIN_LOOK_DIR=str(d/'look'), HH_NO_GRAB='1', VFILES_ROOT=str(root), VFILES_HOME=str(home), VFILES_DEBUG='1',
               ALSA_CONFIG_PATH=str(d/'alsa'), VAUDIO_SOCKET=str(d/'no-sound'))
    launch = socket.socket(socket.AF_UNIX)
    launch.bind(str(root/'run/vinit/apps'))
    launch.listen()
    launch.settimeout(4)
    procs = []
    def start(*args):
        procs.append(sp.Popen(args, env=env, cwd=d, stdout=sp.DEVNULL, stderr=(d/f'{len(procs)}.log').open('wb')))
        return procs[-1]
    try:
        hh = start(build/'hh', d/'sock', '/usr/share/fonts/inter', d/'script', '1440', '900')
        time.sleep(.15)
        start(build/'desktop/vapps/vfiles', '--path', home/folder)
        with launch.accept()[0] as conn:
            line = conn.makefile('rb').readline().decode().rstrip('\n')
            conn.sendall(b'ok\n')
        word, who, path = line.split(' ', 2)
        assert (word, who) == ('launch', app), line
        inside = Path(path.replace('/home/app/', str(home)+'/'))      # what the sandbox shows as /home/app
        assert inside.read_bytes() == data, 'the app gets something else'
        if app == 'vmedia':
            start(build/'desktop/vapps/vmedia', inside)
        hh.wait(timeout=9)
        log = (d/'0.log').read_text()
        assert app != 'vmedia' or 'V-Media' in log, log[-500:]
    finally:
        for p in procs:
            if p.poll() is None: p.terminate()
            p.wait()
        launch.close()
    assert song.read_bytes() == data, 'the file itself changed'
    return path, sorted(p.name for p in (home/'Downloads').iterdir()), home/'Downloads'

HANDED = '/home/app/Downloads/.opened-'
def unsaved():
    path, left, _ = desktop('unsaved', 'vmedia', 'My song.wav', wav(16))
    assert path == HANDED+'My song.wav' and left == [], (path, left)
def saved():
    _, left, folder = desktop('saved', 'vmedia', 'My song.wav', wav(16), save=True)
    assert left == ['Song.vmedia'], left
    project = (folder/'Song.vmedia').read_bytes()
    assert array.array('h', tone).tobytes() in project, 'the project does not have the recording in it'
    assert b'My song.wav' in project and b'.opened' not in project, 'its title'
def decoded():
    path, left, _ = desktop('decoded', 'vmedia', 'Old.wav', wav(8))                       # 8 bits: through the decoder
    assert path.startswith(HANDED) and left == [], (path, left)
def broken():
    _, left, _ = desktop('broken', 'vmedia', 'Broken.wav', b'RIFF nothing')
    assert left == [], left
def own():
    path, left, _ = desktop('own', 'vmedia', 'Mine.wav', wav(16), folder='Downloads')
    assert path == '/home/app/Downloads/Mine.wav' and left == ['Mine.wav'], (path, left)
def others():
    """Another window's copy of the same name, which it is about to read, is left alone."""
    path, left, _ = desktop('others', 'vmedia', 'My song.wav', wav(16), before=['.opened-My song.wav', 'My song.wav'])
    assert path == HANDED+'My song (2).wav' and left == ['.opened-My song.wav', 'My song.wav'], (path, left)
def keeps():
    """An app that does not say `keeps-file = no` gets a copy that stays, as before."""
    path, left, _ = desktop('keeps', 'pdf', 'Paper.pdf', b'%PDF-1.4\n')
    assert path == '/home/app/Downloads/Paper.pdf' and left == ['Paper.pdf'], (path, left)

def dropped():
    """Dragged onto an open V-Media, which saves it as a song."""
    home, song = drag('dropped', 'vmedia', 'My song.wav', wav(16),
                      '3500 chord 29 31\n3750 key 28\n4700 info\n4800 quit\n', ['Song.vmedia'])
    assert array.array('h', tone).tobytes() in (home/'Downloads/Song.vmedia').read_bytes()
    assert song.read_bytes() == wav(16)

def listed():
    """A song of V-Media, dragged onto an open V-Music, gets into its library and is read there."""
    heard('listed', 'Gallery', 0o644)

def locked():
    """The same with a song in Downloads that only the app that saved it may read, as V-Media's songs were until 0.135."""
    heard('locked', 'Downloads', 0o600)

def heard(case, folder, mode):
    vmedia_song(base/'song', 5000, 2)
    data = (base/'song').read_bytes()
    home, song = drag(case, 'vmusic', 'My song.vmedia', data, '3500 info\n3600 quit\n', ['My song.vmedia'], folder, mode)
    assert song.read_bytes() == data
    text = (base/case/'app/.vmusic-library-v2').read_text()
    assert '/Downloads/My song.vmedia\n' in text and '\t2000000\t' in text, text

def drag(case, app, name, data, after, wanted, folder='Gallery', mode=0o644):
    """The app runs as its own user and sees Downloads as /home/app/Downloads, as in its sandbox. `after`: the keys that follow."""
    d = base/case
    home, root = d/'home', d/'root'
    for sub in ('home/Gallery', 'home/Downloads', 'root/usr/share/apps', 'root/usr/share/voidix/trusted.d', 'root/run/vinit', 'sock', 'look', 'cg/apps', 'app'):
        (d/sub).mkdir(parents=True)
    base.chmod(0o711)
    (d/'look/look').write_text('anim off\npalette 4\n')
    (d/'alsa').write_text('pcm.!default { type null }\n')
    (d/'uids').write_text(f'files 29001\n{app} 29002\n')
    shutil.copy(repo/f'desktop/apps/{app}.app', root/'usr/share/apps')
    song = home/folder/name
    song.write_bytes(data)
    song.chmod(mode)
    for p in (home, *home.rglob('*')): os.chown(p, 29001, 20000)
    (home/'Downloads').chmod(0o2775)
    os.chown(d/'app', 29002, 20000)
    for program in ('vfiles', app): shutil.copy(build/'desktop/vapps'/program, d/program)
    (d/'script').write_text('450 chord 125 105\n1650 down 455 295\n1780 move 475 295\n1950 move 90 340\n2250 up\n'+after)
    env = dict(PATH='/usr/bin:/bin', XDG_RUNTIME_DIR=str(d/'sock'), WAYLAND_DISPLAY='wayland-0', HH_LOOK=str(d/'look'), VWIN_LOOK_DIR=str(d/'look'),
               HH_NO_GRAB='1', VCOMP_APPS_UIDS=str(d/'uids'), VCOMP_APPS_CGROUP=str(d/'cg/apps'), VCOMP_APPS_DIR=str(root/'usr/share/apps'),
               VFILES_ROOT=str(root), VFILES_HOME=str(home), VFILES_DEBUG='1', ALSA_CONFIG_PATH=str(d/'alsa'), VAUDIO_SOCKET=str(d/'no-sound'))
    box = """import os, subprocess, sys
d = sys.argv[1]
subprocess.run(['sh', '-c', 'mount -t tmpfs none /home && mkdir -p /home/app && mount --bind "$1/app" /home/app && '
                'mkdir -p /home/app/Downloads && mount --bind "$1/home/Downloads" /home/app/Downloads', 'sh', d], check=True)
os.setgroups([]); os.setgid(20000); os.setuid(29002); os.umask(0o007)
os.execve(d+'/'+sys.argv[2], sys.argv[2:], dict(os.environ, HOME='/home/app'))"""
    procs = []
    def start(name, args, **kw):
        procs.append(sp.Popen(args, env=env, cwd=d, stderr=(d/(name+'.log')).open('wb'), **kw))
    try:
        start('hh', [build/'hh', d/'sock', '/usr/share/fonts/inter', d/'script', '1440', '900'])
        time.sleep(.15)
        for p in ('sock', 'sock/wayland-0'): (d/p).chmod(0o777)
        start(app, ['unshare', '-m', 'python3', '-I', '-c', box, str(d), app])
        time.sleep(.9)
        start('vfiles', [d/'vfiles', '--path', home/folder], user=29001, group=20000, extra_groups=[])
        procs[0].wait(timeout=8)
    finally:
        for p in procs:
            if p.poll() is None: p.terminate()
            p.wait()
    left = sorted(p.name for p in (home/'Downloads').iterdir())
    assert left == wanted, (left, (d/'vfiles.log').read_text()[-300:], (d/'hh.log').read_text()[-300:])
    return home, song

cases = dict(unsaved=unsaved, saved=saved, decoded=decoded, broken=broken, own=own, others=others, keeps=keeps, dropped=dropped, listed=listed, locked=locked)
bad = 0
for case in sys.argv[1:] or cases:
    try:
        cases[case]()
        print('ok  ', case, flush=True)
    except Exception as e:
        bad += 1
        print('FAIL', case, repr(e)[:600], 'logs in', base/case, flush=True)
if not bad: shutil.rmtree(base)
print(f'{len(sys.argv[1:] or cases)-bad} passed, {bad} failed')
sys.exit(bad > 0)
