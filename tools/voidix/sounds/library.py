"""Build a local V-Media multisample library from the pinned factory banks."""
import collections, concurrent.futures, hashlib, os, struct, subprocess, sys, tempfile
from pathlib import Path

root=Path.cwd()
output=Path(sys.argv[1]).resolve()
output.mkdir(exist_ok=True, parents=True)
sf=root/'GeneralUser-GS.sf2'
surge=root/'surge/share/surge-xt'
engine=root/'surge/lib/clap/Surge XT.clap'
jobs=[]
def add(category,name,renderer,source,bank=0,program=0,style=0):
    ident=hashlib.sha256(f'{category}/{name}/{bank}/{program}'.encode()).hexdigest()[:7]
    jobs.append((ident,category,name,renderer,source,bank,program,style))

data=sf.read_bytes()
i=data.rindex(b'phdr')
size=struct.unpack_from('<I',data,i+4)[0]
for name,pr,b in struct.iter_unpack('<20sHH14x',data[i+8:i+8+size-38]):
    title=name.rstrip(b'\0').decode()
    if b==120: continue  # aliases for the percussion bank
    cat=('Drums' if b==128 else 'Keys' if pr<24 else 'Guitars' if pr<32
         else 'Bass' if pr<40 else 'Leads' if 80<=pr<88 else 'Pads' if 88<=pr<96 else 'GM')
    add(cat,title,'fluid',sf,b,pr)
    if b==0 and pr in (0,1,2,4,5,8,11,16,24,26):
        for style,tag in enumerate(('Tape','Dusty'),1):
            add('Lofi',tag+' '+title,'fluid',sf,b,pr,style)
    if b==128 and pr in (0,25):
        add('Drums','Lofi Studio' if pr==0 else 'Trap 808','fluid',sf,b,pr,2 if pr==0 else 3)
for group,cat in [('Pads','Pads'),('Leads','Leads'),('Basses','Bass'),('Plucks','Synths'),('Sequences','Synths'),('Polysynths','Synths')]:
    for path in sorted((surge/'patches_factory'/group).glob('*.fxp'))[:22]:
        add(cat,group+' / '+path.stem,engine,path)
for wave in ('sine','saw','square','triangle'):
    file=root/(wave+'.sfz')
    file.write_text('<region> sample=*'+wave+' pitch_keycenter=60 ampeg_attack=0.01 ampeg_release=0.08\n')
    add('Synths','SFZ '+wave,'sfizz',file)
assert len({j[0] for j in jobs})==len(jobs)

def render(job):
    ident,cat,name,renderer,path,b,p,style=job
    target=output/(ident+'.pcm')
    with tempfile.TemporaryDirectory(dir=output) as home:
        tmp=Path(home)/'voice'
        cmd=[str(root/'render'),str(renderer),str(path),str(b),str(p),str(tmp),str(style)]
        env=dict(os.environ,HOME=home,SURGE_DATA_HOME=str(surge))
        run=subprocess.run(cmd,env=env,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=45)
        if run.returncode or tmp.stat().st_size!=(6 if cat=='Drums' else 16)*96000*2:
            print('Skipped',name,run.returncode,flush=True)
            return
        tmp.replace(target)
        return f'{int(ident,16)}\t{cat}\t{name}\n'

with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
    rows=[r for r in pool.map(render,jobs) if r]
print(collections.Counter(r.split('\t')[1] for r in rows))
assert len(rows)>380
tmp=output/'index.tmp'
tmp.write_text(''.join(rows))
tmp.replace(output/'index')
