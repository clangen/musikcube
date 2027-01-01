from contextlib import ExitStack, contextmanager
import json
import math
import os
from pathlib import Path
import secrets
import shutil
import socket
import struct
import subprocess
import sys
import tempfile

def server_ports():
    with socket.socket() as listener, socket.socket() as audio:
        listener.bind(('127.0.0.1', 0))
        port = listener.getsockname()[1]
        audio.bind(('127.0.0.1', 0))
        audio_port = audio.getsockname()[1]
        return port, audio_port

@contextmanager
def server(executable, plugins, directory, music=None, endpoint=None):
    settings = directory / 'musikcube'
    settings.mkdir(parents=True, exist_ok=True)
    if endpoint:
        port, password, audio_port = endpoint
    else:
        port, audio_port = server_ports()
        password = secrets.token_hex(16)
    (settings / 'plugin_remoteserver.json').write_text(json.dumps({
        'websocket_server_enabled': True, 'websocket_server_port': port,
        'http_server_enabled': bool(music), 'http_server_port': audio_port,
        'use_ipv6': False, 'password': password
    }))
    args = [str(executable), '--serve', str(plugins)]
    # a restarted server reuses the library and playlists from its first run.
    if music and not endpoint:
        args.append(str(music))
    child = subprocess.Popen(args,
                             env={**os.environ, 'XDG_CONFIG_HOME': str(directory)},
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    try:
        if child.stdout.readline() != b'ready\n':
            raise RuntimeError('AppKit test server failed to start')
        yield port, password, audio_port
    finally:
        child.stdin.close()
        try:
            if child.wait(timeout=5):
                raise RuntimeError('AppKit test server failed')
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait()
            raise

def expect(client, marker):
    if client.stdout.readline() != marker:
        raise RuntimeError(f'AppKit did not report {marker!r}')

def chunk(tag, data):
    return tag + struct.pack('<I', len(data)) + data + bytes(len(data) % 2)

with tempfile.TemporaryDirectory(prefix='musikcube-appkit-') as root:
    music = Path(root) / 'Music'
    music.mkdir()
    tone = b''.join(struct.pack('<h', int(24000 * math.sin(2 * math.pi * 440 * n / 8000))) for n in range(8 * 8000))
    for i in range(150):
        tags = [(b'INAM', f'Song {i:03}'), (b'IART', f'Artist {i:03}'),
                (b'IPRD', f'Album {i // 10}'), (b'IGNR', f'Genre {i % 20:02}')]
        if i == 0:
            tags = tags[:1]  # title only, with no genre, artist or album
        info = b'INFO' + b''.join(chunk(key, value.encode() + b'\0') for key, value in tags)
        fmt = struct.pack('<HHIIHH', 1, 1, 8000, 16000, 2, 16)
        wav = b'WAVE' + chunk(b'fmt ', fmt) + chunk(b'LIST', info) + chunk(b'data', tone if i == 123 else bytes(1600))
        (music / f'{i:03}.wav').write_bytes(chunk(b'RIFF', wav))
    # the server settings test briefly enables both local listeners.
    settings = Path(root) / 'musikcube'
    settings.mkdir()
    # enable queue restoration from AppKit before the two relaunch checks.
    preferences = settings / 'settings.json'
    preferences.write_text(json.dumps({'SaveSessionOnExit': False, 'ResumePlaybackOnStartup': False}))
    shared = settings / 'libraries.json'
    shared.write_text(json.dumps({
        'servers': [dict(id=1, name='127.0.0.1', host='127.0.0.1', metadata_port=1, password='test-only')],
        'tabs': [0], 'selected': 0,
    }))
    port, audio_port = server_ports()
    (settings / 'plugin_remoteserver.json').write_text(json.dumps({
        'websocket_server_enabled': False, 'websocket_server_port': port,
        'http_server_enabled': False, 'http_server_port': audio_port,
        'use_ipv6': False, 'password': 'example'
    }))
    built = Path(sys.argv[1]).resolve()
    executable = Path(root) / built.name
    shutil.copy2(built, executable)
    (Path(root) / 'resources').symlink_to(built.parent / 'resources')
    plugins = Path(root) / 'musikcore' / 'plugins'
    plugins.mkdir(parents=True)
    for name in ('nullout', 'ffmpegdecoder', 'taglibreader', 'supereqdsp', 'gmedecoder',
                 'openmptdecoder', 'httpdatastream', 'stockencoders', 'projectm', 'server'):
        filename = f'lib{name}.dylib'
        (plugins / filename).symlink_to(built.parent / 'musikcore' / 'plugins' / filename)
    for name in ('musikcube-projectm', 'projectM'):
        (plugins / name).symlink_to(built.parent / 'musikcore' / 'plugins' / name)
    if sys.argv[2:] == ['--scan-batches']:
        info = b'INFO' + chunk(b'INAM', b'Retagged\0')
        wav = b'WAVE' + chunk(b'fmt ', fmt) + chunk(b'LIST', info) + chunk(b'data', tone)
        (Path(root) / 'replacement.wav').write_bytes(chunk(b'RIFF', wav))
        for i in range(4):
            batch = Path(root) / f'batch{i}'
            batch.mkdir()
            # each small batch adds a distinct genre, artist and album.
            tags = [(b'INAM', 'New track'), (b'IART', 'New artist'), (b'IPRD', 'New album'), (b'IGNR', 'New genre')]
            info = b'INFO' + b''.join(chunk(key, f'{value} {i}'.encode() + b'\0') for key, value in tags)
            wav = b'WAVE' + chunk(b'fmt ', fmt) + chunk(b'LIST', info) + chunk(b'data', bytes(1600))
            (batch / 'new.wav').write_bytes(chunk(b'RIFF', wav))
        env = {**os.environ, 'XDG_CONFIG_HOME': root}
        env.pop('MUSIKCUBE_GUI_CONFIG', None)
        subprocess.run([str(executable), '--scan-batches'], env=env, check=True, timeout=10)
        sys.exit(0)

    studio_dir = Path(root) / 'studio'
    with ExitStack() as servers:
        home_dir = Path(root) / 'home'
        home = servers.enter_context(server(executable, plugins, home_dir, music))
        with server(executable, plugins, studio_dir) as studio:
            env = {
                **os.environ, 'XDG_CONFIG_HOME': root,
                'APPKIT_TEST_STUDIO_PORT': str(studio[0]), 'APPKIT_TEST_STUDIO_PASSWORD': studio[1],
                'APPKIT_TEST_HOME_PORT': str(home[0]), 'APPKIT_TEST_HOME_PASSWORD': home[1],
                'APPKIT_TEST_HOME_AUDIO_PORT': str(home[2]),
            }
            env.pop('MUSIKCUBE_GUI_CONFIG', None)
            subprocess.run([str(executable), str(music)], env=env, check=True, timeout=50)
        ui = json.loads((settings / 'appkit.json').read_text())
        libraries = json.loads(shared.read_text())
        if not ui.get('TabsAtBottom') or not ui.get('WindowFrame') or not ui.get('TrackColumns'):
            raise RuntimeError('AppKit did not save its layout in the active profile')
        if 'Connections' in ui or shared.stat().st_mode & 0o077:
            raise RuntimeError('Connection settings must stay in the private library settings file')
        if not any(s['id'] == libraries['selected'] and s['name'] == 'Office' for s in libraries['servers']):
            raise RuntimeError('The shared library settings lost the selected remote tab')
        # egui can resolve a daemon from its plugin settings. AppKit should leave that tab alone.
        daemon = dict(id=77, name='Daemon', host='', password='', tls=False, allow_untrusted=False,
                      connect_local=True, control_playback_on_server=True, metadata_port=7905,
                      audio_port=7906, streaming='Original', encoder='Mp3', bitrate=128)
        libraries['servers'].append(daemon)
        libraries['tabs'].insert(1, daemon['id'])
        shared.write_text(json.dumps(libraries))
        saved = json.loads(preferences.read_text())
        if saved.get('SaveSessionOnExit') is not True or saved.get('ResumePlaybackOnStartup') is not False:
            raise RuntimeError('AppKit did not persist the selected queue settings')
        cache = Path(root) / 'home' / 'musikcube' / 'cache' / 'transcoder'
        # simulate an upgrade, then ensure the next launch prefers the new profile.
        current = settings / 'appkit.json'
        previous = settings / 'carbon.json'
        ui['CarbonZoomStep'] = ui.pop('ZoomStep')
        previous.write_text(json.dumps(ui))
        current.unlink()

        # Start with Office unavailable. Bring it back only after the client
        # has drawn the offline tab, both selected and in the background.
        for mode in ('--restore-remote', '--restore-local'):
            if mode == '--restore-local':
                servers.close()
            with subprocess.Popen([str(executable), mode], env=env, stdout=subprocess.PIPE) as client:
                try:
                    expect(client, b'offline\n')
                    with server(executable, plugins, studio_dir, endpoint=studio):
                        if mode == '--restore-local':
                            servers.enter_context(server(executable, plugins, home_dir, music, home))
                            expect(client, b'mixed\n')
                            servers.close()
                            expect(client, b'disconnected\n')
                            servers.enter_context(server(executable, plugins, home_dir, music, home))
                        if client.wait(timeout=15):
                            raise RuntimeError(f'AppKit {mode} failed')
                finally:
                    if client.poll() is None:
                        client.kill()
            migrated = json.loads(current.read_text())
            if 'CarbonZoomStep' in migrated or migrated.get('ZoomStep') != ui['CarbonZoomStep']:
                raise RuntimeError('AppKit lost the saved zoom level during migration')
            if mode == '--restore-remote':
                if json.loads(previous.read_text()) != ui:
                    raise RuntimeError('Migration modified the old profile')
                previous.write_text(json.dumps({'CarbonZoomStep': 2}))
            if mode == '--restore-remote' and any(cache.glob('*')):
                raise RuntimeError('Automatic mode should stream recognized WAV files directly')
        if not any(path.stat().st_size for path in cache.glob('*-128.flac')):
            raise RuntimeError('Home did not transcode the WAV fixture using the requested FLAC profile')
        restored = json.loads(shared.read_text())
        if daemon not in restored['servers'] or daemon['id'] not in restored['tabs']:
            raise RuntimeError('Editing shared connections dropped the egui local daemon')

        # Both local libraries use the same music directory. Only the new tab should scan it.
        directory = next((settings / 'libraries').glob('*/musik.db')).parent
        restored['locals'] = [dict(id=78, name='Concerts', directory=str(directory))]
        restored.update(tabs=[0, 78], selected=0)
        shared.write_text(json.dumps(restored))
        shutil.copyfile(music / '001.wav', music / '150.wav')
        subprocess.run([str(executable), '--restore-scans'], env=env, check=True, timeout=10)
