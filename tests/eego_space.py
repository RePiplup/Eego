from pathlib import Path
import time,threading,json,subprocess,http.server,hashlib,shutil
import sys,tempfile
exe=Path(sys.argv[1]).resolve()
temp=tempfile.TemporaryDirectory()
run=Path(temp.name)/'disk'
run.mkdir()
lib=run/'userdata'
data=b'abcdef01'*262144
class Handler(http.server.BaseHTTPRequestHandler):
 def log_message(self,*args):pass
 def do_GET(self):
  assert self.headers['User-Agent'].startswith('Eego/')
  self.send_response(200)
  if self.path!='/stream.bin':
   self.send_header('Content-Length',str(length if self.path=='/oversize.bin' else len(data)))
  self.end_headers()
  if self.path=='/oversize.bin' and length!=len(data):return
  try:self.wfile.write(data)
  except OSError:pass
def start():
 return subprocess.Popen([exe,'--data-dir',lib],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,text=True,encoding='utf8')
def send(op,**args):
 p.stdin.write(json.dumps(dict(op=op,requestId='probe',**args))+'\n');p.stdin.flush()
 a=json.loads(p.stdout.readline());assert a['ok'],a
 return a
def wait(i,status):
 for n in range(250):
  t=next(x for x in send('list')['tasks'] if x['id']==i)
  if t['status']==status:return t
  time.sleep(.1)
 raise Exception(t)
server=http.server.ThreadingHTTPServer(('127.0.0.1',0),Handler)
threading.Thread(target=server.serve_forever,daemon=True).start()
base=f'http://127.0.0.1:{server.server_port}/'
total,_,before=shutil.disk_usage(run)
length=max(2**41,total+2**30)
assert length>total
print(run,total,before,length,flush=True)
p=start()
try:

 i=send('create',url=base+'oversize.bin')['id']
 for step in ('initial','retry','restart+retry'):
  if step=='restart+retry':
   send('shutdown');p.wait(20);p=start()
  if step!='initial':print(send('retry',id=i))
  t=wait(i,'failed')
  print(step,t['error'],t['capabilities'],[(x.name,x.stat().st_size) for x in (run/'Downloads').glob('*')],flush=True)
  assert t['error']['code']=='DISK_FULL' and '空间不足' in t['error']['message'],t
  assert not list((run/'Downloads').glob('oversize*'))
  (run/(step+'.json')).write_text(json.dumps(t,ensure_ascii=False,indent=2),encoding='utf8')
 length=len(data)
 # Recreate the old preallocation failure: an empty file and a valid
 # checkpoint with no committed chunks. Preserve the old file on migration.
 target=Path(t['path'])
 quote=lambda value:json.dumps(str(value),ensure_ascii=False)
 payload=('HTTP2\n'+quote(base+'oversize.bin')+'\n""\n'+quote(target)+'\n'+str(length)+' 262144\n'+'-\n'*(length//262144)).encode()
 Path(str(target)+'.resume').write_bytes(b'HBT-CHECKPOINT-1\n'+payload+b'\nSHA256 '+hashlib.sha256(payload).hexdigest().encode()+b'\n')
 Path(str(target)+'.part').touch()
 send('retry',id=i)
 assert Path(wait(i,'completed')['path']).read_bytes()==data
 assert len(list(target.parent.glob('oversize.bin.part.empty-*')))==1
 j=send('create',url=base+'normal.bin')['id']
 assert Path(wait(j,'completed')['path']).read_bytes()==data
 print('normal download success',shutil.disk_usage(run).free)
 if len(sys.argv)>2:
  volume=Path(sys.argv[2])
  assert shutil.disk_usage(volume).total<=128*1024**2
  for name in ['known.bin','stream.bin']:
   filler=volume/'reserve.dat'
   with filler.open('xb') as f:f.truncate(shutil.disk_usage(volume).free-6*1024**2)
   data=b'01234567'*(2**20)
   task=send('create',url=base+name,destination=str(volume))['id']
   failed=wait(task,'failed')
   print('low space',name,failed['bytes'],failed['error'])
   assert failed['error']['code']=='DISK_FULL'
   if name=='stream.bin':assert failed['bytes']>0
   filler.unlink()
   send('retry',id=task)
   assert Path(wait(task,'completed')['path']).read_bytes()==data
   print('after releasing space',name,'verified')
finally:
 if p.poll() is None:send('shutdown');p.wait(15)
 server.shutdown()
