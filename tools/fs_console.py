#!/usr/bin/env python3
import argparse
import atexit
from collections import deque
import json
import os
from pathlib import Path
import re
import secrets
import signal
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit
import webbrowser


def stop_process(process):
    if process is None:
        return
    groups = {process.pid}
    if process.poll() is None:
        try:
            listing = subprocess.run(
                ["ps", "-eo", "pid=,ppid=,pgid="],
                capture_output=True, text=True, timeout=2, check=True
            )
            rows = [
                tuple(map(int, line.split()))
                for line in listing.stdout.splitlines()
            ]
            owned = {process.pid}
            changed = True
            while changed:
                changed = False
                for pid, parent, group in rows:
                    if parent in owned and pid not in owned:
                        owned.add(pid)
                        if group != os.getpgrp():
                            groups.add(group)
                        changed = True
        except (OSError, ValueError, subprocess.SubprocessError):
            pass
    for sig in (signal.SIGTERM, signal.SIGKILL):
        for group in groups:
            try:
                os.killpg(group, sig)
            except ProcessLookupError:
                pass
        if sig == signal.SIGTERM:
            time.sleep(0.15)


class Lab:
    def __init__(self, root):
        self.root = root.resolve()
        self.bin = self.root / "bin"
        runner = self.bin / "fs_runner"
        if not runner.is_file() or not os.access(runner, os.X_OK):
            raise RuntimeError("Build bin/fs_runner before starting this app.")
        response = subprocess.run(
            [str(runner), "--list"], cwd=self.root,
            capture_output=True, text=True, timeout=5
        )
        if response.returncode:
            raise RuntimeError(
                response.stderr or "Cannot read the C test catalog."
            )
        self.catalog = json.loads(response.stdout)["cases"]
        self.ids = {item["id"] for item in self.catalog}
        self.lock = threading.RLock()
        self.events = deque(maxlen=4000)
        self.serial = 0
        self.run_number = 0
        self.process = None
        self.command_process = None
        self.mount_process = None
        self.play_thread = None
        self.command_cancelled = False
        self.run = None
        self.play = {
            "status": "unmounted", "path": "", "image": "",
            "busy": False, "command_running": False, "error": ""
        }
        stamp = time.strftime("%Y%m%d-%H%M%S")
        self.workspace = (
            self.root / "work"
            / f"console-{stamp}-{os.getpid()}-{secrets.token_hex(3)}"
        )
        self.workspace.mkdir(parents=True, exist_ok=False)
        self.play_number = 0
        self.closed = False

    def emit(self, kind, data):
        with self.lock:
            self.serial += 1
            self.events.append({
                "seq": self.serial, "kind": kind, "data": data
            })

    def snapshot(self, after):
        with self.lock:
            result = {
                "cursor": self.serial,
                "catalog": self.catalog,
                "run": self.run,
                "play": self.play,
                "workspace": str(self.workspace),
                "events": [
                    e for e in self.events if e["seq"] > after
                ]
            }
            return json.loads(json.dumps(result))

    def start(self, config):
        selected = str(config.get("case", "all"))
        seed = str(config.get("seed", "20261128"))
        rounds = str(config.get("rounds", "200"))
        if selected != "all" and selected not in self.ids:
            raise ValueError("Unknown test case.")
        if not re.fullmatch(r"[0-9]+", seed) or not 0 < int(seed) < 2**64:
            raise ValueError(
                "Seed must be between 1 and 18446744073709551615."
            )
        if (
            not re.fullmatch(r"[0-9]+", rounds)
            or not 1 <= int(rounds) <= 10000
        ):
            raise ValueError(
                "Model operations must be between 1 and 10000."
            )
        with self.lock:
            if self.closed:
                raise ValueError("The application is closing.")
            if self.run and self.run["running"]:
                raise ValueError("A test run is already active.")
            if not (self.bin / "fs_maint").is_file():
                raise ValueError(
                    "Build bin/fs_maint before running the suite."
                )
            self.run_number += 1
            name = f"run-{self.run_number:03d}"
            directory = self.workspace / name
            directory.mkdir()
            self.run = {
                "id": name, "running": True, "status": "RUNNING",
                "current": None, "started": time.time(),
                "finished": None,
                "config": {
                    "case": selected, "seed": seed,
                    "rounds": int(rounds)
                },
                "reports": {}, "summary": None, "meta": {},
                "comparisons": [], "directory": str(directory),
                "stopped": False
            }
            args = [
                str(self.bin / "fs_runner"),
                "--seed", seed, "--rounds", rounds,
                "--jsonl", "-",
                "--maint", str(self.bin / "fs_maint")
            ]
            if selected != "all":
                args += ["--only", selected]
            threading.Thread(
                target=self.run_worker,
                args=(name, args, directory), daemon=True
            ).start()
        self.emit(
            "notice", f"Started {name}: {selected}, seed {seed}."
        )

    def run_worker(self, name, args, directory):
        try:
            process = subprocess.Popen(
                args, cwd=self.root, stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                text=True, bufsize=1, start_new_session=True
            )
            with self.lock:
                self.process = process
                cancelled = self.run["stopped"]
            if cancelled:
                stop_process(process)

            def stderr_worker():
                with (directory / "console.log").open("w") as log:
                    for line in process.stderr:
                        log.write(line)
                        log.flush()
                        self.emit("log", line.rstrip()[:4000])

            errors = threading.Thread(
                target=stderr_worker, daemon=True
            )
            errors.start()
            with (directory / "events.jsonl").open("w") as output:
                for line in process.stdout:
                    try:
                        event = json.loads(line)
                    except json.JSONDecodeError:
                        self.emit("log", line.rstrip()[:4000])
                        continue
                    output.write(json.dumps(event) + "\n")
                    output.flush()
                    with self.lock:
                        run = self.run
                        kind = event.get("event")
                        if kind == "run_start":
                            run["meta"] = event
                        elif kind == "case_start":
                            run["current"] = event["case"]
                        elif kind == "case_end":
                            run["reports"][event["case"]] = event
                            run["current"] = None
                        elif kind == "comparison":
                            run["comparisons"].append(event)
                        elif kind == "run_end":
                            run["summary"] = event
                    self.emit("runner", event)
            code = process.wait()
            errors.join(timeout=2)
            with self.lock:
                run = self.run
                run["returncode"] = code
                run["status"] = (
                    "STOPPED" if run["stopped"]
                    else run["summary"]["status"]
                    if run["summary"] else "ERROR"
                )
                if code != 0 and run["status"] == "PASS":
                    run["status"] = "ERROR"
        except Exception as exc:
            self.emit("error", str(exc))
            with self.lock:
                self.run["status"] = "ERROR"
        finally:
            with self.lock:
                self.run["running"] = False
                self.run["current"] = None
                self.run["finished"] = time.time()
                self.process = None
            self.emit(
                "notice", f"{name} finished: {self.run['status']}."
            )

    def stop(self):
        with self.lock:
            if not self.run or not self.run["running"]:
                return
            self.run["stopped"] = True
            process = self.process
        stop_process(process)
        self.emit("notice", "Stop requested.")

    def inspect(self, case):
        with self.lock:
            report = (self.run or {}).get("reports", {}).get(case)
            if not report or not report.get("image"):
                raise ValueError(
                    "This case has no inspectable image yet."
                )
            image = (self.root / report["image"]).resolve()
        if not image.is_relative_to(
            (self.root / "work").resolve()
        ):
            raise ValueError(
                "Image is outside the test workspace."
            )
        tool = self.bin / "index_dump"
        if not tool.is_file():
            raise ValueError(
                "Build bin/index_dump to inspect the persisted tree."
            )
        result = subprocess.run(
            [str(tool), str(image)], cwd=self.root,
            capture_output=True, text=True, timeout=8
        )
        if result.returncode:
            raise ValueError(
                result.stderr.strip() or "Index inspection failed."
            )
        nodes = []
        current = None
        for line in result.stdout.splitlines():
            match = re.fullmatch(
                r"(Internal|Leaf) level=(\d+) slot=(\d+) id=(\d+)",
                line
            )
            if match:
                current = {
                    "kind": match[1], "level": int(match[2]),
                    "slot": int(match[3]), "id": int(match[4]),
                    "entries": []
                }
                nodes.append(current)
            else:
                match = re.fullmatch(
                    r"\s+file=(\d+) page=(\d+) -> slot=(\d+) id=(\d+)",
                    line
                )
                if match and current is not None:
                    current["entries"].append(dict(zip(
                        ("file", "page", "slot", "id"),
                        map(int, match.groups())
                    )))
        traces = list(
            image.parent.glob(f"*-{case}.trace")
        )
        trace = (
            traces[0].read_text(errors="replace")[-200000:]
            if traces else "No trace available."
        )
        return {
            "nodes": nodes, "text": result.stdout,
            "trace": trace, "image": str(image)
        }

    def playground(self, mount):
        with self.lock:
            if self.closed:
                raise ValueError("The application is closing.")
            if self.play["busy"]:
                raise ValueError(
                    "Playground is already changing state."
                )
            if mount and self.play["status"] == "mounted":
                return
            self.play["busy"] = True
            self.play["status"] = (
                "mounting" if mount else "unmounting"
            )
            self.play["error"] = ""
            self.play_thread = threading.Thread(
                target=self.play_worker, args=(mount,), daemon=True
            )
            self.play_thread.start()

    def play_worker(self, mount):
        try:
            if mount:
                if not Path("/dev/fuse").exists():
                    raise RuntimeError(
                        "/dev/fuse is unavailable. Run this app in "
                        "your FUSE-enabled Ubuntu/WSL environment."
                    )
                for name in ("mkfs_demo", "ubifs_mount"):
                    if not os.access(self.bin / name, os.X_OK):
                        raise RuntimeError(
                            f"Build bin/{name} before mounting "
                            "the playground."
                        )
                self.play_number += 1
                directory = (
                    self.workspace
                    / f"playground-{self.play_number:03d}"
                )
                mountpoint = directory / "mnt"
                mountpoint.mkdir(parents=True)
                image = directory / "flash.img"
                result = subprocess.run(
                    [str(self.bin / "mkfs_demo"), str(image)],
                    cwd=self.root, capture_output=True,
                    text=True, timeout=15
                )
                if result.returncode:
                    raise RuntimeError(
                        result.stderr or result.stdout
                    )
                with self.lock:
                    if self.closed:
                        raise RuntimeError(
                            "Application is closing."
                        )
                    process = subprocess.Popen(
                        [
                            str(self.bin / "ubifs_mount"),
                            str(image), str(mountpoint)
                        ],
                        cwd=self.root,
                        stdin=subprocess.DEVNULL,
                        stdout=subprocess.PIPE,
                        stderr=subprocess.STDOUT,
                        text=True, start_new_session=True
                    )
                    self.mount_process = process
                    self.play.update(
                        path=str(mountpoint), image=str(image)
                    )

                def read_mount():
                    for line in process.stdout:
                        self.emit(
                            "playlog", line.rstrip()[:4000]
                        )

                threading.Thread(
                    target=read_mount, daemon=True
                ).start()
                deadline = time.monotonic() + 12
                while time.monotonic() < deadline:
                    if self.closed:
                        raise RuntimeError(
                            "Application is closing."
                        )
                    if os.path.ismount(mountpoint):
                        with self.lock:
                            self.play["status"] = "mounted"
                        self.emit(
                            "terminal",
                            "Playground mounted. Try: mkdir demo; "
                            "echo hello > demo/notes.txt; "
                            "cat demo/notes.txt\n"
                        )
                        return
                    if process.poll() is not None:
                        break
                    time.sleep(0.1)
                raise RuntimeError(
                    "FUSE did not mount. Check the activity log "
                    "and WSL FUSE configuration."
                )
            self.stop_command()
            path = self.play["path"]
            if path and os.path.ismount(path):
                result = subprocess.run(
                    ["fusermount3", "-u", path],
                    capture_output=True, text=True, timeout=10
                )
                if result.returncode:
                    raise RuntimeError(
                        result.stderr.strip()
                        or "Unmount failed; close any other "
                        "terminal using this mount."
                    )
            if self.mount_process:
                try:
                    self.mount_process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    stop_process(self.mount_process)
            with self.lock:
                self.play["status"] = "unmounted"
            self.emit(
                "terminal",
                "Playground unmounted. Its image remains "
                "in the session directory.\n"
            )
        except Exception as exc:
            path = self.play["path"]
            mounted = bool(path and os.path.ismount(path))
            if mount and not mounted:
                stop_process(self.mount_process)
            with self.lock:
                self.play.update(
                    status="mounted" if mounted else "unmounted",
                    error=str(exc)
                )
            self.emit("error", str(exc))
        finally:
            with self.lock:
                self.play["busy"] = False

    def command(self, text):
        if (
            not isinstance(text, str)
            or not text.strip() or len(text) > 4096
        ):
            raise ValueError(
                "Enter a command of at most 4096 characters."
            )
        with self.lock:
            if (
                self.closed or self.play["busy"]
                or not os.path.ismount(self.play["path"])
            ):
                raise ValueError(
                    "Mount the playground before running commands."
                )
            if self.play["command_running"]:
                raise ValueError(
                    "A command is already running."
                )
            self.play["command_running"] = True
            self.command_cancelled = False
        threading.Thread(
            target=self.command_worker, args=(text,), daemon=True
        ).start()

    def command_worker(self, text):
        self.emit("terminal", "$ " + text + "\n")
        process = None
        timer = None
        try:
            with self.lock:
                if (
                    self.closed or self.command_cancelled
                    or self.play["busy"]
                    or not os.path.ismount(self.play["path"])
                ):
                    raise RuntimeError(
                        "Command cancelled before execution."
                    )
                process = subprocess.Popen(
                    [
                        "/bin/bash", "--noprofile",
                        "--norc", "-c", text
                    ],
                    cwd=self.play["path"],
                    stdin=subprocess.DEVNULL,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    start_new_session=True
                )
                self.command_process = process
            timer = threading.Timer(
                20, lambda: stop_process(process)
            )
            timer.start()
            total = 0
            while True:
                chunk = os.read(process.stdout.fileno(), 4096)
                if not chunk:
                    break
                total += len(chunk)
                self.emit(
                    "terminal",
                    chunk.decode("utf-8", errors="replace")
                )
                if total > 262144:
                    self.emit(
                        "terminal", "\nOutput limit reached.\n"
                    )
                    stop_process(process)
                    break
            code = process.wait()
            self.emit("terminal", f"\n[exit {code}]\n")
        except Exception as exc:
            self.emit("terminal", str(exc) + "\n")
        finally:
            if timer:
                timer.cancel()
            stop_process(process)
            with self.lock:
                self.command_process = None
                self.play["command_running"] = False

    def stop_command(self):
        with self.lock:
            self.command_cancelled = True
            process = self.command_process
        stop_process(process)

    def close(self):
        with self.lock:
            if self.closed:
                return
            self.closed = True
        self.stop()
        self.stop_command()
        if self.play_thread and self.play_thread.is_alive():
            self.play_thread.join(timeout=20)
        if self.play["path"] and os.path.ismount(
            self.play["path"]
        ):
            try:
                subprocess.run(
                    ["fusermount3", "-u", self.play["path"]],
                    capture_output=True, timeout=10
                )
            except (OSError, subprocess.TimeoutExpired):
                pass
        if (
            not self.play["path"]
            or not os.path.ismount(self.play["path"])
        ):
            stop_process(self.mount_process)


HTML = r'''<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>UBIFS // Observatory</title>
<style>
:root{
    color-scheme:dark;
    --bg:#070a12;
    --panel:rgba(16,23,39,.76);
    --line:rgba(150,181,224,.12);
    --text:#eaf2ff;
    --muted:#8d9db7;
    --cyan:#51e5ff;
    --purple:#b19aff;
    --green:#64efb7;
    --red:#ff708f;
    --amber:#ffd58b
}
*{box-sizing:border-box}
body{
    margin:0;
    background:var(--bg);
    color:var(--text);
    font:14px/1.5 ui-sans-serif,system-ui,-apple-system,
        BlinkMacSystemFont,"Segoe UI",sans-serif
}
body:before{
    content:"";
    position:fixed;
    inset:0;
    pointer-events:none;
    background:
        radial-gradient(ellipse at 5% 0%,#103a5344,transparent 45%),
        radial-gradient(ellipse at 95% 30%,#3920663d,transparent 45%),
        linear-gradient(#94b8ff04 1px,transparent 1px),
        linear-gradient(90deg,#94b8ff04 1px,transparent 1px);
    background-size:auto,auto,52px 52px,52px 52px;
    z-index:-1
}
button,input,select{font:inherit}
button{cursor:pointer}
button:disabled{opacity:.35;cursor:not-allowed}
button:focus-visible,input:focus-visible,select:focus-visible{
    outline:2px solid var(--cyan);
    outline-offset:3px
}
button,input,select{
    border:1px solid var(--line);
    border-radius:10px;
    background:#101828;
    color:var(--text);
    padding:10px 13px
}
button{
    transition:background .2s,transform .2s,border-color .2s
}
button:hover:enabled{
    background:#1b2840;
    border-color:#51e5ff55;
    transform:translateY(-1px)
}
.primary{
    color:#06131b;
    background:linear-gradient(115deg,var(--cyan),#a5d4ff);
    border:0;
    font-weight:750;
    box-shadow:0 0 28px #51e5ff1c
}
.primary:hover:enabled{
    background:linear-gradient(115deg,#9af3ff,#c0b0ff)
}
.danger{color:var(--red)}
.mono,pre,code{
    font-family:ui-monospace,SFMono-Regular,Consolas,monospace
}
.muted{color:var(--muted)}
.tiny{font-size:11px}
.eyebrow{
    text-transform:uppercase;
    letter-spacing:.18em;
    font-size:10px;
    color:var(--cyan);
    font-weight:750
}
.pill{
    display:inline-flex;
    align-items:center;
    gap:7px;
    padding:5px 10px;
    border:1px solid var(--line);
    border-radius:99px;
    font-size:11px;
    color:var(--muted);
    background:#10182788
}
.dot{
    display:inline-block;
    width:7px;
    height:7px;
    border-radius:50%;
    background:var(--muted)
}
.dot.live{
    background:var(--green);
    box-shadow:0 0 12px #64efb766
}
.shell{
    max-width:1530px;
    margin:auto;
    padding:26px 32px 40px
}
.top{
    display:flex;
    align-items:center;
    justify-content:space-between;
    gap:20px
}
.brand{
    display:flex;
    align-items:center;
    gap:12px;
    letter-spacing:.12em;
    font-weight:750;
    font-size:13px
}
.logo{
    width:38px;
    height:38px;
    display:grid;
    place-items:center;
    border-radius:12px;
    background:linear-gradient(135deg,#51e5ff22,#b19aff22);
    border:1px solid #51e5ff44;
    box-shadow:inset 0 0 20px #51e5ff08
}
.right{display:flex;gap:10px;align-items:center}
.hero{
    display:flex;
    align-items:end;
    justify-content:space-between;
    gap:24px;
    margin:33px 0 23px
}
h1{
    font-size:clamp(28px,3.5vw,45px);
    line-height:1.12;
    letter-spacing:-.045em;
    margin:10px 0 12px;
    font-weight:720
}
h1 span{
    background:linear-gradient(105deg,#a6f4ff,#b6a0ff);
    background-clip:text;
    color:transparent
}
.hero p{color:var(--muted);margin:0;font-size:13px}
.hero-actions{display:flex;gap:9px;padding-bottom:3px}
.glass{
    background:var(--panel);
    border:1px solid var(--line);
    border-radius:17px;
    box-shadow:0 16px 50px #0002,inset 0 1px #fff03;
    backdrop-filter:blur(24px)
}
.metrics{
    display:grid;
    grid-template-columns:repeat(4,1fr);
    gap:14px;
    margin:20px 0
}
.metric{
    padding:18px 21px;
    position:relative;
    overflow:hidden
}
.metric:after{
    content:"";
    position:absolute;
    width:100px;
    height:100px;
    border-radius:50%;
    right:-48px;
    bottom:-65px;
    background:var(--tint,var(--cyan));
    filter:blur(35px);
    opacity:.25
}
.metric-label{
    font-size:11px;
    letter-spacing:.05em;
    color:var(--muted)
}
.metric-value{
    font-size:29px;
    letter-spacing:-.04em;
    font-weight:720;
    margin:5px 0
}
.metric-note{font-size:10px;color:var(--muted)}
.controls{
    display:flex;
    gap:14px;
    align-items:end;
    padding:16px 19px;
    margin-bottom:17px;
    flex-wrap:wrap
}
.field{display:flex;flex-direction:column;gap:5px}
.field label{
    font-size:10px;
    color:var(--muted);
    letter-spacing:.07em;
    text-transform:uppercase
}
.field select{min-width:220px;width:260px;max-width:100%}
.field input{width:160px}
.field.small input{width:120px}
.grow{flex:1}
.progress-wrap{min-width:220px}
.progress-top{
    display:flex;
    justify-content:space-between;
    color:var(--muted);
    font-size:11px;
    margin-bottom:7px
}
.track{
    height:5px;
    background:#ffffff08;
    border-radius:20px;
    overflow:hidden
}
.fill{
    height:100%;
    width:0;
    background:linear-gradient(90deg,var(--cyan),var(--purple));
    transition:width .4s;
    box-shadow:0 0 12px #51e5ff55
}
.main-grid{
    display:grid;
    grid-template-columns:1.04fr 1fr;
    gap:17px;
    align-items:start
}
.main-grid>*,.console-grid>*{min-width:0}
.section-head{
    display:flex;
    justify-content:space-between;
    align-items:center;
    padding:18px 20px;
    border-bottom:1px solid var(--line);
    gap:12px
}
.section-head h2{
    font-size:13px;
    margin:0;
    font-weight:650;
    letter-spacing:.01em
}
.section-head small{color:var(--muted);font-size:10px}
.filters{display:flex;gap:5px}
.filters button{
    padding:5px 9px;
    font-size:10px;
    border-color:transparent;
    background:transparent;
    color:var(--muted)
}
.filters button.active{
    color:var(--cyan);
    background:#51e5ff10;
    border-color:#51e5ff22
}
.case-list{height:514px;overflow:auto;padding:7px}
.case-row{
    display:flex;
    gap:12px;
    align-items:center;
    padding:11px 12px;
    border:1px solid transparent;
    border-radius:11px;
    cursor:pointer;
    transition:background .2s;
    margin:3px 0
}
.case-row:hover{background:#ffffff04}
.case-row.selected{
    background:linear-gradient(90deg,#51e5ff0b,#b19aff07);
    border-color:#51e5ff28
}
.status-icon{
    width:28px;
    height:28px;
    display:grid;
    place-items:center;
    border-radius:9px;
    font-size:12px;
    background:#ffffff05;
    color:var(--muted);
    flex-shrink:0
}
.case-row.PASS .status-icon{
    color:var(--green);background:#64efb70c
}
.case-row.FAIL .status-icon{
    color:var(--red);background:#ff708f0c
}
.case-row.RUNNING .status-icon{
    color:var(--cyan);
    background:#51e5ff12;
    animation:pulse 1.4s infinite
}
.case-row.SKIP .status-icon{color:var(--amber)}
.case-name{
    font-size:11px;font-weight:700;letter-spacing:.03em
}
.case-desc{
    font-size:10px;color:var(--muted);margin-top:2px
}
.case-right{
    margin-left:auto;
    text-align:right;
    white-space:nowrap;
    font-size:10px;
    color:var(--muted)
}
.run-one{
    padding:5px 9px;
    font-size:11px;
    background:transparent;
    border-color:#ffffff0a
}
.inspector-body{padding:18px 20px;min-height:514px}
.empty{
    display:grid;
    place-items:center;
    text-align:center;
    color:var(--muted);
    height:430px;
    font-size:12px
}
.empty-symbol{
    font-size:30px;margin-bottom:12px;color:#51e5ff66
}
.tabs{display:flex;gap:5px}
.tabs button{
    padding:5px 10px;
    background:transparent;
    border:0;
    font-size:10px;
    color:var(--muted)
}
.tabs button.active{
    background:#b19aff14;color:var(--purple)
}
.detail-title{
    display:flex;
    align-items:center;
    justify-content:space-between;
    font-weight:700;
    margin-bottom:16px
}
.mini-stats{
    display:grid;
    grid-template-columns:repeat(3,1fr);
    gap:9px;
    margin-bottom:18px
}
.mini-stats div{
    border:1px solid var(--line);
    background:#090f1b66;
    border-radius:10px;
    padding:10px
}
.mini-stats strong{
    display:block;font-size:18px;font-weight:650
}
.mini-stats span{
    color:var(--muted);
    font-size:9px;
    text-transform:uppercase;
    letter-spacing:.04em
}
.subhead{
    display:flex;
    align-items:center;
    justify-content:space-between;
    font-size:10px;
    color:var(--muted);
    margin:14px 0 8px
}
.leb-grid{
    display:grid;
    grid-template-columns:repeat(8,1fr);
    gap:6px
}
.leb{
    border:1px solid #51e5ff25;
    background:linear-gradient(135deg,#51e5ff0b,#51e5ff03);
    border-radius:7px;
    padding:8px 2px;
    text-align:center
}
.leb b{
    display:block;
    font-size:10px;
    color:#a5eeff;
    font-weight:600
}
.leb span{font-size:8px;color:var(--muted)}
.peb-grid{
    display:grid;
    grid-template-columns:repeat(11,1fr);
    gap:5px
}
.peb{
    height:29px;
    display:grid;
    place-items:center;
    border-radius:5px;
    border:1px solid #51e5ff2c;
    background:#51e5ff10;
    font-size:9px;
    color:#9ae5f6
}
.peb.meta{
    color:var(--purple);
    border-color:#b19aff44;
    background:#b19aff13
}
.peb.spare{
    color:var(--muted);
    background:#ffffff03;
    border-color:#ffffff13
}
.peb.bad{
    color:var(--red);
    border-color:#ff708f55;
    background:#ff708f15
}
.legend{
    display:flex;
    gap:12px;
    font-size:9px;
    color:var(--muted);
    margin-top:7px
}
.legend i{
    display:inline-block;
    width:6px;
    height:6px;
    border-radius:2px;
    margin-right:4px
}
.wear{
    height:78px;
    display:flex;
    gap:4px;
    align-items:end;
    border-bottom:1px solid var(--line);
    padding-top:10px
}
.wear-col{
    flex:1;height:100%;display:flex;align-items:end
}
.wear-bar{
    width:100%;
    min-height:3px;
    border-radius:3px 3px 0 0;
    background:linear-gradient(0deg,#51e5ff33,#51e5ffbd);
    transition:height .6s
}
.wear-bar.meta{
    background:linear-gradient(0deg,#b19aff33,#b19affbd)
}
.wear-bar.bad{background:#ff708f44}
.root-line{
    font-size:10px;
    color:var(--muted);
    padding:10px 0 0;
    overflow-wrap:anywhere
}
.console-grid{
    display:grid;
    grid-template-columns:1fr 1fr;
    gap:17px;
    margin-top:17px
}
.console{
    height:225px;
    overflow:auto;
    margin:0;
    padding:15px 18px;
    font:11px/1.7 ui-monospace,SFMono-Regular,Consolas,monospace;
    background:#03071155;
    white-space:pre-wrap;
    overflow-wrap:anywhere;
    color:#a4b4cc
}
.terminal{color:#bbf5df}
.command-line{
    display:flex;
    gap:8px;
    padding:12px;
    border-top:1px solid var(--line);
    align-items:center
}
.prompt{color:var(--green);padding-left:5px}
.command-line input{
    background:transparent;
    border:0;
    outline:none;
    flex:1;
    min-width:60px;
    padding:5px;
    font:11px ui-monospace,monospace
}
.command-line button{padding:6px 10px;font-size:10px}
.footer{
    display:flex;
    justify-content:space-between;
    gap:15px;
    color:#64748e;
    font-size:10px;
    margin-top:18px
}
.footer a{color:var(--muted)}
.tree-box{
    height:380px;
    overflow:auto;
    border:1px solid var(--line);
    border-radius:10px;
    background:#060c1655
}
.tree-box svg{display:block}
.tree-edge{
    stroke:#51e5ff45;
    stroke-width:1.5;
    fill:none;
    stroke-dasharray:5 4;
    animation:flow 20s linear infinite
}
.tree-node{animation:appear .35s ease both}
.trace{
    height:425px;
    overflow:auto;
    white-space:pre-wrap;
    font:10px/1.6 ui-monospace,monospace;
    color:#a5b9d4;
    margin:0
}
.toast{
    position:fixed;
    bottom:25px;
    left:50%;
    transform:translateX(-50%);
    max-width:min(650px,90vw);
    padding:13px 20px;
    border:1px solid #ff708f44;
    background:#211522ed;
    color:#ffdbe2;
    border-radius:12px;
    box-shadow:0 15px 45px #0008;
    z-index:20
}
.hidden{display:none!important}
.error-line{
    color:var(--red);
    font-size:11px;
    margin-top:10px;
    overflow-wrap:anywhere
}
.benchmark{
    font-size:10px;
    padding:10px;
    border:1px solid #64efb726;
    border-radius:8px;
    background:#64efb706;
    margin:12px 0;
    color:#b1e7d2
}
.spinner{display:inline-block;animation:pulse 1s infinite}
@keyframes pulse{50%{opacity:.4}}
@keyframes appear{
    from{opacity:0;transform:translateY(5px)}
    to{opacity:1;transform:none}
}
@keyframes flow{to{stroke-dashoffset:-180}}
@media(max-width:1080px){
    .shell{padding:20px}
    .hero{align-items:start}
    .main-grid,.console-grid{grid-template-columns:1fr}
    .case-list{height:390px}
    .inspector-body{min-height:480px}
    .hero-actions{flex-wrap:wrap}
    .top .right .pill:first-child{display:none}
}
@media(max-width:650px){
    .shell{padding:15px}
    .hero{display:block}
    .hero-actions{margin-top:20px}
    .metrics{grid-template-columns:repeat(2,1fr);gap:9px}
    .metric{padding:14px}
    .controls{gap:10px}
    .field select{min-width:180px;width:260px}
    .field input{width:135px}
    .top .pill{font-size:9px}
    .footer{display:block}
    .filters button{padding:5px}
    .section-head{padding:14px}
    .leb-grid{grid-template-columns:repeat(4,1fr)}
    .peb-grid{grid-template-columns:repeat(11,1fr)}
    .inspector-body{padding:15px}
    .hero p{max-width:320px}
    .case-desc{max-width:220px}
    .top,.section-head{flex-wrap:wrap}
    .top .right{margin-left:auto}
    .brand{font-size:11px}
    .section-head .right{flex-wrap:wrap}
}
@media(prefers-reduced-motion:reduce){
    *{animation:none!important;transition:none!important}
}
</style>
</head>
<body>
<div class="shell">
<header class="top">
    <div class="brand">
        <div class="logo">
            <svg width="23" height="23" viewBox="0 0 24 24" fill="none">
                <rect x="5" y="5" width="14" height="14" rx="3"
                    stroke="#51e5ff"/>
                <path d="M9 9h6v6H9zM9 2v3m6-3v3M9 19v3m6-3v3M2 9h3m-3 6h3m14-6h3m-3 6h3"
                    stroke="#b19aff"/>
            </svg>
        </div>
        UBIFS <span class="muted">/</span> OBSERVATORY
    </div>
    <div class="right">
        <span class="pill">C filesystem · NAND simulation</span>
        <span class="pill">
            <i id="connectionDot" class="dot"></i>
            <span id="connection">Connecting</span>
        </span>
    </div>
</header>

<section class="hero">
    <div>
        <div class="eyebrow">Filesystem engineering lab</div>
        <h1>Every write.<br><span>Under the microscope.</span></h1>
        <p>Real tests. Real storage state. A clear view beneath the filesystem.</p>
    </div>
    <div class="hero-actions">
        <button id="export">↓ Export report</button>
        <button class="danger" id="stop" disabled>■ Stop</button>
        <button class="primary" id="run">▶ Run suite</button>
    </div>
</section>

<div class="metrics">
    <div class="glass metric" style="--tint:var(--green)">
        <div class="metric-label">PASSED</div>
        <div class="metric-value" id="passed">—</div>
        <div class="metric-note" id="caseTotal">Waiting for a run</div>
    </div>
    <div class="glass metric" style="--tint:var(--red)">
        <div class="metric-label">FAILED / SKIPPED</div>
        <div class="metric-value" id="failed">—</div>
        <div class="metric-note" id="runStatus">Ready when you are</div>
    </div>
    <div class="glass metric">
        <div class="metric-label">ASSERTIONS</div>
        <div class="metric-value" id="assertions">—</div>
        <div class="metric-note">Verified conditions, not just return codes</div>
    </div>
    <div class="glass metric" style="--tint:var(--purple)">
        <div class="metric-label">ELAPSED</div>
        <div class="metric-value" id="elapsed">—</div>
        <div class="metric-note" id="revision">Source revision will appear here</div>
    </div>
</div>

<div class="glass controls">
    <div class="field">
        <label for="suite">Test selection</label>
        <select id="suite"><option value="all">Complete C suite</option></select>
    </div>
    <div class="field">
        <label for="seed">Reproduction seed</label>
        <input id="seed" value="20261128" inputmode="numeric">
    </div>
    <div class="field small">
        <label for="rounds">Model operations</label>
        <input id="rounds" type="number" min="1" max="10000" value="200">
    </div>
    <div class="grow"></div>
    <div class="progress-wrap">
        <div class="progress-top">
            <span id="current">Awaiting execution</span>
            <span id="progressText">0 / 0</span>
        </div>
        <div class="track"><div class="fill" id="progress"></div></div>
    </div>
</div>

<div class="main-grid">
    <section class="glass">
        <div class="section-head">
            <div>
                <h2>Test library</h2>
                <small>One authoritative C engine</small>
            </div>
            <div class="filters" id="filters">
                <button class="active" data-filter="all">All</button>
                <button data-filter="PASS">Passed</button>
                <button data-filter="FAIL">Failed</button>
            </div>
        </div>
        <div class="case-list" id="cases">
            <div class="empty">Loading test catalog…</div>
        </div>
    </section>
    <section class="glass">
        <div class="section-head">
            <div>
                <h2>Storage inspector</h2>
                <small id="inspectorHint">Select a case to inspect its final state</small>
            </div>
            <div class="tabs" id="tabs">
                <button class="active" data-tab="hardware">Flash</button>
                <button data-tab="tree">Tree</button>
                <button data-tab="trace">Trace</button>
            </div>
        </div>
        <div class="inspector-body" id="inspector">
            <div class="empty">
                <div>
                    <div class="empty-symbol">◇</div>
                    Your filesystem, revealed.<br>Run a case to begin.
                </div>
            </div>
        </div>
    </section>
</div>

<div class="console-grid">
    <section class="glass">
        <div class="section-head">
            <div>
                <h2>Execution feed</h2>
                <small>Live runner events and diagnostics</small>
            </div>
            <button id="clearFeed" class="tiny">Clear</button>
        </div>
        <pre class="console" id="feed">Observatory initialized. No tests have been run.</pre>
    </section>
    <section class="glass">
        <div class="section-head">
            <div>
                <h2>Playground terminal
                    <span class="pill" id="playStatus">unmounted</span>
                </h2>
                <small>Each command starts at the disposable mount root</small>
            </div>
            <div class="right">
                <button id="unmount" class="tiny" disabled>Unmount</button>
                <button id="mount" class="tiny">Create & mount</button>
            </div>
        </div>
        <pre class="console terminal" id="terminal">Mount a fresh playground to use ls, cat, mkdir, ln and mv.
The playground is separate from all test images.</pre>
        <form class="command-line" id="commandForm">
            <span class="prompt">❯</span>
            <input id="command" autocomplete="off" spellcheck="false"
                placeholder="ls -la; echo hello > notes.txt; cat notes.txt">
            <button id="commandStop" type="button" disabled>Stop</button>
            <button id="commandRun" type="submit" disabled>↵ Run</button>
        </form>
    </section>
</div>

<footer class="footer">
    <span>C core + simulated hardware · Live mounted-FUSE behavior is exercised separately in the playground.</span>
    <span id="workspace">Local session</span>
</footer>
</div>
<div id="toast" class="toast hidden" role="alert"></div>

<script>
const TOKEN=__TOKEN__;
const $=s=>document.querySelector(s);
const esc=s=>String(s??'').replace(/[&<>"']/g,c=>({
    '&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'
}[c]));

let state=null,cursor=0,selected=null,filter='all',tab='hardware';
let lastRun=null,pinned=false,inspectCache={},treeBusy=false;
let lastInspectKey='',toastTimer,history=[],historyIndex=0;

const fmt=n=>Number(n||0).toLocaleString();
const ms=n=>Number(n||0)<1000
    ?Number(n||0).toFixed(1)+' ms'
    :(Number(n||0)/1000).toFixed(2)+' s';

async function api(path,body){
    const r=await fetch(path,{
        method:body===undefined?'GET':'POST',
        headers:{
            'X-FS-Token':TOKEN,
            ...(body===undefined?{}:{'Content-Type':'application/json'})
        },
        body:body===undefined?undefined:JSON.stringify(body)
    });
    const d=await r.json();
    if(!r.ok)throw Error(d.error||'Request failed');
    return d;
}

function toast(text){
    $('#toast').textContent=text;
    $('#toast').classList.remove('hidden');
    clearTimeout(toastTimer);
    toastTimer=setTimeout(()=>$('#toast').classList.add('hidden'),6500);
}

function append(id,text){
    const el=$(id);
    const follow=el.scrollHeight-el.scrollTop-el.clientHeight<50;
    el.textContent=(el.textContent+'\n'+text).slice(-80000);
    if(follow)el.scrollTop=el.scrollHeight;
}

function terminal(text){
    const el=$('#terminal');
    el.textContent=(
        el.textContent+text.replace(/\x1b\[[0-?]*[ -/]*[@-~]/g,'')
    ).slice(-100000);
    el.scrollTop=el.scrollHeight;
}

async function run(which){
    try{
        await api('/api/run',{
            case:which||$('#suite').value,
            seed:$('#seed').value.trim(),
            rounds:$('#rounds').value
        });
        pinned=false;
    }catch(e){toast(e.message);}
}

function rowStatus(id){
    const r=state?.run;
    if(r?.reports[id])return r.reports[id].status;
    return r?.running&&r.current===id?'RUNNING':'WAIT';
}

function renderCases(){
    const active=state.run?.running;
    $('#cases').innerHTML=state.catalog
        .filter(c=>filter==='all'||rowStatus(c.id)===filter)
        .map(c=>{
            const r=state.run?.reports[c.id];
            const s=rowStatus(c.id);
            const icon={
                PASS:'✓',FAIL:'×',SKIP:'–',RUNNING:'◌',WAIT:'·'
            }[s]||'!';
            return `
                <div class="case-row ${s} ${selected===c.id?'selected':''}"
                    data-case="${esc(c.id)}">
                    <div class="status-icon">${icon}</div>
                    <div>
                        <div class="case-name">${esc(c.id)}</div>
                        <div class="case-desc">${esc(c.name)}</div>
                    </div>
                    <div class="case-right">
                        ${r?ms(r.elapsed_ms):s==='RUNNING'?'running':'pending'}
                        <br>
                        <span class="tiny">${r?fmt(r.checks)+' checks':''}</span>
                    </div>
                    <button class="run-one"
                        aria-label="Run ${esc(c.id)}"
                        data-run="${esc(c.id)}"
                        ${active?'disabled':''}>▶</button>
                </div>`;
        }).join('')||'<div class="empty">No matching cases.</div>';
}

function renderHardware(r){
    const s=r.state||{},h=r.hardware||{},io=r.io||{};
    const wear=h.erase_counts||[],mapping=h.mapping||[];
    const mapped=new Set(mapping);
    const bad=i=>Boolean((h.bad_mask||0)&(1<<i));
    const healthy=wear.filter((x,i)=>i>=2&&!bad(i));
    const spread=healthy.length
        ?Math.max(...healthy)-Math.min(...healthy):0;
    const bench=state.run.comparisons.find(x=>x.case===selected);
    return `
        <div class="detail-title">
            <span>${esc(selected)}</span>
            <span class="pill">${esc(r.status)} · ${ms(r.elapsed_ms)}</span>
        </div>
        <div class="mini-stats">
            <div><strong>${fmt(s.free_pages)}</strong>
                <span>free / 224 pages</span></div>
            <div><strong>${fmt(io.page_programs)}</strong>
                <span>page programs</span></div>
            <div><strong>${fmt(s.inodes)}</strong>
                <span>inodes</span></div>
        </div>
        ${r.reason?`
            <div class="error-line">${esc(r.reason)} · errno ${r.errno}</div>
        `:''}
        ${bench?`
            <div class="benchmark">
                32 overwrites: ${bench.sync_programs} synchronous programs
                → ${bench.buffered_programs} buffered programs.<br>
                Enqueue ${ms(bench.enqueue_ms)} · flush ${ms(bench.flush_ms)}
            </div>
        `:''}
        ${h.valid?`
            <div class="subhead">
                <span>LOGICAL → PHYSICAL MAPPING</span>
                <span>generation ${fmt(h.generation)}</span>
            </div>
            <div class="leb-grid">
                ${mapping.map((p,i)=>`
                    <div class="leb"
                        title="Logical block ${i} maps to physical block ${p}">
                        <b>L${String(i).padStart(2,'0')}</b>
                        <span>→ P${String(p).padStart(2,'0')}</span>
                    </div>
                `).join('')}
            </div>
            <div class="subhead">
                <span>PHYSICAL BLOCK POOL</span>
                <span>${wear.filter(
                    (x,i)=>i>=2&&!bad(i)&&!mapped.has(i)
                ).length} spares</span>
            </div>
            <div class="peb-grid">
                ${wear.map((n,i)=>`
                    <div class="peb ${
                        i<2?'meta':bad(i)?'bad':!mapped.has(i)?'spare':''
                    }" title="PEB ${i} · ${n} erases">${i}</div>
                `).join('')}
            </div>
            <div class="legend">
                <span><i style="background:var(--cyan)"></i>mapped</span>
                <span><i style="background:var(--purple)"></i>metadata</span>
                <span><i style="background:#607089"></i>spare</span>
                <span><i style="background:var(--red)"></i>bad</span>
            </div>
            <div class="subhead">
                <span>ERASE DISTRIBUTION</span>
                <span>healthy-pool spread ${spread}</span>
            </div>
            <div class="wear">
                ${wear.map((n,i)=>`
                    <div class="wear-col" title="PEB ${i}: ${n} erases">
                        <div class="wear-bar ${
                            i<2?'meta':bad(i)?'bad':''
                        }" style="height:${
                            Math.max(4,n/Math.max(1,...wear)*100)
                        }%"></div>
                    </div>
                `).join('')}
            </div>
        `:'<div class="muted">No hardware snapshot is available for this case.</div>'}
        <div class="root-line mono">
            root slot ${s.index_slot??'—'} · id ${s.index_id??'—'}
            · level ${s.index_level??'—'} · txn ${s.transaction??'—'}<br>
            ${fmt(s.data_mappings)} data mappings
            · ${fmt(s.snapshots)} snapshots
            · ${fmt(io.corrected_chunks)} ECC corrections<br>
            <span class="tiny">
                I/O counters cover the runner worker;
                external maintenance is excluded.
            </span>
        </div>`;
}

function drawTree(data){
    const box=$('#treeCanvas');
    if(!box)return;
    if(!data.nodes.length){
        box.innerHTML=`
            <div class="empty" style="height:330px">
                This state has no file-data index nodes.
            </div>`;
        return;
    }
    const nodes=data.nodes.map(n=>({...n,key:String(n.slot)}));
    const seen=new Set(nodes.map(n=>n.key));
    for(const n of [...nodes]){
        if(n.kind==='Leaf'){
            for(const e of n.entries){
                if(!seen.has(String(e.slot))){
                    seen.add(String(e.slot));
                    nodes.push({
                        kind:'Data',level:-1,slot:e.slot,id:e.id,
                        file:e.file,page:e.page,
                        key:String(e.slot),entries:[]
                    });
                }
            }
        }
    }
    const levels=[...new Set(nodes.map(n=>n.level))]
        .sort((a,b)=>b-a);
    const width=Math.max(
        600,...levels.map(
            l=>nodes.filter(n=>n.level===l).length*145
        )
    );
    const height=levels.length*110+35,pos={};
    levels.forEach((level,row)=>{
        const group=nodes.filter(n=>n.level===level);
        group.forEach((n,i)=>{
            pos[n.key]={
                x:(i+.5)*width/group.length,
                y:row*110+20
            };
        });
    });
    let svg=`
        <svg xmlns="http://www.w3.org/2000/svg"
            width="${width}" height="${height}"
            viewBox="0 0 ${width} ${height}">`;
    for(const n of nodes){
        for(const e of n.entries){
            const a=pos[n.key],b=pos[String(e.slot)];
            if(b){
                svg+=`
                    <path class="tree-edge"
                        d="M${a.x},${a.y+48}
                        C${a.x},${a.y+80}
                        ${b.x},${b.y-30} ${b.x},${b.y}"/>`;
            }
        }
    }
    for(const n of nodes){
        const p=pos[n.key];
        const color=n.kind==='Data'?'#64efb7'
            :n.kind==='Leaf'?'#b19aff':'#51e5ff';
        svg+=`
            <g class="tree-node">
                <rect x="${p.x-57}" y="${p.y}"
                    width="114" height="48" rx="9"
                    fill="#101b2b" stroke="${color}" stroke-opacity=".6"/>
                <text x="${p.x}" y="${p.y+18}" fill="${color}"
                    font-size="10" text-anchor="middle"
                    font-family="monospace">${
                        n.kind==='Data'
                        ?'file '+n.file+' / page '+n.page
                        :n.kind+' · L'+n.level
                    }</text>
                <text x="${p.x}" y="${p.y+35}" fill="#a2b1c8"
                    font-size="9" text-anchor="middle"
                    font-family="monospace">
                    slot ${n.slot} · id ${n.id}
                </text>
            </g>`;
    }
    box.innerHTML=svg+'</svg>';
}

async function loadInspection(id,key){
    if(treeBusy)return;
    treeBusy=true;
    try{
        const data=await api(
            '/api/inspect?case='+encodeURIComponent(id)
        );
        inspectCache[key]=data;
    }catch(e){
        inspectCache[key]={error:e.message};
    }finally{
        treeBusy=false;
        if(selected===id)renderInspector();
    }
}

function renderInspector(){
    const r=state?.run?.reports[selected];
    const cacheKey=state?.run?.id+':'+selected;
    const infoStamp=inspectCache[cacheKey]?'loaded':'pending';
    const stamp=cacheKey+':'+tab+':'+Boolean(r)
        +':'+infoStamp+':'+Boolean(state?.run?.running);
    if(stamp===lastInspectKey){
        if(!r||tab==='hardware'||inspectCache[cacheKey])return;
        if(!treeBusy)loadInspection(selected,cacheKey);
        return;
    }
    lastInspectKey=stamp;
    $('#inspectorHint').textContent=selected
        ?'Final state · '+selected
        :'Select a case to inspect its final state';
    if(!r){
        $('#inspector').innerHTML=`
            <div class="empty"><div>
                <div class="empty-symbol">◇</div>
                ${esc(
                    selected&&state?.run?.running
                    ?'Case in progress. Its final state will appear here.'
                    :'Run a case, then select it to inspect the result.'
                )}
            </div></div>`;
        return;
    }
    if(tab==='hardware'){
        $('#inspector').innerHTML=renderHardware(r);
        return;
    }
    const key=state.run.id+':'+selected;
    const info=inspectCache[key];
    if(!info){
        $('#inspector').innerHTML=`
            <div class="empty">
                <span class="spinner">Reading the persisted image…</span>
            </div>`;
        loadInspection(selected,key);
        return;
    }
    if(info.error){
        $('#inspector').innerHTML=`
            <div class="empty"><div>${esc(info.error)}</div></div>`;
        return;
    }
    if(tab==='trace'){
        $('#inspector').innerHTML='<pre class="trace"></pre>';
        $('#inspector pre').textContent=info.trace;
    }else{
        $('#inspector').innerHTML=`
            <div class="subhead">
                <span>PERSISTED INDEX · ACTUAL REFERENCES</span>
                <span>scroll to explore</span>
            </div>
            <div class="tree-box" id="treeCanvas"></div>
            <div class="root-line mono"></div>`;
        $('#inspector .root-line').textContent=info.image;
        drawTree(info);
    }
}

function render(){
    const r=state.run;
    const reports=Object.values(r?.reports||{});
    const pass=reports.filter(x=>x.status==='PASS').length;
    const fail=reports.filter(x=>x.status==='FAIL').length;
    const skip=reports.filter(x=>x.status==='SKIP').length;
    const total=r
        ?r.config.case==='all'?state.catalog.length:1
        :state.catalog.length;
    $('#passed').textContent=r?fmt(pass):'—';
    $('#failed').textContent=r?fail+' / '+skip:'—';
    $('#assertions').textContent=r
        ?fmt(reports.reduce((a,x)=>a+x.checks,0)):'—';
    $('#caseTotal').textContent=r
        ?reports.length+' of '+total+' cases completed'
        :state.catalog.length+' cases ready';
    $('#runStatus').textContent=r?.status||'Ready when you are';
    $('#revision').textContent=r?.meta?.commit
        ?'revision '+r.meta.commit:'Source revision will appear here';
    $('#current').textContent=r?.current||r?.status||'Awaiting execution';
    $('#progressText').textContent=reports.length+' / '+total;
    $('#progress').style.width=(
        reports.length/Math.max(1,total)*100
    )+'%';
    $('#run').disabled=Boolean(r?.running);
    $('#stop').disabled=!r?.running;
    $('#export').disabled=!r;
    $('#suite').disabled=Boolean(r?.running);
    $('#seed').disabled=Boolean(r?.running);
    $('#rounds').disabled=Boolean(r?.running);
    $('#workspace').textContent=state.workspace.split('/').slice(-1)[0];

    const p=state.play;
    $('#playStatus').textContent=p.status;
    $('#mount').disabled=p.busy||p.status==='mounted';
    $('#unmount').disabled=p.busy||p.status!=='mounted';
    $('#commandRun').disabled=
        p.busy||p.command_running||p.status!=='mounted';
    $('#commandStop').disabled=!p.command_running;
    renderCases();
    renderInspector();
}

function updateElapsed(){
    const r=state?.run;
    $('#elapsed').textContent=r
        ?((r.finished||Date.now()/1000)-r.started).toFixed(1)+' s'
        :'—';
}

async function poll(){
    try{
        const next=await api('/api/state?after='+cursor);
        if(next.run?.id!==lastRun){
            lastRun=next.run?.id;
            selected=next.run?.config.case==='all'
                ?null:next.run?.config.case;
            pinned=false;
            inspectCache={};
        }
        state=next;
        cursor=next.cursor;
        if($('#suite').options.length===1){
            for(const c of next.catalog){
                const o=document.createElement('option');
                o.value=c.id;
                o.textContent=c.id+' — '+c.name;
                $('#suite').append(o);
            }
        }
        for(const e of next.events){
            if(e.kind==='terminal'){
                terminal(e.data);
            }else if(e.kind==='runner'){
                const v=e.data;
                if(v.event==='case_start'){
                    if(!pinned)selected=v.case;
                    append('#feed','▶ '+v.case+' — '+v.description);
                }else if(v.event==='case_end'){
                    append(
                        '#feed',
                        (v.status==='PASS'?'✓ ':v.status==='FAIL'?'× ':'– ')
                        +v.case+' · '+fmt(v.checks)
                        +' checks · '+ms(v.elapsed_ms)
                    );
                    if(v.reason)append('#feed','  '+v.reason);
                }else if(v.event==='progress'){
                    append(
                        '#feed','  MODEL '+v.operations+' / '+v.total
                    );
                }else if(v.event==='run_end'){
                    append(
                        '#feed','━━ '+v.status+' · '+v.passed
                        +' passed / '+v.failed+' failed ━━'
                    );
                }
            }else{
                append('#feed',e.data);
                if(e.kind==='error')toast(e.data);
            }
        }
        $('#connection').textContent='Local engine online';
        $('#connectionDot').className='dot live';
        render();
        updateElapsed();
    }catch(e){
        $('#connection').textContent='Disconnected';
        $('#connectionDot').className='dot';
    }finally{
        setTimeout(poll,650);
    }
}

$('#run').onclick=()=>run();
$('#stop').onclick=()=>api('/api/stop',{}).catch(e=>toast(e.message));

$('#cases').onclick=e=>{
    const play=e.target.closest('[data-run]');
    if(play){
        run(play.dataset.run);
        return;
    }
    const row=e.target.closest('[data-case]');
    if(row){
        selected=row.dataset.case;
        pinned=true;
        renderCases();
        renderInspector();
    }
};

$('#filters').onclick=e=>{
    const b=e.target.closest('[data-filter]');
    if(b){
        filter=b.dataset.filter;
        document.querySelectorAll('#filters button').forEach(
            x=>x.classList.toggle('active',x===b)
        );
        renderCases();
    }
};

$('#tabs').onclick=e=>{
    const b=e.target.closest('[data-tab]');
    if(b){
        tab=b.dataset.tab;
        document.querySelectorAll('#tabs button').forEach(
            x=>x.classList.toggle('active',x===b)
        );
        renderInspector();
    }
};

$('#clearFeed').onclick=()=>$('#feed').textContent='';
$('#mount').onclick=()=>api(
    '/api/playground/start',{}
).catch(e=>toast(e.message));
$('#unmount').onclick=()=>api(
    '/api/playground/stop',{}
).catch(e=>toast(e.message));
$('#commandStop').onclick=()=>api(
    '/api/command/stop',{}
).catch(e=>toast(e.message));

$('#commandForm').onsubmit=async e=>{
    e.preventDefault();
    const input=$('#command'),text=input.value.trim();
    if(!text)return;
    try{
        await api('/api/command',{command:text});
        history.push(text);
        historyIndex=history.length;
        input.value='';
    }catch(e){toast(e.message);}
};

$('#command').onkeydown=e=>{
    if(e.key==='ArrowUp'){
        e.preventDefault();
        historyIndex=Math.max(0,historyIndex-1);
        e.target.value=history[historyIndex]||'';
    }
    if(e.key==='ArrowDown'){
        e.preventDefault();
        historyIndex=Math.min(history.length,historyIndex+1);
        e.target.value=history[historyIndex]||'';
    }
};

$('#export').onclick=()=>{
    if(!state?.run)return;
    const report={
        schema:1,exported:new Date().toISOString(),run:state.run
    };
    const url=URL.createObjectURL(new Blob(
        [JSON.stringify(report,null,2)],
        {type:'application/json'}
    ));
    const a=document.createElement('a');
    a.href=url;
    a.download='ubifs-'+state.run.id+'.json';
    a.click();
    setTimeout(()=>URL.revokeObjectURL(url),1000);
};

setInterval(updateElapsed,200);
poll();
</script>
</body>
</html>'''


def main():
    parser = argparse.ArgumentParser(
        description="Local UBIFS Observatory"
    )
    parser.add_argument(
        "--root", type=Path,
        default=Path(__file__).resolve().parents[1]
    )
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--no-browser", action="store_true")
    args = parser.parse_args()
    if not sys.platform.startswith("linux"):
        parser.error(
            "Run this application inside Ubuntu/WSL."
        )
    if not (args.root / "src").is_dir():
        parser.error(
            "Save this as tools/fs_console.py "
            "or pass --root /path/to/repository."
        )
    if not 0 <= args.port <= 65535:
        parser.error("Invalid port.")
    try:
        lab = Lab(args.root)
    except (
        OSError, ValueError, RuntimeError,
        subprocess.SubprocessError
    ) as exc:
        parser.error(str(exc))
    token = secrets.token_urlsafe(32)

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def reply(self, status, data, kind="application/json"):
            body = (
                data.encode() if isinstance(data, str)
                else json.dumps(data).encode()
            )
            self.send_response(status)
            self.send_header(
                "Content-Type", kind + "; charset=utf-8"
            )
            self.send_header(
                "Content-Length", str(len(body))
            )
            self.send_header("Cache-Control", "no-store")
            self.send_header(
                "X-Content-Type-Options", "nosniff"
            )
            self.send_header("X-Frame-Options", "DENY")
            self.end_headers()
            try:
                self.wfile.write(body)
            except (
                BrokenPipeError, ConnectionResetError
            ):
                pass

        def authorized(self, api=True):
            port = self.server.server_address[1]
            hosts = {
                f"127.0.0.1:{port}", f"localhost:{port}"
            }
            if self.headers.get("Host") not in hosts:
                self.reply(
                    403, {"error": "Invalid host."}
                )
                return False
            origin = self.headers.get("Origin")
            if origin and origin not in {
                "http://" + host for host in hosts
            }:
                self.reply(403, {
                    "error": "Cross-origin request rejected."
                })
                return False
            if api and not secrets.compare_digest(
                self.headers.get("X-FS-Token", ""), token
            ):
                self.reply(403, {
                    "error": "Invalid local session token."
                })
                return False
            return True

        def do_GET(self):
            url = urlsplit(self.path)
            if not self.authorized(api=url.path != "/"):
                return
            try:
                if url.path == "/":
                    self.reply(
                        200,
                        HTML.replace(
                            "__TOKEN__", json.dumps(token)
                        ),
                        "text/html"
                    )
                elif url.path == "/api/state":
                    query = parse_qs(url.query)
                    after = int(
                        query.get("after", ["0"])[0]
                    )
                    self.reply(
                        200, lab.snapshot(after)
                    )
                elif url.path == "/api/inspect":
                    case = parse_qs(
                        url.query
                    ).get("case", [""])[0]
                    if case not in lab.ids:
                        raise ValueError("Unknown case.")
                    self.reply(
                        200, lab.inspect(case)
                    )
                else:
                    self.reply(
                        404, {"error": "Not found."}
                    )
            except (
                OSError, ValueError, RuntimeError,
                subprocess.SubprocessError
            ) as exc:
                self.reply(
                    400, {"error": str(exc)}
                )

        def do_POST(self):
            if not self.authorized():
                return
            try:
                length = int(
                    self.headers.get("Content-Length", "0")
                )
                if (
                    not 0 < length <= 16384
                    or self.headers.get_content_type()
                    != "application/json"
                ):
                    raise ValueError(
                        "Expected a small JSON request."
                    )
                body = json.loads(
                    self.rfile.read(length)
                )
                if not isinstance(body, dict):
                    raise ValueError(
                        "Expected a JSON object."
                    )
                actions = {
                    "/api/run": lambda: lab.start(body),
                    "/api/stop": lab.stop,
                    "/api/playground/start":
                        lambda: lab.playground(True),
                    "/api/playground/stop":
                        lambda: lab.playground(False),
                    "/api/command":
                        lambda: lab.command(body.get("command")),
                    "/api/command/stop": lab.stop_command
                }
                if self.path not in actions:
                    self.reply(
                        404, {"error": "Not found."}
                    )
                    return
                actions[self.path]()
                self.reply(200, {"ok": True})
            except (
                OSError, ValueError, RuntimeError,
                subprocess.SubprocessError
            ) as exc:
                self.reply(
                    400, {"error": str(exc)}
                )

    try:
        server = ThreadingHTTPServer(
            ("127.0.0.1", args.port), Handler
        )
    except OSError as exc:
        lab.close()
        parser.error(
            str(exc) + "; try a different --port."
        )
    server.daemon_threads = True
    atexit.register(lab.close)
    url = (
        f"http://127.0.0.1:{server.server_address[1]}"
    )
    print(
        f"UBIFS Observatory: {url}\n"
        f"Session files: {lab.workspace}\n"
        "Press Ctrl+C to stop.",
        flush=True
    )
    if not args.no_browser:
        def browse():
            try:
                webbrowser.open(url)
            except webbrowser.Error:
                pass
        threading.Timer(0.5, browse).start()
    try:
        server.serve_forever(poll_interval=0.3)
    except KeyboardInterrupt:
        print(
            "\nClosing the local lab…", flush=True
        )
    finally:
        server.server_close()
        lab.close()


if __name__ == "__main__":
    main()