/* Exercise the BSD PTY launcher with a small shell fixture. These cases catch
   the socket-stdin failure and feeder hangs without building or indexing musikcube. */

const assert = require('node:assert/strict');
const { mkdirSync, mkdtempSync, writeFileSync } = require('node:fs');
const { join, resolve } = require('node:path');
const { test } = require('node:test');
const { Terminal } = require('../support/terminal');
const { withRuntime } = require('../support/artifacts');

const bsdPty = { skip: !['darwin', 'freebsd'].includes(process.platform) };

/* Keep each fake app and its terminal private so process/stream cleanup can be
   checked without using a real library, audio device, or user configuration. */
async function withTerminal(script, run) {
  const parent =
    process.env.MUSIKCUBE_TEST_ARTIFACT_ROOT ||
    resolve(__dirname, '../../../build/tui-driver-tests');
  mkdirSync(parent, { recursive: true });
  const runtime = mkdtempSync(join(parent, 'run-'));
  writeFileSync(join(runtime, 'musikcube'), '#!/bin/sh\n' + script, { mode: 0o755 });

  await withRuntime(runtime, async () => {
    const terminal = new Terminal(runtime, { ...process.env, TERM: 'xterm-256color' }, 18, 140);
    try {
      await run(terminal);
    } catch (error) {
      terminal.saveArtifacts(join(runtime, 'failure'));
      throw error;
    } finally {
      await terminal.close();
    }
  });
}

/* Keep Node's input open after the fake app exits. A plain cat | script pipeline
   can hang here, even though it accepts keystrokes and renders output correctly. */
test('BSD PTY accepts input and exits without closing Node stdin', bsdPty, async () => {
  await withTerminal(
    'printf "READY\\n"\nread value\nprintf "RECEIVED:%s\\n" "$value"\n',
    async terminal => {
      await terminal.expect('READY');
      terminal.send('hello\n');
      await terminal.expect('RECEIVED:hello');
      await terminal.expectExit();
      assert.equal(terminal.child.stdin.writableEnded, false);
    },
  );
});

/* Feeder cleanup must preserve the app's failure status; a successful shell or
   cleanup command must not make a crashing/failing UI scenario appear to pass. */
test('BSD PTY preserves the application exit status', bsdPty, async () => {
  await withTerminal('exit 7\n', async terminal => {
    await assert.rejects(terminal.expectExit(), /musikcube exited with 7/);
    assert.equal(terminal.result.code, 7);
  });
});

/* Changing only the model would hide resize failures. Ask the child itself
   for its actual PTY dimensions after the driver updates the window size. */
test('BSD PTY resize reaches the child and updates the screen model', bsdPty, async () => {
  const script = `exec "${process.execPath}" -e '
    process.stdout.once("resize", () => {
      console.log(process.stdout.rows, process.stdout.columns);
      process.stdin.pause();
    });
    process.stdin.resume();
    console.log("READY");
  '`;
  await withTerminal(script, async terminal => {
    await terminal.expect('READY');
    await assert.rejects(terminal.resize(24, 100), /resize.*condition/);
    assert.equal(terminal.screen.rows, 18);
    await terminal.resize(
      24,
      100,
      () => terminal.screen.text().includes('24 100'),
      'new child dimensions',
    );
    await terminal.expectExit();
    assert.equal(terminal.screen.rows, 24);
    assert.equal(terminal.screen.columns, 100);
  });
});

/* A failed assertion closes a still-running app. Its shell/feeder must not keep
   captured streams open and prevent the test process from finishing. */
test('BSD PTY cleanup stops a running scenario', bsdPty, async () => {
  await withTerminal('printf "READY\\n"\nread value\n', async terminal => {
    await terminal.expect('READY');
    await terminal.close();
    assert.equal(terminal.result.signal, 'SIGTERM');
  });
});

test('a transition must distinguish the destination before sending input', bsdPty, async () => {
  await withTerminal(
    'printf "READY\\n"\nread value\nprintf "DONE:%s\\n" "$value"\n',
    async terminal => {
      await terminal.expect('READY');
      await assert.rejects(terminal.press('wrong\n', 'READY'), /already visible/);
      await terminal.press('right\n', 'DONE:right');
      await terminal.expectExit();
    },
  );
});

test('a broken predicate rejects its wait and releases the listener', bsdPty, async () => {
  await withTerminal('printf "READY\\n"\nread value\n', async terminal => {
    await terminal.expect('READY');
    const check = () => {
      throw new Error('bad locator');
    };
    await assert.rejects(terminal.waitFor(check, 'match row'), /bad locator/);
    await assert.rejects(
      terminal.waitFor(async () => false, 'match row'),
      /synchronous/,
    );
    assert.equal(terminal.events.listenerCount('update'), 0);
  });
});

test('invalid destinations fail before the child receives input', bsdPty, async () => {
  await withTerminal(
    'printf "READY\\n"\nread value\nprintf "DONE:%s\\n" "$value"\n',
    async terminal => {
      await terminal.expect('READY');
      await assert.rejects(terminal.press('wrong\n', [], { absent: 'READY' }), /non-empty/);
      await assert.rejects(terminal.press('wrong\n', 'DONE', { absent: [''] }), /non-empty/);
      await terminal.press('right\n', 'DONE:right');
      await terminal.expectExit();
    },
  );
});
