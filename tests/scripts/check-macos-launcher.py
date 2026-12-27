"""Gate two launches of the same bundled player independently."""
from contextlib import contextmanager
import os
from pathlib import Path
import shlex
import shutil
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


def check_launcher(parent, launcher, player=None):
    parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, prefix='terminal handoff ') as directory:
        root = Path(directory)
        if player:
            # the CMake targets have no bundle until packaging.
            command = root / 'musikcube-launcher-test'
            shutil.copy2(launcher, command)
            (root / 'musikcore').symlink_to(player.parent, target_is_directory=True)
        else:
            command = launcher / 'Contents/MacOS/musikcube-launcher'
        with pending_launch(command, root) as first, pending_launch(command, root) as second:
            start_player(second)
            if first.poll() is not None:
                raise RuntimeError('another player released the first launcher')
            start_player(first)


if sys.argv[1] == '--terminal':
    terminal(*sys.argv[2:])
else:
    check_launcher(*map(Path, sys.argv[1:]))
