/* Reusable TUI driver. Owns the pseudo-terminal process, sends keystrokes, and
   waits for screen or exit conditions. Feeds app output into Screen and keeps
   a raw transcript tail so scenario failures can be diagnosed. */

const { spawn, execFile } = require('node:child_process');
const { EventEmitter } = require('node:events');
const fs = require('node:fs');
const { join } = require('node:path');
const { Screen } = require('./screen');
const { windowsProcessStats } = require('./benchmark');

const usesBsdScript = ['darwin', 'freebsd'].includes(process.platform);

/* BSD script accepts ordinary pipes but rejects Node's socket-backed stdin.
   Bash process substitution gives it a real pipe through cat. Stop that feeder
   when script exits so Node can observe closure while its input is still open. */
const BSD_LAUNCHER = [
  'exec 3<&0' /* Keep Node's original stdin open as descriptor 3. */,
  'exec 4< <(exec cat <&3)' /* Start cat reading descriptor 3; open its real pipe output as descriptor 4. */,
  'feeder=$!' /* Save the background cat process ID so cleanup can stop it. */,
  /* On shell exit, stop and reap cat. Ignore errors if it has already exited. */
  'trap \'kill "$feeder" 2>/dev/null; wait "$feeder" 2>/dev/null\' EXIT',
  /* Run argument 1 in a PTY, reading from descriptor 4. -q hides status banners,
     -F flushes output immediately, and /dev/null discards the session recording. */
  '/usr/bin/script -qF /dev/null /bin/sh -c "$1" <&4',
  'exit $?' /* Return script's exit status; cleaning up cat must not replace it. */,
].join('\n'); /* Pass the statements to bash -c as separate shell commands. */

class Terminal {
  #updates = 0;
  #checkpoint;

  /* Launch musikcube in a sized PTY and feed stdout into an incrementally updated screen model. */
  constructor(runtime, env, rows, columns, { windowsHost } = {}) {
    this.screen = new Screen(rows, columns);
    this.events = new EventEmitter();
    this.transcript = Buffer.alloc(0);
    this.pidFile = join(runtime, '.tui-pid');
    this.ttyFile = join(runtime, '.tui-tty');
    this.isConpty = process.platform === 'win32';

    /* Keep stdin open for keystrokes and return the PTY child's exit status. */
    const command = `stty rows ${rows} cols ${columns} && tty > .tui-tty && echo $$ > .tui-pid && exec ./musikcube`;
    if (this.isConpty && !windowsHost) throw new Error('A Windows ConPTY launcher is required.');
    const args = this.isConpty
      ? [join(runtime, 'musikcube-cmd.exe'), String(columns), String(rows)]
      : usesBsdScript
        ? ['-c', BSD_LAUNCHER, 'musikcube-tui', command]
        : ['--quiet', '--flush', '--return', '--command', command, '/dev/null'];
    const host = this.isConpty ? windowsHost : usesBsdScript ? 'bash' : 'script';
    this.child = spawn(host, args, {
      cwd: runtime,
      env: { ...env, SHELL: '/bin/sh' },
      detached: usesBsdScript,
      windowsHide: this.isConpty,
    });

    if (process.env.CI && this.child.pid) {
      this.#checkpoint = join(runtime, `waiting-${this.child.pid}.txt`);
    }

    this.child.stdout.on('data', data => {
      this.capture(data);
      this.screen.feed(data, () => {
        ++this.#updates;
        this.events.emit('update');
      });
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
    if (this.error) throw this.error;
    if (this.result) throw new Error('Cannot send input after musikcube exited');
    if (this.isConpty) {
      const data = Buffer.from(keys);
      this.child.stdin.write(Buffer.concat([this.conptyCommand('k', data.length, 0), data]));
    } else {
      this.child.stdin.write(keys);
    }
  }

  async click(label, { center = false } = {}) {
    await this.expect(label);
    /* string offsets count UTF-16 units. the PTY counts columns, including
    both cells of a wide glyph and only one for a combined character. */
    for (const [y, row] of this.screen.cells.entries()) {
      const start = row.findIndex(
        (cell, x) => cell && label.startsWith(cell) && row.slice(x).join('').startsWith(label),
      );
      if (start < 0) continue;
      let x = start;
      if (center) {
        let length = 0;
        while (length < label.length) length += row[x++].length;
        if (row[x] === '') ++x;
        x = start + Math.floor((x - start) / 2);
      }
      /* queue press and release together so the next click is independent. */
      const click = `\x1b[<0;${x + 1};${y + 1}`;
      this.send(click + 'M' + click + 'm');
      return;
    }
    throw new Error('Click target disappeared: ' + label);
  }

  conptyCommand(kind, first, second) {
    const header = Buffer.alloc(5);
    header.write(kind);
    header.writeUInt16LE(first, 1);
    header.writeUInt16LE(second, 3);
    return header;
  }

  /* stty and ConPTY acknowledge the request before the app repaints.
  require output and a landmark at its new position, even if resizing
  the model alone would have left matching text on screen. */
  async resize(rows, columns, ready, description) {
    if (typeof ready !== 'function' || !description) {
      throw new TypeError('resize requires a visible condition and description');
    }
    const previous = this.#updates;
    const changed = rows !== this.screen.rows || columns !== this.screen.columns;
    if (changed) await this.#resizePty(rows, columns);
    await this.waitFor(
      () => (!changed || this.#updates !== previous) && ready(),
      `${columns}x${rows} ${description}`,
    );
  }

  async #resizePty(rows, columns) {
    this.screen.resize(rows, columns);
    if (this.isConpty) {
      await new Promise((resolve, reject) => {
        this.child.stdin.write(this.conptyCommand('r', columns, rows), error =>
          error ? reject(error) : resolve(),
        );
      });
      return;
    }
    const tty = fs.readFileSync(this.ttyFile, 'utf8').trim();
    const deviceFlag = usesBsdScript ? '-f' : '-F';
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
    if (this.isConpty)
      return windowsProcessStats(Number(fs.readFileSync(this.pidFile, 'utf8').trim()));
    if (process.platform !== 'linux') return undefined;

    const pid = fs.readFileSync(this.pidFile, 'utf8').trim();
    const status = fs.readFileSync(`/proc/${pid}/status`, 'utf8');
    const peak = status.match(/^VmHWM:\s+(\d+) kB$/m);
    if (!peak) throw new Error('Could not measure peak resident memory');

    /* The command field may contain spaces or parentheses. Fields 14 and 15 follow it. */
    const stat = fs.readFileSync(`/proc/${pid}/stat`, 'utf8');
    const fields = stat
      .slice(stat.lastIndexOf(')') + 2)
      .trim()
      .split(/\s+/);
    const userTicks = Number(fields[14 - 3]);
    const systemTicks = Number(fields[15 - 3]);
    if (!Number.isSafeInteger(userTicks) || !Number.isSafeInteger(systemTicks)) {
      throw new Error('Could not measure process CPU time');
    }

    return { peakRssKiB: Number(peak[1]), cpuTicks: userTicks + systemTicks };
  }

  /* observing existing state is useful at startup and after a restart. */
  expect(text, { absent } = {}) {
    return this.waitFor(...this.#textCondition(text, absent));
  }

  /* a key needs a destination the current screen cannot satisfy. include
  a disappearing title when two dialogs share the same shortcuts. */
  async press(keys, text, { absent } = {}) {
    const [ready, description] = this.#textCondition(text, absent);
    if (ready()) throw new Error(`Destination already visible before input: ${description}`);
    this.send(keys);
    await this.waitFor(ready, description);
  }

  #textCondition(text, absent) {
    const required = Array.isArray(text) ? text : [text];
    const excluded = absent === undefined ? [] : Array.isArray(absent) ? absent : [absent];
    if (
      !required.length ||
      [...required, ...excluded].some(value => typeof value !== 'string' || !value.length)
    ) {
      throw new TypeError(
        'Expected at least one destination and non-empty strings for all screen labels',
      );
    }
    return [
      () => {
        const screen = this.screen.text();
        return (
          required.every(value => screen.includes(value)) &&
          !excluded.some(value => screen.includes(value))
        );
      },
      `screen text ${JSON.stringify(text)}${absent ? ` with ${JSON.stringify(absent)} absent` : ''}`,
    ];
  }

  /* Wait for process closure and require a clean exit rather than treating any termination as success. */
  async expectExit() {
    await this.waitFor(() => this.result, 'musikcube to exit');
    if (this.result.code !== 0) {
      throw new Error(`musikcube exited with ${this.result.signal || this.result.code}`);
    }
  }

  /* CTest bounds a hung process. a slow repaint or library query has
  no separate deadline. check again only when output or process state changes. */
  waitFor(predicate, description) {
    return new Promise((resolve, reject) => {
      let reported = false;
      const finish = error => {
        this.events.off('update', check);
        if (error) reject(error);
        else resolve();
      };
      const check = () => {
        try {
          if (this.error) return finish(this.error);
          const match = predicate();
          /* an async predicate returns a truthy promise even when the
          control is missing. never let that advance the scenario. */
          if (typeof match?.then === 'function') {
            throw new TypeError('Screen predicates must be synchronous: ' + description);
          }
          if (match) finish();
          else if (this.result)
            finish(new Error(`musikcube exited while waiting for ${description}`));
          else if (this.#checkpoint) {
            /* a CTest kill skips the failure handler. keep the last unmatched
            screen with its condition, including the peer in two-client tests. */
            if (!reported) {
              console.log('Waiting for ' + description);
              reported = true;
            }
            fs.writeFileSync(this.#checkpoint, `${description}\n${this.screen.text()}\n`);
          }
        } catch (error) {
          finish(error);
        }
      };

      this.events.on('update', check);
      check();
    });
  }

  /* Terminate a still-running launcher and await stream closure before releasing scenario resources. */
  async close() {
    if (!this.result) {
      /* A failed scenario must stop the shell, feeder, and script together;
         leaving a feeder alive would keep Node's captured streams open. */
      try {
        if (usesBsdScript) process.kill(-this.child.pid, 'SIGTERM');
        else this.child.kill();
      } catch (error) {
        if (error.code !== 'ESRCH') throw error;
      }
    }

    await this.closed;
  }
}

module.exports = { Terminal };
