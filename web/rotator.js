'use strict';

class RtuError extends Error {
  constructor(code) {
    const messages = {
      1: 'Функция Modbus не поддерживается.',
      2: 'Регистр Modbus недоступен.',
      3: 'Устройство отклонило команду. Проверьте пределы и актуальность состояния.',
      4: 'Ось не привязана, достигнут упор или привод недоступен.',
      6: 'Привод занят.',
      11: 'Шлюз не получил ответ от привода.'
    };
    super(messages[code] ?? `Ошибка Modbus ${code}.`);
  }
}

function rtuCrc(bytes) {
  let crc = 0xffff;
  for (const byte of bytes) {
    crc ^= byte;
    for (let bit = 0; bit < 8; ++bit) crc = (crc >>> 1) ^ (crc & 1 ? 0xa001 : 0);
  }
  return crc;
}

function rtuFrame(data) {
  const crc = rtuCrc(data);
  return Uint8Array.of(...data, crc & 255, crc >>> 8);
}

// One request at a time. Pass through the PC port of an MTR/1 gateway
// to share the bus with other masters.
class RotatorLink extends IspSerial {
  constructor(port) {
    super(port, new AbortController().signal);
    this.session = crypto.getRandomValues(new Uint32Array(1))[0] || 1;
    this.serial = 0;
  }

  async exchange(command, timeout = 220) {
    this.clear();
    await this.send(rtuFrame(command));
    const deadline = performance.now() + timeout;
    while (performance.now() < deadline) {
      if (this.failure) throw this.failure;
      while (this.buffer.length >= 2) {
        const [address, fn, size] = this.buffer;
        if (address !== 1 || (fn !== command[1] && fn !== (command[1] | 128))) {
          this.buffer.shift();
          continue;
        }
        if (this.buffer.length < 3) break;
        const expectedBytes = command[5] * 2;
        if (fn === 3 && size !== expectedBytes) {
          this.buffer.shift();
          continue;
        }
        const length = fn & 128 ? 5 : fn === 3 ? 5 + size : 8;
        if (this.buffer.length < length) break;
        const reply = this.buffer.slice(0, length);
        if (rtuCrc(reply)) {
          this.buffer.shift();
          continue;
        }
        this.buffer.splice(0, length);
        if (fn & 128) throw new RtuError(size);
        if (fn !== 3 && !reply.slice(0, 6).every((value, index) => value === command[index]))
          continue;
        return new DataView(Uint8Array.from(reply).buffer, 3, length - 5);
      }
      await this.waitForBytes(Math.max(0, deadline - performance.now()));
    }
    throw new Error('PD‑3050 не ответил. Проверьте питание, режим подключения и протокол.');
  }

  async snapshot() {
    const data = await this.exchange([1, 3, 0, 0, 0, 40]);
    if (data.getUint16(0) !== 1 || data.getUint16(64) !== 0x3050 || data.getUint16(66) !== 1)
      throw new Error('Нужна рабочая прошивка PD‑3050 с телеметрией Modbus.');
    const status = data.getUint16(2);
    const detail = data.getUint32(68);
    return {
      boot: data.getUint32(56), tick: data.getUint32(52), revision: data.getUint32(60),
      mode: data.getUint16(4), result: data.getUint16(48), request: data.getUint32(44),
      limits: (detail | detail >>> 4) & 15, faults: (detail >>> 16) & 7,
      axes: [0, 1].map(axis => ({
        position: status & (1 << axis) ? data.getInt32(8 + 4 * axis) / 1000 : null,
        moving: Boolean(status & (4 << axis)),
        target: detail & (256 << axis) ? data.getInt32(16 + 4 * axis) / 1000 : null,
        pending: Boolean(detail & (1024 << axis)),
        start: data.getInt32(24 + 8 * axis) / 1000,
        end: data.getInt32(28 + 8 * axis) / 1000,
        steps: data.getUint32(72 + 4 * axis)
      }))
    };
  }

  async command(state, operation, mask = 0, az = 0, el = 0, arg = 0) {
    const bytes = new Uint8Array(39);
    const view = new DataView(bytes.buffer);
    bytes.set([1, 16, 1, 0, 0, 16, 32]);
    view.setUint16(7, 0x5044);
    view.setUint32(9, this.session);
    this.serial = (this.serial + 1) >>> 0 || 1;
    view.setUint32(13, this.serial);
    view.setUint32(17, state.boot);
    view.setUint32(21, state.tick);
    view.setUint16(25, operation);
    view.setUint16(27, mask);
    view.setInt32(29, Math.round(az * 1000));
    view.setInt32(33, Math.round(el * 1000));
    view.setUint16(37, arg);
    await this.exchange(bytes);
    return this.serial;
  }

  stop() { return this.exchange([1, 6, 1, 16, 0, 1]); }
}

function setupRotator(onChange, record) {
  const element = id => document.getElementById(id);
  const panel = element('rtu-panel');
  const status = element('rtu-status');
  const inputs = [...panel.querySelectorAll('[data-target-axis]')];
  const axisRows = [...panel.querySelectorAll('[data-rtu-axis]')];
  const buttons = [...panel.querySelectorAll('[data-hold]')];
  let link = null;
  let connecting = false;
  let running = false;
  let state = null;
  let sampledAt = 0;
  let hold = null;
  let release = null;
  let stop = false;
  let action = null;
  let acknowledged = 0;
  let nextRenewal = 0;
  let wakeAt = 0;
  let motionBlocked = false;

  function report(message, error = false) {
    status.textContent = message;
    status.dataset.error = String(error);
    if (error) record('err', message);
    if (error) document.dispatchEvent(new CustomEvent('pd3050:error', {detail: {transport: 'modbus', message}}));
  }

  function render() {
    const online = Boolean(link && state && !connecting);
    const fresh = online && performance.now() - sampledAt < 1300;
    element('rtu-stop').disabled = !online;
    element('rtu-mode').disabled = !fresh || motionBlocked;
    if (fresh) element('rtu-mode').value = String(state.mode);
    element('rtu-execute').disabled = !fresh || motionBlocked || !state.axes.some(axis => axis.pending);
    element('rtu-target').disabled = !fresh || motionBlocked || !state.axes.some(axis => axis.position !== null);
    for (const [index, row] of axisRows.entries()) {
      const axis = fresh ? state.axes[index] : null;
      row.querySelector('[data-position]').textContent = axis?.position == null ? '—' : `${axis.position}°`;
      row.querySelector('[data-feedback]').textContent = !axis ? '—' : state.faults & (1 << index) ? 'Ошибка оси' :
        axis.moving ? 'В движении' : axis.position === null ? 'Без привязки' : 'Готова';
      row.querySelector('[data-limits]').textContent = axis ?
        `${axis.start}…${axis.end}° · упоры ${state.limits & (1 << (2 * index)) ? '−' : ''}${state.limits & (2 << (2 * index)) ? '+' : ''}` : '—';
      row.querySelector('[data-hod]').textContent = axis ?
        `Ход ${axis.steps || '—'} шагов · цель ${axis.pending ? 'ожидает подтверждения' : axis.target == null ? '—' : axis.target + '°'}` : '—';
      const input = inputs[index];
      input.disabled = !axis || axis.position === null || motionBlocked;
      if (!axis || axis.position === null) input.value = '';
      if (axis) { input.min = axis.start; input.max = axis.end; }
    }
    for (const button of buttons) {
      const [axis, direction] = button.dataset.hold.split(',').map(Number);
      const end = (direction < 0 ? 1 : 2) << (2 * axis);
      button.disabled = !fresh || motionBlocked || Boolean((state?.limits & end) || (state?.faults & (1 << axis)));
      button.setAttribute('aria-pressed', String(hold?.button === button));
    }
  }

  function cancelHold() {
    if (!hold) return;
    release = hold;
    hold = null;
    render();
    void pump();
  }

  async function update() {
    const data = await link.snapshot();
    if (state && state.boot !== data.boot) {
      hold = release = action = null;
      acknowledged = 0;
      motionBlocked = true;
      report('Привод перезапустился. Переподключите порт перед движением.', true);
    }
    if ((!state || state.faults !== data.faults) && data.faults) {
      const faults = ['AZ', 'EL', 'EEPROM'].filter((_, bit) => data.faults & (1 << bit));
      report(`Ошибки привода: ${faults.join(', ')}.`, true);
    }
    state = data;
    sampledAt = performance.now();
    if (acknowledged && data.request === acknowledged) {
      const message = data.result === 0 ? 'Команда подтверждена.' : data.result === 1 ?
        'Цель ожидает подтверждения.' : `Команда отклонена. Код ${data.result}.`;
      report(message, data.result > 1);
      acknowledged = 0;
    }
    document.dispatchEvent(new CustomEvent('pd3050:telemetry', {detail: {transport: 'modbus', ...data}}));
  }

  async function pump() {
    if (!link || running || connecting) return;
    running = true;
    try {
      const now = performance.now();
      if (stop) {
        stop = false;
        await link.stop();
        report('STOP подтверждён.');
        sampledAt = -Infinity;
        wakeAt = 0;
      } else if (release) {
        const gesture = release;
        release = null;
        try { await link.command(state, 6, 1 << gesture.axis, 0, 0, 1); }
        catch { await link.stop(); }
        wakeAt = 0;
      } else if (hold && now >= nextRenewal && now - sampledAt < 1300) {
        const {axis, direction} = hold;
        nextRenewal = now + 45;
        await link.command(state, 6, 1 << axis, axis === 0 ? direction : 0, axis === 1 ? direction : 0);
      } else if (action && state && now - sampledAt < 1300) {
        const args = action;
        action = null;
        acknowledged = await link.command(state, ...args);
        wakeAt = 0;
      } else if (now >= wakeAt) {
        wakeAt = now + 400;
        await update();
      }
    } catch (error) {
      if (hold) {
        release = hold;
        hold = null;
      }
      if (!(error instanceof RtuError)) {
        sampledAt = -Infinity;
        action = null;
        motionBlocked = true;
      }
      report(error.message, true);
    } finally {
      running = false;
      render();
    }
  }

  async function toggle() {
    if (connecting) return;
    connecting = true;
    onChange();
    if (link) {
      const previous = link;
      try {
        const until = performance.now() + 400;
        while (running && performance.now() < until) await new Promise(resolve => setTimeout(resolve, 10));
        if (!running) await previous.stop();
      } catch (error) {
        report(error.message, true);
      } finally {
        link = state = hold = release = action = null;
        acknowledged = 0;
        stop = false;
        try { await previous.close(); } catch (error) { report(error.message, true); }
        connecting = false;
        onChange();
      }
      return;
    }
    try {
      link = new RotatorLink(await navigator.serial.requestPort());
      await link.open(115200, 'even');
      motionBlocked = false;
      let error;
      for (let attempt = 0; attempt < 8; ++attempt) {
        try { await update(); error = null; break; }
        catch (failure) { error = failure; if (link.failure) break; }
      }
      if (error) throw error;
      wakeAt = performance.now() + 400;
      report('Связь с приводом установлена.');
    } catch (error) {
      report(error.name === 'NotFoundError' ? 'Порт не выбран.' : error.message, error.name !== 'NotFoundError');
      try { await link?.close(); } catch { /* Disconnected adapter. */ }
      link = state = null;
    } finally {
      connecting = false;
      onChange();
    }
  }

  for (const button of buttons) {
    button.addEventListener('pointerdown', event => {
      if (button.disabled || event.button !== 0 || !event.isPrimary || hold || release || !link || action) return;
      event.preventDefault();
      const [axis, direction] = button.dataset.hold.split(',').map(Number);
      button.setPointerCapture(event.pointerId);
      hold = {axis, direction, button};
      nextRenewal = 0;
      render();
      void pump();
    });
    for (const name of ['pointerup', 'pointercancel', 'lostpointercapture'])
      button.addEventListener(name, () => { if (hold?.button === button) cancelHold(); });
    button.addEventListener('keydown', event => {
      if (event.code !== 'Space' || event.repeat || button.disabled || hold || release || action) return;
      event.preventDefault();
      const [axis, direction] = button.dataset.hold.split(',').map(Number);
      hold = {axis, direction, button};
      nextRenewal = 0;
      void pump();
    });
    button.addEventListener('keyup', event => { if (event.code === 'Space' && hold?.button === button) cancelHold(); });
    button.addEventListener('blur', () => { if (hold?.button === button) cancelHold(); });
  }
  window.addEventListener('blur', cancelHold);
  document.addEventListener('visibilitychange', () => { if (document.hidden) cancelHold(); });
  element('rtu-stop').addEventListener('click', () => {
    hold = release = action = null;
    acknowledged = 0;
    stop = true;
    render();
    void pump();
  });
  function queue(args) {
    if (hold || release || stop || motionBlocked || action) return;
    action = args;
    void pump();
  }
  element('rtu-target-form').addEventListener('submit', event => {
    event.preventDefault();
    const [az, el] = inputs.map(input => input.disabled || input.value === '' ? null : Number(input.value));
    const mask = (az === null ? 0 : 1) | (el === null ? 0 : 2);
    if (mask) queue([1, mask, az ?? 0, el ?? 0]);
  });
  element('rtu-mode').addEventListener('change', event => queue([4, 0, 0, 0, Number(event.target.value)]));
  element('rtu-execute').addEventListener('click', () => queue([3]));
  setInterval(pump, 20);
  return { toggle, render, get connected() { return Boolean(link); }, get connecting() { return connecting; } };
}
