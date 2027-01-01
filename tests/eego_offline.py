"""Call twice around the CI-only dismount of the disposable test VHD."""
import json
from pathlib import Path
import subprocess
import sys
import time

exe, library = sys.argv[1:3]
online = len(sys.argv) == 4
host = subprocess.Popen([exe, "--data-dir", library], text=True, encoding="utf8",
                        stdin=subprocess.PIPE, stdout=subprocess.PIPE)


def command(op, **kwargs):
    host.stdin.write(json.dumps(dict(op=op, requestId="offline", **kwargs))+"\n")
    host.stdin.flush()
    result = json.loads(host.stdout.readline())
    assert result["ok"], result
    return result


try:
    if online:
        folder = Path(sys.argv[3])
        assert folder.is_absolute() and folder.name == "scratch"
        for i in (1, 2):
            file = folder / f"sample{i}.bin"
            with file.open("xb") as f:
                f.write(b"data")
            command("browserUpdate", id=0, path=str(file), url="https://example.invalid/"+file.name,
                    state="complete", destination=str(folder), total=4, received=4)
            command("verify", id=i)
    expected = "available" if online else "offline"
    for _ in range(80):
        tasks = command("list")["tasks"]
        if len(tasks) == 2 and all(t["status"] == "completed" and t["fileState"] == expected for t in tasks):
            break
        time.sleep(.15)
    else:
        raise AssertionError(tasks)
    assert command("batch", action="clearMissing", ids=[1, 2])["accepted"] == 0
    assert len(command("list")["tasks"]) == 2
    print("PASS", expected, "both records preserved")
finally:
    if host.poll() is None:
        command("shutdown")
        host.wait(15)
