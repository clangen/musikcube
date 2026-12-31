function retryDownload(download) {
  const delays = [5, 10, 30];
  const timer = new Int32Array(new SharedArrayBuffer(4));

  for (let attempt = 0; ; attempt++) {
    try {
      return download();
    } catch (error) {
      if (attempt === delays.length) throw error;
      const seconds = delays[attempt];
      console.warn(`Download failed. Retrying in ${seconds}s (${attempt + 1}/${delays.length}).`);
      Atomics.wait(timer, 0, 0, seconds * 1000);
    }
  }
}

module.exports = retryDownload;
