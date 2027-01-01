"""Run against a packaged host in an isolated library and local BT swarm."""
import socket
import subprocess
from pathlib import Path
from fixture_helpers import BIN, RUN, Host, byid, children, env, server, sources

library = RUN / "library"
h = Host(library)
base = f"http://127.0.0.1:{server.server_port}/"
data = b"original" * 8192


def wait(i, state):
    tasks = h.until(lambda ts: byid(ts, i)["fileState"] == state, timeout=25)
    t = byid(tasks, i)
    assert t["status"] == "completed"
    return t


try:
    sources["report.bin"] = data
    i = h.cmd("create", url=base+"report.bin")["id"]
    path = Path(wait(i, "available")["path"])
    assert path.is_relative_to(RUN)
    path.unlink()
    wait(i, "missing")
    h.stop()
    h = Host(library)
    wait(i, "missing")
    h.cmd("repair", id=i)
    wait(i, "available")
    assert path.read_bytes() == data
    path.write_bytes(b"x"*len(data))
    h.cmd("refresh")
    wait(i, "changed")
    h.cmd("repair", id=i, ok=False)
    assert path.read_bytes() == b"x"*len(data)
    path.write_bytes(data)
    h.cmd("verify", id=i)
    wait(i, "available")
    new = RUN/"还原.bin"
    path.rename(new)
    h.cmd("refresh")
    wait(i, "missing")
    new.rename(path)
    assert not h.cmd("batch", action="clearMissing", ids=[i])["accepted"]
    wait(i, "available")
    path.rename(new)
    bad = RUN/"wrong.bin"
    bad.write_bytes(b"0"*len(data))
    h.cmd("locate", id=i, path=str(bad))
    h.until(lambda ts: "保留原路径" in byid(ts, i)["localMessage"])
    h.cmd("locate", id=i, path=str(new))
    h.until(lambda ts: byid(ts, i)["relocated"])
    h.stop()
    h = Host(library)
    assert Path(wait(i, "available")["path"]) == new
    h.cmd("batch", action="remove", ids=[i], deleteFiles=True, ok=False)
    assert new.read_bytes() == data
    print("PASS delete, restart, repair, same-size edits, restore, stale cleanup, relocation", flush=True)
    edge = RUN/"browser.bin"
    edge.write_bytes(data)
    h.cmd("browserUpdate", id=0, state="complete", received=len(data), total=len(data),
          destination=str(RUN/"output"), url=base+"browser.bin", path=str(edge))
    h.cmd("verify", id=2)
    wait(2, "available")
    edge.unlink()
    h.cmd("refresh")
    wait(2, "missing")
    h.stop()
    h = Host(library)
    wait(2, "missing")
    assert h.cmd("batch", action="clearMissing", ids=[1, 2])["accepted"] == 1
    h.until(lambda ts: len(ts) == 1)
    print("PASS browser record and selective cleanup", flush=True)
    seed = RUN/"seed"
    folder = seed/"collection"
    folder.mkdir(parents=True)
    for name in ("a.bin", "b.bin", "c.bin"):
        (folder/name).write_bytes(name.encode()*61001)
    torrent = RUN/"collection.torrent"
    cli = str(BIN/"core_cli.exe")
    subprocess.run([cli, "make-torrent-dir", folder, torrent], check=True, env=env)
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = str(sock.getsockname()[1])
    uri = subprocess.check_output([cli, "magnet-uri", torrent, port], env=env, text=True).strip()
    children.append(subprocess.Popen([cli, "bt-seed", torrent, seed, port, "524288"], env=env,
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
    j = h.cmd("create", url=uri)["id"]
    ts = h.until(lambda ts: byid(ts, j)["status"] == "choosing")
    h.cmd("select", id=j, indexes=[f["index"] for f in byid(ts, j)["files"][:2]])
    files = [Path(f["diskPath"]) for f in wait(j, "available")["files"]]
    assert len(files) == 2 and all(p.is_relative_to(RUN) for p in files)
    for legacy in (False, True):
        h.stop()
        if legacy:
            for name in ("metadata.record", "magnet.owner", "selection.record"):
                (library/"magnet-state"/str(j)/name).unlink()
        files[0].unlink()
        h = Host(library)
        wait(j, "partial")
        h.cmd("repair", id=j)
        wait(j, "available")
        assert all(p.read_bytes() == (folder/p.name).read_bytes() for p in files)
        print("PASS BT selective repair, legacy =", legacy, flush=True)
    moved = RUN/"relocated"
    files[0].parent.rename(moved)
    h.cmd("refresh")
    wait(j, "missing")
    h.cmd("locate", id=j, path=str(moved))
    h.until(lambda ts: byid(ts, j)["relocated"])
    h.stop()
    h = Host(library)
    located = wait(j, "available")
    assert all(Path(f["diskPath"]).parent == moved for f in located["files"])
    print("PASS BT directory relocation and restart", flush=True)
finally:
    if h.p.poll() is None:
        h.stop()
    for child in children:
        if child.poll() is None:
            child.terminate()
            child.wait(10)
    server.shutdown()
