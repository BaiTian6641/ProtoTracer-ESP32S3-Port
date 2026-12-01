/**
 * ProtoTracer BLE Protocol Module
 * 
 * Implements the ProtoTracer BLE JSON remote control protocol:
 * - Service UUID: 73cf57c7-6797-46e8-8202-dc5e7f956b57
 * - RX characteristic: device-specific (write from app → device)
 * - TX characteristic: device-specific (notify from device → app)
 * 
 * Protocol operations:
 *   config.get / pair.discover / pair.info  → manifest response (notify)
 *   control.set / control.patch             → command, acks with control.state
 *   ping                                    → pong response
 */

const ProtoTracerBLE = (() => {
  // --- Constants ---
  const SERVICE_UUID        = '73cf57c7-6797-46e8-8202-dc5e7f956b57';
  const BLE_CHUNK_BYTES     = 160;   // Max bytes per BLE notification chunk
  const BLE_RX_BUFFER_BYTES = 1024;  // Device-side RX buffer
  const SCAN_TIMEOUT_MS     = 10000; // BLE scan duration
  const CONNECT_STEP_TIMEOUT_MS = 12000;
  const MANIFEST_TIMEOUT_MS = 8000;
  const RETRY_DELAY_MS = 500;
  const NOTIFICATION_SETTLE_MS = 150;

  // --- Internal State ---
  let device          = null;
  let server          = null;
  let service         = null;
  let rxCharacteristic = null; // Write (app→device)
  let txCharacteristic = null; // Notify (device→app)
  let connected       = false;
  let cachedManifest  = null;
  let txBuffer        = '';     // Accumulator for incoming chunked JSON
  let txDecoder       = new TextDecoder(); // Preserve UTF-8 across notify boundaries.
  let eventCallbacks  = {};
  let writeQueue      = Promise.resolve();
  let mediaId = 0;
  const mediaPending = new Map();
  let mediaChunkBytes = 20;

  function rejectMedia() {
    for (const waiter of mediaPending.values()) waiter.reject(new Error('Bluetooth disconnected'));
    mediaPending.clear();
  }
  function mediaWait(key, timeout = 20000) {
    let resolve, reject;
    const promise = new Promise((a, b) => { resolve = a; reject = b; });
    const timer = setTimeout(() => reject(new Error('Media reply timeout')), timeout);
    const done = callback => value => { clearTimeout(timer); mediaPending.delete(key); callback(value); };
    mediaPending.set(key, { resolve: done(resolve), reject: done(reject) });
    // Sending may fail before the caller awaits the reply.
    promise.catch(() => {});
    return { promise, cancel: done(reject) };
  }
  async function mediaRequest(op, fields = {}) {
    const rid = ++mediaId >>> 0;
    const waiter = mediaWait('r' + rid, 30000);
    try {
      await sendCommand({ ...fields, op, rid }, Math.min(160, mediaChunkBytes));
      const result = await waiter.promise;
      if (!result.ok) throw new Error(result.error || 'Media request rejected');
      mediaChunkBytes = Math.max(20, Math.min(244, result.chunk_bytes || 20));
      return result;
    } catch (error) { waiter.cancel(error); throw error; }
  }
  async function mediaTransfer(kind, bytes) {
    if (!connected) throw new Error('Bluetooth disconnected');
    const id = ++mediaId >>> 0;
    const waiter = mediaWait('a' + id);
    try {
      await queueWrite(async () => {
        const payloadSize = mediaChunkBytes - 16;
        for (let offset = 0; offset < bytes.length; offset += payloadSize) {
          await writeChunk(MediaFormat.fragment(kind, id, bytes.length, offset, bytes.subarray(offset, offset + payloadSize)));
        }
      });
      const ack = await waiter.promise;
      if (!ack.ok) throw new Error('Media transfer rejected');
      return ack;
    } catch (error) { waiter.cancel(error); throw error; }
  }

  // --- Public API ---

  /** Register an event listener */
  function on(event, callback) {
    if (!eventCallbacks[event]) eventCallbacks[event] = [];
    eventCallbacks[event].push(callback);
  }

  /** Emit an event to all listeners */
  function emit(event, data) {
    const cbs = eventCallbacks[event] || [];
    cbs.forEach(cb => { try { cb(data); } catch (e) { console.error('[BLE] event handler error:', e); } });
  }

  /** Check if Web Bluetooth API is available */
  function isSupported() {
    return typeof navigator !== 'undefined' && !!navigator.bluetooth;
  }

  /** Get connection state */
  function isConnected() {
    return connected;
  }

  /** Get cached device manifest */
  function getManifest() {
    return cachedManifest;
  }

  /**
   * Scan for ProtoTracer devices advertising the service UUID.
   * Opens the browser's device picker dialog filtered by the service UUID.
   */
  async function scan(timeoutMs = SCAN_TIMEOUT_MS) {
    emit('status', { state: 'scanning', message: I18N.t('ble.scanning') });

    try {
      device = await navigator.bluetooth.requestDevice({
        filters: [{ services: [SERVICE_UUID] }],
        optionalServices: [SERVICE_UUID],
        acceptAllDevices: false,
      });
    } catch (err) {
      if (err.name === 'NotFoundError') {
        emit('status', { state: 'error', message: I18N.t('ble.noDeviceSelected') });
        return null;
      }
      throw err;
    }

    if (!device) {
      emit('status', { state: 'error', message: I18N.t('ble.noDevice') });
      return null;
    }

    emit('status', { state: 'found', message: I18N.t('ble.found', { name: device.name || 'Unknown' }) });
    return device;
  }

  /**
   * Set an externally-obtained BluetoothDevice and run the full connect flow.
   * For manual connection (name filter, etc.) where the app gets the device.
   */
  async function connectToDevice(bluetoothDevice) {
    device = bluetoothDevice;
    return connectInternal();
  }

  /**
   * Connect to the currently set device.
   * Public wrapper — calls the internal retry-capable implementation.
   */
  async function connect() {
    if (!device) throw new Error(I18N.t('err.noDevice'));
    return connectInternal();
  }

  /**
   * Internal connect implementation with retry logic.
   *
   * Web Bluetooth on Chrome/Edge sometimes leaves the GATT server in a
   * zombie state after requestDevice() performs its own brief service-
   * discovery connection.  We force-disconnect any stale session first,
   * then retry the full service-discovery handshake up to 3 times.
   */
  async function connectInternal(retries = 3) {
    if (!device) throw new Error(I18N.t('err.noDevice'));

    emit('status', { state: 'connecting', message: I18N.t('ble.connecting', { name: device.name || 'device' }) });

    // Remove any stale disconnect listener from a previous attempt.
    device.removeEventListener('gattserverdisconnected', onDisconnected);
    device.addEventListener('gattserverdisconnected', onDisconnected);

    let lastError = null;

    for (let attempt = 1; attempt <= retries; attempt++) {
      try {
        // If the browser thinks we're already connected (stale session),
        // force a clean disconnect before reconnecting.
        // Temporarily remove the disconnect listener so the forced
        // disconnect doesn't trigger onDisconnected and null out `device`.
        device.removeEventListener('gattserverdisconnected', onDisconnected);
        if (device.gatt && device.gatt.connected) {
          try { device.gatt.disconnect(); } catch (_) { /* ignore */ }
          await sleep(300);
        }
        device.addEventListener('gattserverdisconnected', onDisconnected);
        clearCharacteristicRefs();
        cachedManifest = null;

        // Connect (or re-connect) to the GATT server.
        server = await withTimeout(
          device.gatt.connect(),
          CONNECT_STEP_TIMEOUT_MS,
          I18N.t('err.connectionStepTimeout', { step: 'gatt.connect()' })
        );

        // Small settle delay — some ESP32 BLE stacks need a moment
        // after the GATT connection before service discovery works.
        await sleep(200);

        // Discover the primary service.
        service = await withTimeout(
          server.getPrimaryService(SERVICE_UUID),
          CONNECT_STEP_TIMEOUT_MS,
          I18N.t('err.connectionStepTimeout', { step: 'getPrimaryService()' })
        );

        // Discover characteristics.
        const characteristics = await withTimeout(
          service.getCharacteristics(),
          CONNECT_STEP_TIMEOUT_MS,
          I18N.t('err.connectionStepTimeout', { step: 'getCharacteristics()' })
        );

        // Reset previous characteristic references.
        if (txCharacteristic) {
          try { txCharacteristic.removeEventListener('characteristicvaluechanged', onTxValueChanged); } catch (_) { /* ignore */ }
          try { await txCharacteristic.stopNotifications(); } catch (_) { /* ignore */ }
        }
        txCharacteristic = null;
        rxCharacteristic = null;

        for (const char of characteristics) {
          const props = char.properties;

          // TX = notify (device → app)
          if (props.notify && !txCharacteristic) {
            txCharacteristic = char;
          }

          // RX = write / writeWithoutResponse (app → device)
          if ((props.write || props.writeWithoutResponse) && !rxCharacteristic) {
            rxCharacteristic = char;
          }
        }

        if (!rxCharacteristic || !txCharacteristic) {
          throw new Error(I18N.t('err.noCharacteristics'));
        }

        txCharacteristic.removeEventListener('characteristicvaluechanged', onTxValueChanged);
        txCharacteristic.addEventListener('characteristicvaluechanged', onTxValueChanged);
        await withTimeout(
          txCharacteristic.startNotifications(),
          CONNECT_STEP_TIMEOUT_MS,
          I18N.t('err.connectionStepTimeout', { step: 'startNotifications()' })
        );
        await sleep(NOTIFICATION_SETTLE_MS);

        // Success — finalise state.
        connected = true;
        txBuffer = '';
  writeQueue = Promise.resolve();
        emit('status', { state: 'connected', message: I18N.t('ble.connected', { name: device.name || 'ProtoTracer' }) });
        emit('connected', { name: device.name || 'ProtoTracer', id: device.id });

        // On older Android/Chrome stacks the config request can stall or use
        // an older write API. Keep the BLE link established even if manifest
        // discovery needs to retry or fall back.
        requestManifestAfterConnect();
        return; // Done.

      } catch (err) {
        lastError = err;
        clearCharacteristicRefs();
        const msg = (err.message || '').toLowerCase();
        const retryable = err && (
          err.name === 'TimeoutError' ||
          msg.includes('disconnected') ||
          msg.includes('gatt') ||
          msg.includes('retrieve services') ||
          msg.includes('service') ||
          msg.includes('notification')
        );

        // If the GATT server disconnected underneath us, retry.
        if (retryable) {
          if (attempt < retries) {
            const delay = RETRY_DELAY_MS * attempt;
            emit('status', { state: 'connecting', message: I18N.t('ble.retry', { n: attempt, total: retries, ms: delay }) });
            await sleep(delay);

            // Ensure server is fully torn down before next attempt.
            try { if (server && server.connected) server.disconnect(); } catch (_) { /* ignore */ }
            server = null;
            service = null;
            continue;
          }
        }

        // Non-retryable error — fail immediately.
        break;
      }
    }

    // All retries exhausted — report the failure.
    resetState();
    emit('status', { state: 'error', message: I18N.t('err.connectionFailed', { msg: lastError ? lastError.message : 'Unknown error' }) });
    throw lastError || new Error(I18N.t('err.connectionRetries'));
  }

  /** Disconnect from the device */
  async function disconnect() {
    // Remove the listener first so intentional disconnect doesn't fire it.
    if (device) {
      device.removeEventListener('gattserverdisconnected', onDisconnected);
    }
    if (txCharacteristic) {
      try { txCharacteristic.removeEventListener('characteristicvaluechanged', onTxValueChanged); } catch (e) { /* ignore */ }
      try { await txCharacteristic.stopNotifications(); } catch (e) { /* ignore */ }
    }
    if (server && server.connected) {
      try { server.disconnect(); } catch (e) { /* ignore */ }
    }
    resetState();
    emit('status', { state: 'disconnected', message: I18N.t('ble.disconnected') });
    emit('disconnected', {});
  }

  /** Reset connection state (preserves device reference for reconnection) */
  function resetState() {
    rejectMedia();
    connected = false;
    cachedManifest = null;
    // device is intentionally preserved — the browser owns its lifecycle
    // and we may need it for reconnection without re-scanning.
    server = null;
    service = null;
    clearCharacteristicRefs();
    writeQueue = Promise.resolve();
  }

  /**
   * Send a JSON command to the device.
   * Automatically chunks writes > BLE_CHUNK_BYTES.
   */
  async function sendCommand(jsonObj, chunkLimit = cachedManifest?.media?.version === 1 ? Math.min(160, mediaChunkBytes) : BLE_CHUNK_BYTES) {
    if (!connected || !rxCharacteristic) {
      throw new Error(I18N.t('err.notConnected'));
    }

    const payload = JSON.stringify(jsonObj);
    const encoder = new TextEncoder();
    const bytes = encoder.encode(payload);

    await queueWrite(async () => {
      if (bytes.length <= chunkLimit) {
        await writeChunk(bytes);
      } else {
        // Chunked send
        for (let offset = 0; offset < bytes.length; offset += chunkLimit) {
          const chunk = bytes.slice(offset, Math.min(offset + chunkLimit, bytes.length));
          await writeChunk(chunk);
          // Small delay between chunks to let device process
          await sleep(10);
        }
      }
    });

    emit('sent', { op: jsonObj.op, payload });
  }

  // --- Protocol Commands ---

  /** Request device manifest (config.get) */
  async function requestManifest() {
    emit('status', { state: 'loading', message: I18N.t('ble.manifestLoading') });
    await sendCommand({ op: 'config.get' });
  }

  async function requestManifestAfterConnect() {
    try {
      await withTimeout(
        requestManifest(),
        MANIFEST_TIMEOUT_MS,
        I18N.t('err.connectionStepTimeout', { step: 'config.get' })
      );
    } catch (err) {
      console.warn('[BLE] Manifest request failed after connect:', err);
      if (connected) {
        emit('status', { state: 'error', message: I18N.t('err.manifestRefresh', { msg: err.message }) });
      }
    }
  }

  /** Send control.set with optional fields */
  async function controlSet(fields) {
    const cmd = { op: 'control.set' };
    if (fields.expression !== undefined) cmd.expression = fields.expression;
    if (fields.brightness !== undefined) cmd.brightness = fields.brightness;
    if (fields.voice_enabled !== undefined) cmd.voice_enabled = fields.voice_enabled;
    if (fields.display_mode !== undefined) cmd.display_mode = fields.display_mode;
    if (fields.hue_shift !== undefined) cmd.hue_shift = fields.hue_shift;
    await sendCommand(cmd);
  }

  /** Ping the device */
  async function ping() {
    await sendCommand({ op: 'ping' });
  }

  // --- Internal Handlers ---

  /** Handle incoming TX characteristic notifications (device → app) */
  function onTxValueChanged(event) {
    const value = event.target.value;
    if (!value) return;

    const chunk = txDecoder.decode(value, { stream: true });

    txBuffer += chunk;

    // Try to extract complete JSON objects from the buffer
    while (true) {
      const start = txBuffer.indexOf('{');
      if (start === -1) {
        // No JSON start found; if there's garbage, clear it
        if (txBuffer.trim().length > 0 && start === -1) {
          txBuffer = '';
        }
        break;
      }

      // Find matching closing brace
      let depth = 0;
      let inString = false;
      let escaped = false;
      let end = -1;

      for (let i = start; i < txBuffer.length; i++) {
        const c = txBuffer[i];
        if (escaped) { escaped = false; continue; }
        if (c === '\\') { escaped = inString; continue; }
        if (c === '"') { inString = !inString; continue; }
        if (inString) continue;
        if (c === '{') depth++;
        else if (c === '}') {
          depth--;
          if (depth === 0) { end = i + 1; break; }
        }
      }

      if (end === -1) break; // Incomplete JSON, wait for more data

      const jsonStr = txBuffer.substring(start, end);
      txBuffer = txBuffer.substring(end);

      try {
        const msg = JSON.parse(jsonStr);
        handleMessage(msg);
      } catch (e) {
        console.warn('[BLE] Failed to parse JSON:', jsonStr.substring(0, 80));
      }
    }
  }

  /** Route incoming JSON messages */
  function handleMessage(msg) {
    const op = msg.op || '';
    emit('received', msg);
    if (op === 'media.reply' || op === 'media.ack') {
      const waiter = mediaPending.get(op === 'media.reply' ? 'r' + msg.rid : 'a' + msg.id);
      if (waiter) waiter.resolve(msg);
      emit('media', msg);
      return;
    }

    switch (op) {
      case 'control.state':
        emit('controlState', msg);
        break;
      case 'pong':
        emit('pong', msg);
        break;
      default:
        // Treat any non-control/pong JSON containing 'visual' or 'pairing' as manifest
        if (msg.visual || msg.pairing || msg.device) {
          cachedManifest = msg;
          emit('manifest', msg);
          emit('status', { state: 'ready', message: I18N.t('ble.manifestLoaded') });
        } else {
          emit('unknown', msg);
        }
        break;
    }
  }

  /** Handle device disconnect (may fire from intentional or unexpected disconnects) */
  function onDisconnected() {
    rejectMedia();
    const wasConnected = connected;

    // Clean up characteristic references but do NOT null `device` here —
    // it is still owned by the browser and may be reused for reconnection.
    connected = false;
    cachedManifest = null;
    server = null;
    service = null;
    clearCharacteristicRefs();
    writeQueue = Promise.resolve();

    if (wasConnected) {
      emit('status', { state: 'disconnected', message: I18N.t('ble.deviceDisconnected') });
      emit('disconnected', { unexpected: true });
    }
  }

  /** Utility: promise-based sleep */
  function sleep(ms) {
    return new Promise(resolve => setTimeout(resolve, ms));
  }

  function clearCharacteristicRefs() {
    if (txCharacteristic) {
      try { txCharacteristic.removeEventListener('characteristicvaluechanged', onTxValueChanged); } catch (_) { /* ignore */ }
    }
    rxCharacteristic = null;
    txCharacteristic = null;
    txBuffer = '';
    txDecoder = new TextDecoder();
  }

  function createTimeoutError(message) {
    const error = new Error(message);
    error.name = 'TimeoutError';
    return error;
  }

  function withTimeout(promise, timeoutMs, message) {
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(createTimeoutError(message)), timeoutMs);

      Promise.resolve(promise).then(
        value => {
          clearTimeout(timer);
          resolve(value);
        },
        error => {
          clearTimeout(timer);
          reject(error);
        }
      );
    });
  }

  function queueWrite(task) {
    const next = writeQueue.then(task, task);
    writeQueue = next.catch(() => undefined);
    return next;
  }

  async function writeChunk(chunk) {
    const characteristic = rxCharacteristic;

    if (!characteristic) {
      throw new Error(I18N.t('err.notConnected'));
    }

    const canWriteWithoutResponse =
      characteristic.properties &&
      characteristic.properties.writeWithoutResponse &&
      typeof characteristic.writeValueWithoutResponse === 'function';

    if (canWriteWithoutResponse) {
      try {
        await withTimeout(
          characteristic.writeValueWithoutResponse(chunk),
          MANIFEST_TIMEOUT_MS,
          I18N.t('err.connectionStepTimeout', { step: 'writeValueWithoutResponse()' })
        );
        return;
      } catch (err) {
        if (typeof characteristic.writeValue !== 'function') {
          throw err;
        }
        console.warn('[BLE] writeValueWithoutResponse failed, retrying with writeValue:', err);
      }
    }

    if (typeof characteristic.writeValue === 'function') {
      await withTimeout(
        characteristic.writeValue(chunk),
        MANIFEST_TIMEOUT_MS,
        I18N.t('err.connectionStepTimeout', { step: 'writeValue()' })
      );
      return;
    }

    throw new Error(I18N.t('err.writeMethodUnavailable'));
  }

  // --- Exports ---
  return {
    SERVICE_UUID,
    on,
    isSupported,
    isConnected,
    getManifest,
    scan,
    connectToDevice,
    connect,
    disconnect,
    sendCommand,
    requestManifest,
    controlSet,
    ping,
    mediaRequest,
    mediaTransfer,
  };
})();
