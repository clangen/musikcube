/* Observe every PTY update during an edit, including the frame before its
metadata reply. Settled-screen checks alone cannot detect disappearing rows. */
const { END } = require('./library');

async function checkReorderContinuity(terminal, firstTrack, secondTrack, label) {
  terminal.send(END);
  for (const [key, first, second] of [
    ['\x1b[1;5A', secondTrack, firstTrack],
    ['\x1b[1;5B', firstTrack, secondTrack],
  ]) {
    const missing = [];
    const observe = () => {
      const text = terminal.screen.text();
      /* ncurses writes can arrive in pieces while rows move or the playlist's
      modified banner changes its geometry. reject loading/skeleton frames,
      rather than treating a partial terminal write as a settled screen. */
      const loaded = text
        .split('\n')
        .filter(line => line.includes(firstTrack) || line.includes(secondTrack));
      if (!loaded.length || /│\s+--\s+/.test(text)) missing.push(text);
    };
    terminal.events.on('update', observe);
    try {
      terminal.send(key);
      await terminal.waitFor(() => {
        const text = terminal.screen.text();
        return text.includes(first) && text.indexOf(first) < text.indexOf(second);
      }, `${label} reordered rows`);
    } finally {
      terminal.events.off('update', observe);
    }
    if (missing.length)
      throw new Error(
        `${label} reorder cleared loaded rows before metadata arrived:\n` + missing[0],
      );
  }
}

module.exports = { checkReorderContinuity };
