/* deterministic tagged silence exercises the real indexer, decoder and artwork
paths without depending on the user's collection or producing audible sound. */
const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const { build } = require('./paths');
const root = path.join(build, 'fixtures/library');
fs.mkdirSync(root, { recursive: true });
/* embedded art exercises the actual server thumbnail boundary, rather than only
mocking an image decode or relying on covers in the user's collection. */
const version = path.join(root, '.fixture-artwork-v2');
const refresh = !fs.existsSync(version);
const cover = path.join(root, 'fixture-cover.png');
if (!fs.existsSync(cover)) {
  const result = spawnSync(
    'ffmpeg',
    [
      '-hide_banner',
      '-loglevel',
      'error',
      '-f',
      'lavfi',
      '-i',
      'color=c=0xb8bb26:s=64x64',
      '-frames:v',
      '1',
      '-update',
      '1',
      '-y',
      cover,
    ],
    { encoding: 'utf8' },
  );
  if (result.status !== 0) {
    throw new Error(result.stderr || 'ffmpeg could not create the fixture cover');
  }
}
for (let artist = 1; artist <= 3; ++artist) {
  for (let album = 1; album <= 3; ++album) {
    for (let track = 1; track <= 8; ++track) {
      const artistName = `Artist ${String(artist).padStart(3, '0')}`;
      const albumName = `${artistName} - Album ${String(album).padStart(2, '0')}`;
      const title = `${albumName} - Track ${String(track).padStart(2, '0')}`;
      const file = path.join(root, `${artist}-${album}-${track}.flac`);
      if (!refresh && fs.existsSync(file)) {
        continue;
      }
      const result = spawnSync(
        'ffmpeg',
        [
          '-hide_banner',
          '-loglevel',
          'error',
          '-f',
          'lavfi',
          '-i',
          'anullsrc=r=48000:cl=stereo',
          '-i',
          cover,
          '-t',
          '12',
          '-map',
          '0:a',
          '-map',
          '1:v',
          '-c:a',
          'flac',
          '-c:v',
          'png',
          '-disposition:v',
          'attached_pic',
          '-metadata:s:v',
          'title=Album cover',
          '-metadata:s:v',
          'comment=Cover (front)',
          '-metadata',
          `title=${title}`,
          '-metadata',
          `artist=${artistName}`,
          '-metadata',
          `album_artist=${artistName}`,
          '-metadata',
          `album=${albumName}`,
          '-metadata',
          `genre=${['Ambient', 'Electronic', 'Jazz'][artist - 1]}`,
          '-metadata',
          `track=${track}`,
          '-y',
          file,
        ],
        { encoding: 'utf8' },
      );
      if (result.status !== 0) {
        throw new Error(result.stderr || 'ffmpeg could not create the fixture');
      }
    }
  }
}
fs.writeFileSync(version, '1\n');
console.log(root);
