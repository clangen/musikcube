async function clickLabel(terminal, label) {
  await terminal.expect(label);
  const rows = terminal.screen.text().split('\n');
  const y = rows.findIndex(row => row.includes(label));
  /* a wide connection name before the label occupies two cells per character. */
  const x = terminal.screen.cells[y].findIndex((cell, i, cells) =>
    cell && label.startsWith(cell) && cells.slice(i).join('').startsWith(label));
  const click = '\x1b[<0;' + (x + 1) + ';' + (y + 1);
  terminal.send(click + 'M' + click + 'm');
}

/* a terminal write can stop after the key or value. require both borders
and count from the dialog title so partially drawn neighbors cannot shift the index. */
function advancedSetting(screen, key) {
  const rows = screen.text().split('\n');
  const heading = /│ +advanced settings +│/;
  const title = rows.findIndex(row => heading.test(row));
  if (title < 0) return;
  const frame = rows[title].match(heading);
  const left = frame.index;
  const right = left + frame[0].length - 1;
  const first = title + 2;
  for (let y = first; y < rows.length; ++y) {
    if (rows[y][left] !== '│' || rows[y][right] !== '│') continue;
    const text = rows[y].slice(left + 1, right).trimStart();
    if (text.startsWith(key + ' ')) {
      return { index: y - first, value: text.slice(key.length).trim() };
    }
  }
}

module.exports = { advancedSetting, clickLabel };
