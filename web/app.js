'use strict';

const get = id => document.getElementById(id);
const connect = get('connect');
const connection = get('connection');
const notice = get('notice');
const settings = get('settings');
const division = get('division');
const speed = get('speed');
const duty = get('duty');
const clickTravel = get('click-travel');
const travel = get('travel');
const polarity = get('polarity');
const relayOn = get('relay-on');
const relayOff = get('relay-off');
const safe = get('safe');
const log = get('log');
const axes = [...document.querySelectorAll('.axis[data-axis]')];
const limits = [...document.querySelectorAll('.limit')];
const format = new Intl.NumberFormat('ru-RU');
const formatPosition = new Intl.NumberFormat('ru-RU', { maximumFractionDigits: 4 });
const transport = get('transport');
let link = null;
let state = null;
let positions = null;
let clickSteps = null;
let liveSupported = null;
let lastReport = null;
let lastReportLine = null;
let reportAt = 0;
let reportSupported = null;
let reportPending = true;
let activeRequest = null;
let connecting = false;
let closing = false;
let releasing = false;
let urgent = false;
let edited = false;
let settingsBusy = false;
const firmware = setupFirmwareUpdater(render);
const rotator = setupRotator(render, record);

function announce(text, error = false) {
  notice.textContent = text;
  notice.dataset.error = String(error);
}

function record(direction, text) {
  log.querySelector('.empty')?.remove();
  const line = document.createElement('li');
  line.dataset.direction = direction;
  const arrow = { tx: '→', rx: '←', err: '!' }[direction];
  line.textContent = `${new Date().toLocaleTimeString('ru-RU')} ${arrow} ${text}`;
  log.append(line);
  while (log.childElementCount > 80) log.firstElementChild.remove();
  log.scrollTop = log.scrollHeight;
}

function syncSettings() {
  if (!state) return;
  division.value = state.division;
  speed.value = state.speed;
  duty.value = state.duty;
  clickTravel.value = clickSteps ?? '';
  edited = false;
}

function motionSummary({ reason, contacts, sent, total }) {
  const reasons = [
    '', 'Ход завершён',
    ['Концевик', 'Концевик K1', 'Концевик K2', 'Концевики K1 и K2'][contacts],
    'Срыв тайминга микрошагов', 'Тайм-аут UART', 'Команда остановки', 'Входы не подтверждены'
  ];
  return `${reasons[reason]} · ${format.format(sent)} из ${format.format(total)} микрошагов`;
}

function render() {
  const online = Boolean(link && state && !closing);
  const blocked = !online || urgent;
  const usingRtu = transport.value !== 'panel';
  const occupied = link || connecting || closing || releasing || rotator.connected || rotator.connecting;
  transport.disabled = Boolean(occupied || firmware.busy);
  get('rtu-panel').hidden = !usingRtu;
  get('motion-title').closest('section').hidden = usingRtu;
  get('settings-title').closest('section').hidden = usingRtu;
  get('relay-title').closest('section').hidden = usingRtu;
  get('serial-format').textContent = usingRtu ? 'Modbus · 115200 · 8E1 · адрес 1' : 'J6 · 9600 · 8N1';
  get('rtu-wiring').textContent = transport.value === 'rs485' ?
    'Один ведущий на линии A/B. Для общей шины подключайтесь через PC-порт шлюза MTR/1.' :
    'Образ pd3050-control-j6. Пара A/B отсоединена.';
  connect.disabled = connecting || closing || releasing || firmware.busy || rotator.connecting;
  firmware.render(!occupied);
  rotator.render();
  if (usingRtu) {
    notice.textContent = transport.value === 'rs485' ? 'Выберите адаптер USB–RS-485.' : 'Выберите адаптер USB–UART на J6.';
    notice.dataset.error = 'false';
    connect.textContent = rotator.connected ? 'Отключить' : 'Подключить';
    connect.className = rotator.connected ? 'secondary' : 'accent';
    connection.lastChild.textContent = rotator.connecting ? 'Проверка связи' : rotator.connected ? 'Порт открыт' : 'Отключено';
    connection.dataset.tone = rotator.connected ? 'ok' : '';
    return;
  }
  connect.textContent = online ? 'Отключить' : connecting ? 'Подключение…' : closing ? 'Отключение…' : 'Подключить UART';
  connect.className = online ? 'secondary' : 'accent';
  connection.lastChild.textContent = online ? 'Подключено' : connecting ? 'Проверка связи' : 'Отключено';
  connection.dataset.tone = online ? 'ok' : connecting ? 'active' : '';
  safe.disabled = blocked;
  travel.disabled = blocked;
  for (const field of [division, speed, duty]) field.disabled = blocked || settingsBusy;
  clickTravel.disabled = blocked || settingsBusy || clickSteps === null;
  duty.max = liveSupported ? '70' : reportSupported ? '42' : '40';
  get('apply').disabled = blocked || settingsBusy || Boolean(state?.moving) || !edited;
  get('settings-state').textContent = state?.moving ? 'Движение' : edited ? 'Есть изменения' : online ? 'Состояние платы' : 'Значения при старте';
  const updateRate = Number(speed.value) * Number(division.value);
  get('rate').textContent = updateRate ? `${format.format(updateRate)} микрошагов/с` : '—';

  for (const [index, axis] of axes.entries()) {
    const pair = 3 << (index * 2);
    const running = Boolean(state?.moving & (1 << index));
    const qualified = online && (state.valid & pair) === pair;
    const held = qualified ? (state.active | state.raw) & pair : 0;
    const label = axis.querySelector('.axis-state');
    label.textContent = !online ? '—' : running ? 'В движении' : held ? 'Концевик' : qualified ? 'Готова' : 'Ожидание';
    label.dataset.tone = running || held ? 'active' : qualified ? 'ok' : '';
    for (const button of axis.querySelectorAll('[data-contact]')) {
      const destination = Number(button.dataset.contact) << (index * 2);
      button.disabled = blocked || running || !qualified || Boolean(held & destination);
    }
    axis.querySelector('[data-axis-stop]').disabled = blocked || !running;
    axis.querySelector('[data-axis-zero]').disabled = blocked || running || !positions;
    const position = axis.querySelector('.axis-position output');
    const reading = positions ? formatPosition.format(positions[index] / 16) : '—';
    if (position.textContent !== reading) position.textContent = reading;
    const result = axis.querySelector('.axis-result');
    const last = lastReport?.[index];
    result.hidden = !last?.reason;
    const summary = last?.reason ? motionSummary(last) : '';
    if (result.textContent !== summary) result.textContent = summary;
  }
  for (const [index, limit] of limits.entries()) {
    const mask = 1 << index;
    const known = online && Boolean(state.valid & mask);
    const pressed = known && Boolean(state.active & mask);
    limit.dataset.active = known ? String(pressed) : '';
    limit.querySelector('span').textContent = known ? pressed ? 'Нажат' : 'Свободен' : '—';
    limit.querySelector('code').textContent = online ? `Вх. ${state.raw & mask ? 1 : 0}` : '—';
  }

  const configured = online && state.relayMode;
  const relayState = get('relay-state');
  relayState.lastChild.textContent = !online ? '—' : !configured ? 'Вход' : state.relayOn ? 'Включено' : 'Выключено';
  relayState.dataset.tone = configured ? state.relayOn ? 'active' : 'ok' : '';
  polarity.value = String(state?.relayMode ?? 1);
  polarity.disabled = blocked || Boolean(state?.relayOn);
  relayOn.disabled = blocked || !configured || Boolean(state?.relayOn);
  relayOff.disabled = blocked || !configured || !state?.relayOn;
}

async function closeLink(current, error) {
  if (link !== current) return;
  releasing = true;
  link = null;
  state = null;
  positions = null;
  clickSteps = null;
  liveSupported = null;
  lastReport = null;
  lastReportLine = null;
  reportAt = 0;
  reportSupported = null;
  reportPending = true;
  edited = false;
  division.value = '16';
  speed.value = '150';
  duty.value = '40';
  clickTravel.value = '3200';
  render();
  if (error) {
    announce(error.message, true);
    record('err', error.message);
  }
  try { await current.close(); }
  finally {
    releasing = false;
    render();
  }
}

async function deliver(command, { quiet = false, updateForm = false, appliedClickSteps } = {}) {
  if (!link || activeRequest) return;
  const current = link;
  const zeroing = command.startsWith('ZERO ');
  if (!quiet) record('tx', `PD1 ${command}`);
  const job = current.request(command);
  activeRequest = job;
  try {
    const answer = await job;
    if (link !== current) return;
    if (answer.clickSteps !== undefined) {
      clickSteps = answer.clickSteps;
      clickTravel.placeholder = '';
      clickTravel.value = clickSteps;
    } else if (answer.report) {
      reportSupported = true;
      reportPending = false;
      lastReport = answer.report;
      reportAt = performance.now();
      if (answer.line !== lastReportLine && answer.report.some(axis => axis.reason)) record('rx', answer.line);
      lastReportLine = answer.line;
    } else {
      if (state?.moving & ~answer.state.moving) reportPending = true;
      state = answer.state;
      if (answer.positions) {
        liveSupported = true;
        positions = answer.positions;
      }
      if (appliedClickSteps !== undefined) clickSteps = appliedClickSteps;
      if (updateForm || !edited) syncSettings();
      document.dispatchEvent(new CustomEvent('pd3050:telemetry', {detail: {transport: 'pd1', ...answer}}));
    }
    if (!quiet) {
      record('rx', answer.line);
      if (zeroing) announce('Положение оси обнулено.');
      else announce(command === 'GET' ? 'Связь с PD-3050 установлена.' : 'Команда подтверждена платой.');
    }
  } catch (error) {
    if (link !== current) return;
    if (command === 'CLICK' && error instanceof DeviceError && error.code === 5) {
      clickTravel.placeholder = 'Обновите прошивку PD1';
    } else if (command === 'LIVE' && error instanceof DeviceError && error.code === 5) {
      liveSupported = false;
    } else if (command === 'REPORT' && error instanceof DeviceError && error.code === 5) {
      reportSupported = false;
      reportPending = false;
    } else if (error instanceof DeviceError) {
      const message = zeroing && error.code === 5 ? 'Для обнуления шагов обновите прошивку PD1.' : error.message;
      announce(message, true);
      record('err', message);
      document.dispatchEvent(new CustomEvent('pd3050:error', {detail: {transport: 'pd1', message, code: error.code}}));
    } else {
      await closeLink(current, error);
    }
  } finally {
    if (activeRequest === job) activeRequest = null;
    render();
  }
}

async function command(text, options) {
  if (!link || !state || closing || urgent) return;
  const current = link;
  while (activeRequest && link === current && !closing && !urgent)
    await activeRequest.catch(() => {});
  if (link === current && !closing && !urgent) await deliver(text, options);
}

async function stopAll() {
  if (!link || urgent) return;
  urgent = true;
  render();
  try {
    await activeRequest?.catch(() => {});
    await deliver('SAFE');
  } finally {
    urgent = false;
    render();
  }
}

connect.addEventListener('click', async () => {
  if (firmware.busy || releasing || connecting || closing) return;
  if (transport.value !== 'panel') { await rotator.toggle(); return; }
  if (link) {
    const current = link;
    closing = true;
    render();
    await activeRequest?.catch(() => {});
    if (link === current && state) await deliver('SAFE');
    await closeLink(current);
    closing = false;
    if (!notice.dataset.error || notice.dataset.error === 'false') announce('UART отключён.');
    render();
    return;
  }
  if (!window.isSecureContext || !navigator.serial) {
    announce('Откройте index.html в настольном Chromium, Chrome или Edge с поддержкой Web Serial.', true);
    return;
  }
  connecting = true;
  announce('Выберите USB–UART адаптер.');
  render();
  try {
    const port = await navigator.serial.requestPort();
    const current = new SerialLink(port, error => { void closeLink(current, error); });
    link = current;
    await current.open();
    await deliver('GET');
    if (link === current) await deliver('CLICK', { quiet: true });
  } catch (error) {
    if (link) await closeLink(link, error);
    else announce(error.name === 'NotFoundError' ? 'Порт не выбран.' : error.message, error.name !== 'NotFoundError');
  } finally {
    connecting = false;
    render();
  }
});
transport.addEventListener('change', () => {
  if (transport.value === 'panel') announce('Подключите USB–UART к J6.');
  render();
});

settings.addEventListener('input', () => { edited = true; render(); });
settings.addEventListener('submit', async event => {
  event.preventDefault();
  if (!settings.reportValidity() || settingsBusy || !edited) return;
  settingsBusy = true;
  const values = [division.value, speed.value, duty.value];
  const appliedClickSteps = clickSteps === null ? undefined : Number(clickTravel.value);
  if (appliedClickSteps !== undefined) values.push(appliedClickSteps);
  render();
  try { await command(`SET ${values.join(' ')}`, { updateForm: true, appliedClickSteps }); }
  finally { settingsBusy = false; render(); }
});
for (const [index, axis] of axes.entries()) {
  for (const button of axis.querySelectorAll('[data-contact]')) {
    button.addEventListener('click', () => {
      if (travel.reportValidity()) void command(`MOVE ${index} ${button.dataset.contact} ${Number(travel.value)}`);
    });
  }
  axis.querySelector('[data-axis-stop]').addEventListener('click', () => { void command(`STOP ${1 << index}`); });
  axis.querySelector('[data-axis-zero]').addEventListener('click', () => { void command(`ZERO ${index}`); });
}

polarity.addEventListener('change', () => { void command(`ARM ${polarity.value}`); });
relayOn.addEventListener('click', () => { void command('RELAY 1'); });
relayOff.addEventListener('click', () => { void command('RELAY 0'); });
safe.addEventListener('click', () => { void stopAll(); });
get('clear-log').addEventListener('click', () => { log.replaceChildren(); });

async function poll() {
  if (!link || !state || activeRequest || connecting || closing || urgent) return;
  const current = link;
  await deliver(liveSupported === false ? 'GET' : 'LIVE', { quiet: true });
  if (link !== current || !state || activeRequest || closing || urgent || reportSupported === false) return;
  if (reportPending || (!state.moving && performance.now() - reportAt >= 1600))
    await deliver('REPORT', { quiet: true });
}

setInterval(poll, 250);

let installPrompt;
const install = get('install');
window.addEventListener('beforeinstallprompt', event => {
  event.preventDefault();
  installPrompt = event;
  install.hidden = false;
});
install.addEventListener('click', async () => {
  const prompt = installPrompt;
  if (!prompt) return;
  installPrompt = null;
  install.hidden = true;
  await prompt.prompt();
});
window.addEventListener('appinstalled', () => { install.hidden = true; });
const manifest = get('manifest');
if (manifest && (location.protocol === 'http:' || location.protocol === 'https:')) {
  manifest.href = './app.webmanifest';
  if ('serviceWorker' in navigator) {
    navigator.serviceWorker.register('./sw.js').catch(error => record('err', error.message));
  }
}
render();
