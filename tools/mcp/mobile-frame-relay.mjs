// Runs one frame request at a time, including across a codec switch or reconnect.
export function createMobileFrameRelay({ canSend, send, binary, updateGame, lost }) {
  let bridge;
  let capturing = false;
  let timer;
  let revision = 0;
  let codec = 'png';
  let cursor;
  let pngRequest;
  let outstanding = 0;
  let paused = false;

  // PNG frames are independent. Bound the number on the wire, even when
  // a forwarding proxy accepts writes faster than the phone can receive.
  function pace() {
    clearInterval(timer);
    if (bridge) timer = setInterval(pull, pngRequest !== undefined && !paused ? 16 : 50);
  }
  let needsKeyframe;
  let config;
  let frameError;
  let clientChoosesFallback = false;
  let encoderFailed = false;

  function selectCodec(next, choosesFallback = false, ackRequest) {
    pngRequest = next === 'png' ? ackRequest : undefined;
    outstanding = 0;
    paused = false;
    pace();
    clientChoosesFallback = choosesFallback;
    encoderFailed = false;
    codec = next;
    revision++;
    cursor = undefined;
    needsKeyframe = true;
    config = undefined;
    frameError = undefined;
  }

  async function pull() {
    if (!bridge || capturing || encoderFailed || outstanding >= 3 || !canSend()) return;
    const client = bridge;
    const requested = codec;
    const requestRevision = revision;
    const video = requested !== 'png';
    let sentVideo = false;
    capturing = true;
    try {
      const result = await client.request('mobile_frame', video ?
        { after: cursor, codec: requested, keyframe: needsKeyframe, wait: true } : { after: cursor });
      if (client !== bridge || requestRevision !== revision) return;
      if (pngRequest !== undefined && paused !== Boolean(result.paused)) {
        paused = Boolean(result.paused);
        pace();
      }
      updateGame(result);
      if (result.frame_error) {
        if (frameError !== result.frame_error) {
          frameError = result.frame_error;
          send({ type: 'video-error', codec, reason: frameError });
        }
      } else if (video && result.video_error) {
        if (clientChoosesFallback) encoderFailed = true;
        else selectCodec('png');
        send({ type: 'video', codec, failed: requested, reason: result.video_error });
      } else if (video && result.video) {
        // An encoder can consume a frame before it produces a packet.
        cursor = result.frame;
        const { encoder, hardware, codec: format, width, height, packets } = result.video;
        const nextConfig = JSON.stringify([encoder, hardware, format, width, height]);
        if (nextConfig !== config) needsKeyframe = true;
        for (const packet of packets) {
          if (!format || !packet.data || (needsKeyframe && !packet.key)) continue;
          if (config !== nextConfig && canSend()) {
            config = nextConfig;
            send({ type: 'video', codec, encoder, hardware, format, width, height });
          }
          if (!canSend()) {
            needsKeyframe = true;
            cursor = undefined; // Retry even if the game has paused on this frame.
            break;
          }
          needsKeyframe = false;
          frameError = undefined;
          binary(packet.key ? 2 : 1, packet.data);
          sentVideo = true;
        }
      } else if (!video && result.png && canSend()) {
        cursor = result.frame;
        frameError = undefined;
        if (pngRequest !== undefined) outstanding++;
        binary(0, result.png);
      }
    } catch (error) {
      if (client === bridge) lost(error, client);
    } finally {
      capturing = false;
    }
    if (sentVideo) setImmediate(pull);
  }

  return {
    attach(client) {
      bridge = client;
      selectCodec(codec, clientChoosesFallback);
    },
    received(request) {
      if (request === pngRequest && outstanding) outstanding--;
    },
    detach() {
      bridge = undefined;
      clearInterval(timer);
      selectCodec('png');
    },
    selectCodec,
    requestKeyframe() {
      if (codec === 'png') return;
      // A pending reply cannot satisfy a newer request to restart decoding.
      revision++;
      needsKeyframe = true;
      cursor = undefined;
    },
  };
}
