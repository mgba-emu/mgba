const labels = { hevc: 'HEVC', h264: 'H.264', png: 'PNG' };
const firstFrameTimeout = 5000;

async function decodePng(bytes) {
  const blob = new Blob([bytes], { type: 'image/png' });
  if (globalThis.createImageBitmap) {
    try { return await createImageBitmap(blob); } catch {} // Older WebKit may only decode via Image.
  }
  const url = URL.createObjectURL(blob);
  try {
    const image = new Image();
    image.src = url;
    await image.decode();
    return image;
  } finally {
    URL.revokeObjectURL(url);
  }
}

export function createMobilePlayback({ send, paint, update, loadPng = decodePng,
  VideoDecoder = globalThis.isSecureContext ? globalThis.VideoDecoder : undefined,
  EncodedVideoChunk = globalThis.EncodedVideoChunk, timeout = firstFrameTimeout }) {
  let stream;
  let revision = 0;
  let selection = 0;
  let hevcSupport;

  function describe() {
    if (!stream) return { label: 'Video', detail: '', error: '' };
    const { codec, config, painted, reason, error } = stream;
    const encoder = config?.encoder?.endsWith('_nvenc') ? 'NVIDIA NVENC' : config?.hardware ? 'GPU' : 'CPU';
    const format = config ? `${labels[codec]} · ${encoder}` : labels[codec];
    return { label: painted || error ? format : `Starting ${format}…`, detail: error || reason, error };
  }

  function closeDecoder(state) {
    const decoder = state.decoder;
    state.decoder = undefined;
    if (decoder && decoder.state !== 'closed') decoder.close();
  }

  function stop() {
    selection++;
    if (!stream) return;
    clearTimeout(stream.timer);
    closeDecoder(stream);
    stream.pngNext = undefined;
    stream = undefined;
  }

  function setError(state, error) {
    if (state.error === error) return;
    state.error = error;
    update();
  }

  function watchFirstFrame(state) {
    clearTimeout(state.timer);
    state.timer = setTimeout(() => {
      if (stream !== state) return;
      const error = state.captureError || state.error || `No ${labels[state.codec]} picture arrived.`;
      if (state.codec === 'png') setError(state, error);
      else fallback(state, error);
    }, timeout);
  }

  function start(codec, reason = '') {
    stop();
    const request = ++revision;
    stream = { codec, reason, request, painted: false, error: '' };
    watchFirstFrame(stream);
    send({ type: 'video', codec, request, ack: codec === 'png' });
    update();
  }

  function fallback(state, reason) {
    if (state !== stream) return;
    start(state.codec === 'hevc' ? 'h264' : 'png', reason);
  }

  function select(mode) {
    if (mode === 'png') start('png');
    else if (!VideoDecoder || !EncodedVideoChunk) start('png', 'Video decoding is unavailable in this browser.');
    // The encoder announces its actual codec profile and dimensions at the first keyframe.
    else if (mode === 'auto') {
      stop();
      const request = selection;
      hevcSupport ??= probeHevc();
      return hevcSupport.then(supported => {
        if (request !== selection) return;
        start(supported ? 'hevc' : 'h264', supported ? '' : 'HEVC decoding is unavailable in this browser.');
      });
    } else start('h264');
  }

  async function probeHevc() {
    try {
      const result = await VideoDecoder.isConfigSupported({
        codec: 'hvc1.1.6.L90.B0', codedWidth: 480, codedHeight: 320, optimizeForLatency: true,
      });
      return result.supported;
    } catch {
      return false;
    }
  }

  function paintPicture(state, image, width, height) {
    paint(image, width, height);
    clearTimeout(state.timer);
    if (!state.painted || state.error || state.captureError) {
      state.painted = true;
      state.error = '';
      state.captureError = undefined;
      update();
    }
  }

  function configure(state, message) {
    closeDecoder(state);
    if (state.painted) watchFirstFrame(state);
    state.config = message;
    state.painted = false;
    state.needsKey = true;
    state.recovering = false;
    state.chunks = 0;
    const failed = () => fallback(state, `${labels[state.codec]} could not be decoded.`);
    try {
      const decoder = new VideoDecoder({
        output(frame) {
          try {
            if (stream === state && state.decoder === decoder) {
              paintPicture(state, frame, frame.displayWidth, frame.displayHeight);
            }
          } catch {
            failed();
          } finally {
            frame.close();
          }
        },
        error() { if (state.decoder === decoder) failed(); },
      });
      state.decoder = decoder;
      decoder.ondequeue = () => {
        if (state.decoder !== decoder || !state.recovering || decoder.decodeQueueSize > 2) return;
        state.recovering = false;
        send({ type: 'keyframe' });
      };
      decoder.configure({ codec: message.format, codedWidth: message.width, codedHeight: message.height,
                          optimizeForLatency: true });
    } catch {
      failed();
    }
    update();
  }

  function decodeChunk(state, bytes, key) {
    const decoder = state.decoder;
    if (!decoder || decoder.state !== 'configured' || state.recovering || (state.needsKey && !key)) return;
    if (decoder.decodeQueueSize > 2) {
      state.needsKey = true;
      state.recovering = true;
      return;
    }
    state.needsKey = false;
    try {
      decoder.decode(new EncodedVideoChunk({ type: key ? 'key' : 'delta', timestamp: state.chunks++ * 16667, data: bytes }));
    } catch {
      fallback(state, `${labels[state.codec]} could not be decoded.`);
    }
  }

  async function showPng(state, bytes) {
    if (state.pngBusy) {
      state.pngNext = bytes;
      return;
    }
    state.pngBusy = true;
    try {
      const image = await loadPng(bytes);
      try {
        if (stream === state) paintPicture(state, image, image.naturalWidth ?? image.width, image.naturalHeight ?? image.height);
      } finally {
        image.close?.();
      }
    } catch {
      if (stream === state) setError(state, 'The PNG picture could not be displayed.');
    } finally {
      state.pngBusy = false;
    }
    if (stream === state && state.pngNext) {
      const next = state.pngNext;
      state.pngNext = undefined;
      showPng(state, next);
    }
  }

  return {
    select,
    stop,
    describe,
    control(message) {
      if (!stream) return;
      if (message.type === 'video-started') {
        if (message.request === stream.request) stream.accepting = true;
        return;
      }
      if (!stream.accepting) return;
      if (message.failed === stream.codec && stream.codec !== 'png') {
        const reason = `PC encoder unavailable for ${labels[message.failed]}.`;
        fallback(stream, message.reason ? `${reason} ${message.reason}` : reason);
      } else if (message.codec === stream.codec) {
        if (message.type === 'video-error') {
          stream.captureError = message.reason;
          setError(stream, message.reason);
        } else if (message.format && stream.codec !== 'png') configure(stream, message);
      }
    },
    receive(data) {
      // The relay acknowledges selection in order on the same WebSocket as the frames.
      if (!stream?.accepting) return;
      const bytes = new Uint8Array(data);
      if (bytes[0] === 0 && stream.codec === 'png') {
        send({ type: 'png-received', request: stream.request });
        showPng(stream, bytes.subarray(1));
      } else if (stream.codec !== 'png' && (bytes[0] === 1 || bytes[0] === 2)) decodeChunk(stream, bytes.subarray(1), bytes[0] === 2);
    },
  };
}
