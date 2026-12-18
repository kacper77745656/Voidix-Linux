"""Run as root on Voidix. Private desktop with separate app UIDs and a test launch socket."""
import os, shutil, socket, subprocess as sp, sys, tempfile, time
from pathlib import Path

repo = Path(__file__).resolve().parents[2]
build = Path(os.environ.get('B', Path.home()/'vwork/plain'))
base = Path(tempfile.mkdtemp(prefix='voidix-drop.'))
base.chmod(0o711)
print('Logs in', base, flush=True)

def pdf():
    data = b'%PDF-1.4\n'
    offsets = []
    for i, obj in enumerate([b'/Type /Catalog /Pages 2 0 R', b'/Type /Pages /Count 1 /Kids [3 0 R]',
                             b'/Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources <<>>'], 1):
        offsets.append(len(data))
        data += b'%d 0 obj\n<< %s >>\nendobj\n' % (i, obj)
    return (data + b'xref\n0 4\n0000000000 65535 f \n' +
            b''.join(b'%010d 00000 n \n' % off for off in offsets) +
            b'trailer\n<< /Root 1 0 R /Size 4 >>\nstartxref\n%d\n%%%%EOF\n' % len(data))

samples = {'writer': ('txt', b'My note'), 'spreadsheet': ('vxs', b'VXS1\n'),
           'database': ('vxb', b'VXB1\ntable People\nfield text Name\t\nrecord\tbob\n'),
           'image': ('png', None), 'pdf': ('pdf', pdf())}

def run(case):
    app = {'sandbox':'image','editing':'spreadsheet'}.get(case, case if case in samples else 'writer')
    d = base/case
    d.mkdir(mode=0o755)
    home, root = d/'home', d/'root'
    for name in ('home/Documents','target','root/usr/share/apps','root/usr/share/voidix/trusted.d',
                 'root/run/vinit','sock','look','cg/apps'):
        (d/name).mkdir(parents=True)
    os.chown(home, 29001, 20000)
    os.chown(d/'target', 29002, 20000)
    (d/'look/look').write_text('anim off\npalette 4\n')
    (d/'uids').write_text(('unknown' if case=='untrusted' else 'files')+' 29001\n'+app+' 29002\n')
    shutil.copy(repo/f'desktop/apps/{app}.app',root/'usr/share/apps')
    if case != 'sandbox':
        (root/'usr/share/voidix/trusted.d/test').write_text(app+'\n')
    ext, data = samples[app]
    path = home/'Documents'/('sample file.'+ext)
    if data is None:
        sp.run(['python3','-I',repo/'tests/writer/sample.py',path],check=True)
    else:
        path.write_bytes(data)
    original = path.read_bytes()
    (home/'Documents/wrong.pdf' if app!='pdf' else home/'Documents/wrong.txt').write_bytes(b'wrong')
    script = ['450 chord 125 105']
    if case in ('unsaved','editing'):
        script.append('700 type unsaved')
    def drag(t, y, cancel=False):
        script.extend([f'{t} down 455 {y}', f'{t+130} move 475 {y}',f'{t+300} move 90 340'])
        if cancel:
            script.append(f'{t+470} key 1')
        script.append(f'{t+600} up')
    drag(1650,333)
    drag(2500,295,True)
    script.append('3300 info')
    drag(3550,295)
    script.extend(['4900 info','5100 quit'])
    (d/'script').write_text('\n'.join(script)+'\n')
    env = dict(PATH='/usr/bin:/bin',XDG_RUNTIME_DIR=str(d/'sock'),WAYLAND_DISPLAY='wayland-0',
               VCOMP_APPS_UIDS=str(d/'uids'),VCOMP_APPS_CGROUP=str(d/'cg/apps'),VCOMP_APPS_DIR=str(root/'usr/share/apps'),
               HH_LOOK=str(d/'look'),VWIN_LOOK_DIR=str(d/'look'),HH_NO_GRAB='1',
               VFILES_ROOT=str(root),VFILES_HOME=str(home),VFILES_DEBUG='1',HOME=str(d/'target'))
    launch = socket.socket(socket.AF_UNIX)
    launch.bind(str(root/'run/vinit/apps'))
    (root/'run/vinit/apps').chmod(0o666)
    launch.listen()
    occupied = case in ('unsaved','editing','sandbox')
    launch.settimeout(5)
    procs = []
    def start(name,args,uid,tag=""):
        binary = d/name
        if not binary.exists():
            shutil.copy(build/'desktop/vapps'/name,binary)
            binary.chmod(0o755)
        procs.append(sp.Popen([binary,*args],env=dict(env,WAYLAND_DEBUG='client'),cwd=d,
                              user=uid,group=20000,extra_groups=[],stderr=(d/(name+tag+'.log')).open('wb')))
    try:
        hh = sp.Popen([build/'hh',d/'sock','/usr/share/fonts/inter',d/'script','1440','900'],
                      env=env,stderr=(d/'hh.log').open('wb'))
        procs.append(hh)
        time.sleep(.15)
        start('v'+app,[path] if case=='sandbox' else [],29002)
        time.sleep(.9)
        start('vfiles',['--path',home/'Documents'],29001)
        if occupied:
            # Stand in for vinit. Launch the real second app and translate the
            # sandbox Downloads path to its backing file in this private home.
            expected = '/home/app/Downloads/'+path.name if case=='sandbox' else str(path)
            with launch.accept()[0] as conn:
                assert conn.makefile('rb').readline()==f'launch {app} {expected}\n'.encode()
                conn.sendall(b'ok\n')
            second = home/'Downloads'/path.name if case=='sandbox' else path
            assert second.read_bytes()==original
            start('v'+app,[second],29002,'-second')
        hh.wait(timeout=7)
        assert hh.returncode == 0
    finally:
        for p in procs:
            if p.poll() is None: p.terminate()
            p.wait()
    log = (d/'hh.log').read_text()
    before,after = log.split('hh: 2 windows,',1)
    assert (case=='sandbox' or path.name not in before) and 'wrong.' not in log, log[-800:]
    assert path.read_bytes() == original
    dest = (d/('v'+app+'.log')).read_text()
    if case=='untrusted':
        assert '.open(' not in dest and '.highlight(' not in dest
    else:
        assert dest.count('.highlight(1)')==2 and dest.count('.highlight(0)')==2
    if occupied:
        assert '.open(' not in dest and 'hh: 3 windows,' in after, after[-600:]
        assert path.name in after
        if case=='unsaved':
            assert 'Untitled * - Writer' in after
    elif case!='untrusted':
        assert path.name in after and dest.count('.open(')==1, after[-700:]
        if app in ('image','pdf'):
            assert '.ready(1)' not in dest.split('.open(')[1], 'viewer failed to decode'
    try:
        launch.settimeout(.1)
        extra,_ = launch.accept()
        raise AssertionError('unexpected launch '+str(extra.recv(600)))
    except TimeoutError:
        pass
    launch.close()
    print(case,'OK',flush=True)

for case in sys.argv[1:] or [*samples,'unsaved','editing','sandbox','untrusted']:
    run(case)
