"""Exercise an interrupted 2 TiB HTTP Range checkpoint on a sparse NTFS fixture."""
from pathlib import Path
import sys,subprocess,tempfile,threading,http.server,hashlib,json
size=2**41
chunk=32*1024**2
class Mock(http.server.BaseHTTPRequestHandler):
 def do_GET(self):
  if self.headers.get('Range')!='bytes=0-0':
   self.send_error(503);return
  self.send_response(206)
  self.send_header('Content-Range',f'bytes 0-0/{size}')
  self.send_header('Content-Length','1')
  self.send_header('ETag','"v1"')
  self.end_headers();self.wfile.write(b'a')
 def log_message(self,*a):pass
server=http.server.ThreadingHTTPServer(('127.0.0.1',0),Mock)
threading.Thread(target=server.serve_forever,daemon=True).start()
with tempfile.TemporaryDirectory() as tmp:
 target=Path(tmp)/'huge.bin'
 url=f'http://127.0.0.1:{server.server_port}/huge.bin'
 part=target.with_suffix('.bin.part')
 part.touch()
 subprocess.run(['fsutil','sparse','setflag',part],check=True)
 if not part.stat().st_file_attributes & 0x200:raise RuntimeError('Not sparse')
 # CRT _chsize_s writes zeros. Extend through NTFS instead.
 import ctypes,msvcrt
 with part.open('r+b') as f:
  handle=ctypes.c_void_p(msvcrt.get_osfhandle(f.fileno()))
  kernel=ctypes.WinDLL('kernel32',use_last_error=True)
  if not kernel.SetFilePointerEx(handle,ctypes.c_longlong(size),None,0) or not kernel.SetEndOfFile(handle):
   raise ctypes.WinError(ctypes.get_last_error())
 assert part.stat().st_size==size and kernel.GetCompressedFileSizeW(str(part),None)==0
 checkpoint=target.with_suffix('.bin.resume')
 text='HTTP2\n'+json.dumps(url)+'\n'+json.dumps('"v1"')+'\n'+json.dumps(str(target),ensure_ascii=False)+f'\n{size} {chunk}\n'+'-\n'*(size//chunk)
 raw=text.encode()
 checkpoint.write_bytes(b'HBT-CHECKPOINT-1\n'+raw+b'\nSHA256 '+hashlib.sha256(raw).hexdigest().encode()+b'\n')
 for _ in range(2):
  before=checkpoint.stat().st_ino
  result=subprocess.run([sys.argv[1],'http',url,target,'1'],capture_output=True,timeout=30)
  print(result.returncode,result.stderr[:200],checkpoint.stat().st_size)
  assert result.returncode and b'503' in result.stderr+result.stdout
  assert checkpoint.stat().st_ino!=before and raw in checkpoint.read_bytes()
  assert not target.exists()
server.shutdown()
