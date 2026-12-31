const assert = require('node:assert/strict');
const fs = require('node:fs');
const { join, resolve } = require('node:path');
const { test } = require('node:test');

test('a failed installation retains the previous SDK even when rollback fails', t => {
  const build = resolve(__dirname, '../../build');
  fs.mkdirSync(build, { recursive: true });
  const root = fs.mkdtempSync(join(build, 'install-'));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));

  const destination = join(root, 'sdk');
  const work = join(root, 'work');
  fs.mkdirSync(destination);
  fs.writeFileSync(join(destination, 'original'), 'old');

  /* simulate losing access to the destination after moving the old SDK aside. */
  const rename = fs.renameSync;
  let backup;
  let failRestore = false;
  t.mock.method(fs, 'renameSync', (from, to) => {
    if (from === destination) {
      backup = to;
    } else if (from !== backup || failRestore) {
      throw new Error('cannot publish');
    }
    rename(from, to);
  });

  const { installDirectory } = require('../../script/vendor-packages/unix/build-tools')(root);
  for (failRestore of [false, true]) {
    fs.mkdirSync(join(work, 'new'), { recursive: true });
    assert.throws(
      () => installDirectory(join(work, 'new'), destination, work),
      error => {
        assert.match(error.message, /cannot publish/);
        if (failRestore) {
          assert.ok(error.message.includes(backup));
        }
        return true;
      },
    );
    fs.rmSync(work, { recursive: true });

    const retained = failRestore ? backup : destination;
    assert.equal(fs.readFileSync(join(retained, 'original'), 'utf8'), 'old');
  }
});
