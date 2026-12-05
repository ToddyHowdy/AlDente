#!/usr/bin/env python3
"""Keep one Al Dente window alive while Garfield Kart changes scenes.

The game publishes immutable capture events. This host-side supervisor owns a
short lease, runs recovery in a cancellable child process and publishes only
fully recovered captures to the viewer. No game files are modified.
"""
from __future__ import annotations

import argparse
import fcntl
import os
from pathlib import Path
import subprocess
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[1]


def atomic_text(path: Path, text: str) -> None:
    temporary = path.with_name(path.name + '.tmp')
    temporary.write_text(text, encoding='utf-8')
    temporary.replace(path)


def status(path: Path, kind: str, detail: str) -> None:
    detail = detail.replace('\n', ' ').replace('\r', ' ')
    atomic_text(path, f'{kind}\n{detail}\n')
    print(f'[session] {kind}: {detail}', flush=True)


def latest_event(directory: Path, after: int):
    """Return the latest complete event, ignoring temporary or unknown files."""
    for path in sorted(directory.glob('*.event'), reverse=True):
        if not path.stem.isascii() or not path.stem.isdecimal():
            continue
        sequence = int(path.stem)
        if sequence <= after:
            continue
        try:
            lines = path.read_text(encoding='utf-8').splitlines()
        except OSError:
            continue
        if len(lines) == 2 and lines[0] in ('loading', 'capture', 'error', 'waiting'):
            return sequence, *lines
    return None


def capture_path(exports: Path, name: str) -> Path:
    # The game publishes only a basename, never a path controlled by a packet.
    if not name or Path(name).name != name or '\\' in name or not name.endswith('.ald'):
        raise ValueError('Invalid capture name')
    path = (exports / name).resolve()
    if path.parent != exports.resolve() or '.recovered.' in name:
        raise ValueError('Capture outside export directory or already recovered')
    for suffix in ('', '.meshes.tsv', '.live'):
        if not Path(str(path) + suffix).is_file():
            raise ValueError(f'Incomplete capture: {path.name}{suffix}')
    return path


def stop_child(child: subprocess.Popen | None) -> None:
    if child is None or child.poll() is not None:
        return
    child.terminate()
    try:
        child.wait(timeout=2)
    except subprocess.TimeoutExpired:
        child.kill()
        child.wait()


def supervise(game: Path, exports: Path, viewer: Path, viewer_args: list[str], cache: Path | None) -> int:
    root = exports / '.session'
    root.mkdir(parents=True, exist_ok=True)
    request = root / 'request.txt'
    with (root / 'launcher.lock').open('a') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise RuntimeError('Another Al Dente session launcher is already running')
        token = uuid.uuid4().hex
        directory = root / token
        directory.mkdir()
        state = directory / 'viewer.txt'
        status(state, 'waiting', 'Waiting for Garfield Kart (0.0.5 bridge)')
        recovery = window = None
        seen = 0
        pending = None
        last_lease = 0.0
        last_heartbeat = None
        bridge_timed_out = False
        try:
            atomic_text(request, token + '\n')
            window = subprocess.Popen([str(viewer), '--session', str(state), *viewer_args])
            while window.poll() is None:
                now = time.monotonic()
                if now - last_lease >= 2:
                    atomic_text(request, token + '\n')
                    last_lease = now
                heartbeat = directory / 'heartbeat'
                try:
                    stamp = heartbeat.stat().st_mtime_ns
                    if stamp != last_heartbeat:
                        last_heartbeat = stamp
                        heartbeat_seen = now
                        bridge_timed_out = False
                except FileNotFoundError:
                    pass
                event = latest_event(directory, seen)
                if event is not None:
                    seen, kind, detail = event
                    stop_child(recovery)
                    recovery = pending = None
                    if kind == 'capture':
                        try:
                            base = capture_path(exports, detail)
                            pending = base.with_suffix('.recovered.ald')
                            status(state, 'loading', f'Recovering {base.stem}')
                            command = [sys.executable, str(ROOT / 'tools/recover.py'), str(game), str(base)]
                            if cache is not None:
                                command += ['--cache-dir', str(cache)]
                            recovery = subprocess.Popen(command)
                        except (OSError, ValueError) as exc:
                            status(state, 'error', str(exc))
                    else:
                        status(state, kind, detail or 'Waiting for scene')
                # A crash or game exit must not leave the old race advertised as live.
                if last_heartbeat is not None and not bridge_timed_out and now - heartbeat_seen > 90:
                    stop_child(recovery)
                    recovery = pending = None
                    status(state, 'waiting', 'Game disconnected; waiting for a new scene')
                    bridge_timed_out = True
                if recovery is not None and recovery.poll() is not None:
                    code = recovery.returncode
                    recovery = None
                    # Check again: a new scene may have arrived during recovery.
                    if latest_event(directory, seen) is None:
                        if code == 0 and pending is not None and pending.is_file():
                            status(state, 'ready', str(pending))
                        else:
                            status(state, 'error', f'Recovery failed ({code}); change scene or press F8 to retry')
                    pending = None
                time.sleep(.1)
            return window.returncode
        finally:
            stop_child(recovery)
            stop_child(window)
            # The viewer may have been terminated without running its destructor.
            try:
                for name in ('takeover.txt', 'input.txt', 'ui.rgba', 'ui.rgba.tmp', 'input.txt.tmp'):
                    (directory / name).unlink(missing_ok=True)
            except OSError:
                pass  # the bridge's short lease timeout is the fallback
            try:
                if request.read_text(encoding='utf-8').strip() == token:
                    request.unlink()
            except OSError:
                pass


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game', type=Path, help='Override Steam game detection')
    parser.add_argument('--exports', type=Path, help='Match bridge OutputFolder if customized')
    parser.add_argument('--viewer', type=Path, default=ROOT / 'build/aldente')
    parser.add_argument('--no-cache', action='store_true', help='Always rescan the original asset bundles')
    parser.add_argument('viewer_args', nargs=argparse.REMAINDER, help='Viewer options after --')
    args = parser.parse_args()
    try:
        game = (args.game or Path(subprocess.check_output([sys.executable, str(ROOT / 'tools/find_game.py')], text=True).strip())).resolve()
        exports = (args.exports or game / 'AlDenteExports').resolve()
        viewer = args.viewer.resolve()
        if not game.is_dir() or not viewer.is_file():
            raise ValueError('Game directory or built viewer not found')
        cache = None if args.no_cache else Path(os.getenv('XDG_CACHE_HOME', str(Path.home() / '.cache'))) / 'aldente/geometry'
        extra = args.viewer_args
        if extra and extra[0] == '--':
            extra = extra[1:]
        return supervise(game, exports, viewer, extra, cache)
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f'Al Dente session: {exc}', file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 130


if __name__ == '__main__':
    sys.exit(main())
