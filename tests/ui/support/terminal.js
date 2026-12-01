/* Reusable TUI driver. Owns the pseudo-terminal process, sends keystrokes, and
   waits for screen or exit conditions. Feeds app output into Screen and keeps
   a raw transcript tail so scenario failures can be diagnosed. */

const { spawn, execFile } = require('node:child_process');
const { EventEmitter } = require('node:events');
const fs = require('node:fs');
const { join } = require('node:path');
const { Screen } = require('./screen');
const { windowsProcessStats } = require('./benchmark');

/* macOS script accepts ordinary pipes but rejects Node's socket-backed stdin.
   Bash process substitution gives it a real pipe through cat. Stop that feeder
   when script exits so Node can observe closure while its input is still open. */
const MACOS_LAUNCHER = [
  'exec 3<&0', /* Keep Node's original stdin open as descriptor 3. */
  'exec 4< <(exec cat <&3)', /* Start cat reading descriptor 3; open its real pipe output as descriptor 4. */
  'feeder=$!', /* Save the background cat process ID so cleanup can stop it. */
  /* On shell exit, stop and reap cat. Ignore errors if it has already exited. */
  'trap \'kill "$feeder" 2>/dev/null; wait "$feeder" 2>/dev/null\' EXIT',
  /* Run argument 1 in a PTY, reading from descriptor 4. -q hides status banners,
     -F flushes output immediately, and /dev/null discards the session recording. */
  '/usr/bin/script -qF /dev/null /bin/sh -c "$1" <&4',
  'exit $?', /* Return script's exit status; cleaning up cat must not replace it. */
].join('\n'); /* Pass the statements to bash -c as separate shell commands. */

class Terminal {
  /* Launch musikcube in a sized PTY and feed stdout into an incrementally updated screen model. */
  constructor(runtime, env, rows, columns, { windowsHost } = {}) {
    this.screen = new Screen(rows, columns);
    this.events = new EventEmitter();
    this.transcript = Buffer.alloc(0);
    this.pidFile = join(runtime, '.tui-pid');
    this.ttyFile = join(runtime, '.tui-tty');
    this.isProcessGroup = process.platform === 'darwin';
    this.isConpty = process.platform === 'win32';

    /* Keep stdin open for keystrokes and return the PTY child's exit status. */
    const command = `stty rows ${rows} cols ${columns} && tty > .tui-tty && echo $$ > .tui-pid && exec ./musikcube`;
    if (this.isConpty && !windowsHost) throw new Error('A Windows ConPTY launcher is required.');
    const args = this.isConpty ? [join(runtime, 'musikcube-cmd.exe'), String(columns), String(rows)]
      : process.platform === 'darwin'
      ? ['-c', MACOS_LAUNCHER, 'musikcube-tui', command]
      : process.platform === 'freebsd'
      ? ['-q', '/dev/null', '/bin/sh', '-c', command]
      : ['--quiet', '--flush', '--return', '--command', command, '/dev/null'];
    const host = this.isConpty ? windowsHost : process.platform === 'darwin' ? '/bin/bash' : 'script';
    this.child = spawn(host, args, {
      cwd: runtime,
      env: { ...env, SHELL: '/bin/sh' },
      detached: this.isProcessGroup,
      windowsHide: this.isConpty,
    });

    this.child.stdout.on('data', data => {
      this.capture(data);
      this.screen.feed(data);
      this.events.emit('update');
    });

    /* Diagnostics belong in the transcript, not the rendered cell grid:
       stderr may contain launcher/library messages rather than terminal output. */
    this.child.stderr.on('data', data => this.capture(data));
    this.child.on('error', error => this.fail(error));
    this.child.stdin.on('error', error => this.fail(error));

    /* Wait for close rather than exit so the final PTY output has been consumed
       before a scenario checks the exit status or releases its runtime. */
    this.closed = new Promise(resolve => {
      this.child.once('close', (code, signal) => {
        this.result = { code, signal };
        resolve();
        this.events.emit('update');
      });
    });
  }

  /* Retain a bounded raw output tail for diagnosing terminal parsing or scenario failures. */
  capture(data) {
    this.transcript = Buffer.concat([this.transcript, data]).subarray(-4000);
  }

  /* Publish asynchronous process or pipe errors to any pending screen/exit expectation. */
  fail(error) {
    this.error = error;
    this.events.emit('update');
  }

  /* Write raw keystrokes to the PTY child without bypassing the app's real input handling. */
  send(keys) {
    if (this.isConpty) {
      const data = Buffer.from(keys);
      this.child.stdin.write(Buffer.concat([this.conptyCommand('k', data.length, 0), data]));
    } else {
      this.child.stdin.write(keys);
    }
  }

  conptyCommand(kind, first, second) {
    const header = Buffer.alloc(5);
    header.write(kind);
    header.writeUInt16LE(first, 1);
    header.writeUInt16LE(second, 3);
    return header;
  }

  /* Resize the actual PTY, not just the grid. The kernel's window-size change
     notifies the app through its normal SIGWINCH/curses resize handling. */
  async resize(rows, columns) {
    this.screen.resize(rows, columns);
    if (this.isConpty) {
      await new Promise((resolve, reject) => {
        this.child.stdin.write(this.conptyCommand('r', columns, rows), error => error ? reject(error) : resolve());
      });
      return;
    }
    const tty = fs.readFileSync(this.ttyFile, 'utf8').trim();
    const deviceFlag = ['darwin', 'freebsd'].includes(process.platform) ? '-f' : '-F';
    await new Promise((resolve, reject) => {
      execFile('stty', [deviceFlag, tty, 'rows', String(rows), 'cols', String(columns)], error => {
        if (error) {
          reject(error);
        } else {
          resolve();
        }
      });
    });
  }

  /* Save the rendered screen and raw output together so a failure can be
     diagnosed even when a caller did not request optional screenshots. */
  saveArtifacts(directory) {
    fs.mkdirSync(directory, { recursive: true });
    fs.writeFileSync(join(directory, 'screen.txt'), this.screen.text());
    fs.writeFileSync(join(directory, 'screen.svg'), this.screen.svg());
    fs.writeFileSync(join(directory, 'terminal.log'), this.transcript);
  }

  /* Sample the app process itself, excluding the terminal launcher. */
  processStats() {
    if (this.isConpty) return windowsProcessStats(Number(fs.readFileSync(this.pidFile, 'utf8').trim()));
    if (process.platform !== 'linux') return undefined;

    const pid = fs.readFileSync(this.pidFile, 'utf8').trim();
    const status = fs.readFileSync(`/proc/${pid}/status`, 'utf8');
    const peak = status.match(/^VmHWM:\s+(\d+) kB$/m);
    if (!peak) throw new Error('Could not measure peak resident memory');

    /* The command field may contain spaces or parentheses. Fields 14 and 15 follow it. */
    const stat = fs.readFileSync(`/proc/${pid}/stat`, 'utf8');
    const fields = stat.slice(stat.lastIndexOf(')') + 2).trim().split(/\s+/);
    const userTicks = Number(fields[14 - 3]);
    const systemTicks = Number(fields[15 - 3]);
    if (!Number.isSafeInteger(userTicks) || !Number.isSafeInteger(systemTicks)) {
      throw new Error('Could not measure process CPU time');
    }

    return { peakRssKiB: Number(peak[1]), cpuTicks: userTicks + systemTicks };
  }

  /* Wait for required visible text and optional disappearance of text from the previous state. */
  expect(text, { absent, timeoutMs = 10000 } = {}) {
    return this.waitFor(() => {
      const screen = this.screen.text();
      return screen.includes(text) && (!absent || !screen.includes(absent));
    }, `screen text ${JSON.stringify(text)}${absent ? ` with ${JSON.stringify(absent)} absent` : ''}`, timeoutMs);
  }

  /* Wait for process closure and require a clean exit rather than treating any termination as success. */
  async expectExit() {
    await this.waitFor(() => this.result, 'musikcube to exit');
    if (this.result.code !== 0) {
      throw new Error(`musikcube exited with ${this.result.signal || this.result.code}`);
    }
  }

  /* observe updates until readiness, exit, or a bounded deadline. cold macOS
  plugin loading can need more time than an ordinary keystroke/repaint. */
  waitFor(predicate, description, timeoutMs = 10000) {
    return new Promise((resolve, reject) => {
      /* Every completion path removes its listener/timer; leaking either can
         make a later scenario observe stale state or keep Node alive. */
      const finish = error => {
        clearTimeout(timer);
        this.events.off('update', check);
        if (error) reject(error);
        else resolve();
      };

      /* Check on output/process changes so failures terminate promptly instead
         of waiting out every screen deadline after the app has already exited. */
      const check = () => {
        if (this.error) finish(this.error);
        else if (predicate()) finish();
        else if (this.result) finish(new Error(`musikcube exited while waiting for ${description}`));
      };

      const timer = setTimeout(() => finish(new Error(`Timed out waiting for ${description}`)), timeoutMs);
      this.events.on('update', check);

      /* Check after subscribing: readiness may already be visible, and a
         producer update between subscription and this call must not be lost. */
      check();
    });
  }

  /* Terminate a still-running launcher and await stream closure before releasing scenario resources. */
  async close() {
    if (!this.result) {
      /* A failed scenario must stop the shell, feeder, and script together;
         leaving a feeder alive would keep Node's captured streams open. */
      try {
        if (this.isProcessGroup) process.kill(-this.child.pid, 'SIGTERM');
        else this.child.kill();
      } catch (error) {
        if (error.code !== 'ESRCH') throw error;
      }
    }

    await this.closed;
  }
}

module.exports = { Terminal };
