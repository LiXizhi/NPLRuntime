"""Test fixture for a fresh disposable profile only. Check its contents as UID 1000 across cold boots."""
from pathlib import Path
import os,sys,hashlib,json,shutil
os.setgroups([]);os.setgid(1000);os.setuid(1000)
root=Path('/home/player/.local/share/paracraft-530')
record=Path('/home/player/.preservation.json')
world=root/'worlds'/'DesignHouse'/'MyLocalProject530'
target=root/'config'/'config.txt'
sources=sorted(d for d in (root/'worlds').iterdir() if d.is_dir() and d!=world and 'CodeBlockTest' in d.name)
if not sources: sources=[root/'_emptyworld']
def check(report):
 for name,digest in report.items():
  f=root/name
  assert not f.is_symlink() and f.stat().st_uid==1000 and hashlib.sha256(f.read_bytes()).hexdigest()==digest, name
 print('PRESERVED',len(report),'files',hashlib.sha256(json.dumps(report,sort_keys=True).encode()).hexdigest(),flush=True)
if sys.argv[1]=='seed' and not record.exists():
 assert sources and target.is_file(),[str(q) for q in sources]
 assert not world.exists()
 shutil.copytree(sources[0],world)
 (world/'author-notes.txt').write_text('保留我的作品与配置\n',encoding='utf-8')
 # Use an actual modified config template in addition to a user-only file.
 cfg=target.read_bytes()
 assert b'ScreenWidth = 1280' in cfg
 target.write_bytes(cfg.replace(b'ScreenWidth = 1280', b'ScreenWidth = 1280  '))
 files=[target]
 for name in ('config/person.cfg','Mod/TestUserMod/main.lua','database/profile.bin','temp/cache/0/user-test'):
  f=root/name; f.parent.mkdir(parents=True,exist_ok=True)
  with f.open('xb') as w:w.write(b'-- Paracraft local data\n')
  files.append(f)
 files.extend(f for f in world.rglob('*') if f.is_file())
 assert len(files)>6
 record.write_text(json.dumps({str(f.relative_to(root)):hashlib.sha256(f.read_bytes()).hexdigest() for f in files},sort_keys=True))
 print('SEEDED_REAL_WORLD',sources[0].name,len(files))
check(json.loads(record.read_text()))
