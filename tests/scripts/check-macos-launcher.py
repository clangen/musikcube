"""Gate two launches of the same bundled player independently."""
from contextlib import contextmanager
import argparse
import os
from pathlib import Path
import plistlib
import shlex
import subprocess
import sys
import tempfile


def terminal(player, *args):
    print(os.getppid(), flush=True)
    if sys.stdin.readline() == 'start\n':
        os.execl(player, player, *args)


@contextmanager
def pending_launch(command, root):
    args = [command, '-PreferredInterface', 'terminal', '-PreferredTerminal', 'custom',
            '-TerminalCommand', sys.executable, '-TerminalArguments', shlex.quote(__file__) + ' --terminal']
    with tempfile.TemporaryDirectory(dir=root) as config:
        env = dict(os.environ, XDG_CONFIG_HOME=config, TERM='xterm-256color')
        with subprocess.Popen(args, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as app:
            try:
                if app.stdout.readline().strip() != str(app.pid).encode() or app.poll() is not None:
                    raise RuntimeError('launcher exited before the terminal could start the bundled player')
                yield app
            finally:
                if app.poll() is None:
                    app.kill()
                app.stdin.close()


def start_player(app):
    app.stdin.write(b'start\n')
    app.stdin.flush()
    # quit only after the TUI has drawn its command bar.
    screen = bytearray()
    while b'quit' not in screen:
        chunk = app.stdout.read1()
        if not chunk:
            raise RuntimeError('the terminal player exited before drawing its command bar')
        screen.extend(chunk)
    if app.wait() != 0:
        raise RuntimeError('launcher failed while waiting for the player')
    app.stdin.write(b'\x04')
    app.stdin.close()
    app.stdout.read()


def check_launcher(parent, bundle, release):
    with (bundle / 'Contents/Info.plist').open('rb') as plist:
        info = plistlib.load(plist)
    identifier = 'com.musikcube.launcher' if release else 'com.musikcube.launcher.dev'
    name = 'musikcube' if release else 'musikcube-dev'
    for key, expected in [('CFBundleIdentifier', identifier), ('CFBundleName', name),
                          ('CFBundleDisplayName', name)]:
        if info.get(key) != expected:
            raise RuntimeError(f'{bundle} has {key}={info.get(key)!r}, expected {expected!r}')
    if not info.get('NSLocalNetworkUsageDescription', '').strip():
        raise RuntimeError(f'{bundle} must explain why it needs local network access')
    subprocess.run(['codesign', '--verify', '--strict', '-R', f'=identifier "{identifier}"', bundle],
                   check=True)
    executable = info['CFBundleExecutable']
    if executable != 'musikcube-launcher':
        raise RuntimeError(f'opening {bundle} starts {executable} instead of the chooser')
    command = bundle / 'Contents/MacOS' / executable
    parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, prefix='terminal handoff ') as directory:
        root = Path(directory)
        with pending_launch(command, root) as first, pending_launch(command, root) as second:
            start_player(second)
            if first.poll() is not None:
                raise RuntimeError('another player released the first launcher')
            start_player(first)


if sys.argv[1:2] == ['--terminal']:
    terminal(*sys.argv[2:])
else:
    parser = argparse.ArgumentParser()
    parser.add_argument('parent', type=Path)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('--release', action='store_true')
    check_launcher(**vars(parser.parse_args()))
