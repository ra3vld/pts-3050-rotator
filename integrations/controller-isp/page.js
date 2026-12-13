'use strict';

const element = id => document.getElementById(id);
const isUsc = document.body.dataset.controller === 'usc';
const fileInput = element('file');
const peerInput = element('peer');
const safeInput = element('safe');
const eraseInput = element('eeprom');
const startButton = element('start');
const cancelButton = element('cancel');
const statusLine = element('status');
const progressBar = element('progress');
let session;
let destructive = false;

function showStatus(text, error = false) {
  statusLine.textContent = text;
  statusLine.dataset.error = String(error);
}

async function controllerRequest(body) {
  const headers = { 'Content-Type': 'text/plain', 'X-PD3050-ISP': '1' };
  if (isUsc) {
    headers['X-USC-Request'] = '1';
    const password = sessionStorage.getItem('usc-token');
    if (password) headers.Authorization = 'Bearer ' + password;
  }
  const response = await fetch('/api/pd3050-isp', {
    method: 'POST', headers, body, cache: 'no-store', signal: AbortSignal.timeout(2500)
  });
  const text = await response.text();
  if (!response.ok) throw new Error(response.status === 403
    ? 'Доступ закрыт. Откройте страницу из веб-интерфейса пульта после входа.'
    : text || `Ошибка пульта HTTP ${response.status}.`);
  return text;
}

function renderControls() {
  fileInput.disabled = peerInput.disabled = safeInput.disabled = eraseInput.disabled = Boolean(session);
  startButton.disabled = Boolean(session) || !fileInput.files.length || !safeInput.checked || (isUsc && !peerInput.value);
  cancelButton.hidden = !session || destructive;
}

const messages = {
  power: 'Подайте питание на плату PD-3050. Оставьте пульт включённым.',
  calibrate: 'Найден STC8G2K64S4. Настройка загрузчика на 24 МГц…',
  erase: 'Стирание Flash. Оставьте питание включённым.',
  write: 'Запись Flash. Оставьте питание включённым.',
  finish: 'Завершение записи и перезапуск платы…'
};

async function setup() {
  element('peer-field').hidden = !isUsc;
  element('g5500-port').hidden = isUsc;
  if (isUsc) {
    try {
      const peers = (await controllerRequest('ports')).split('\n').filter(Boolean);
      for (const id of peers) peerInput.add(new Option(id, id));
      if (!peers.length) showStatus('В USC нет настроенного TTL-устройства. Добавьте UART-устройство в настройках сети и перезапустите пульт.', true);
    } catch (error) { showStatus(error.message, true); }
  }
  renderControls();
}

for (const input of [fileInput, safeInput, peerInput]) input.addEventListener('change', renderControls);
cancelButton.addEventListener('click', () => session?.abort());
window.addEventListener('beforeunload', event => {
  if (session) event.preventDefault();
});

element('flash').addEventListener('submit', async event => {
  event.preventDefault();
  if (startButton.disabled) return;
  const file = fileInput.files[0];
  const allowEepromErase = eraseInput.checked;
  destructive = false;
  progressBar.hidden = true;
  session = new AbortController();
  const port = new ControllerIspPort(controllerRequest);
  renderControls();
  let result;
  let fault;
  try {
    showStatus('Проверка Intel HEX…');
    if (file.size > 1048576) throw new Error('Файл Intel HEX превышает 1 МиБ.');
    const image = parseFirmware(await file.text());
    session.signal.throwIfAborted();
    await port.acquire(isUsc ? peerInput.value : '');
    result = await flashStc8g(port, image, {
      signal: session.signal, allowEepromErase,
      onStage(stage) {
        if (stage === 'erase') destructive = true;
        showStatus(messages[stage]);
        renderControls();
      },
      onProgress(done, total) {
        progressBar.hidden = false;
        progressBar.max = total;
        progressBar.value = done;
        showStatus(`Подтверждено блоков: ${done} из ${total}.`);
      }
    });
  } catch (error) {
    fault = session.signal.aborted ? 'Запись отменена.' : error.message;
    if (destructive) fault += ' Выключите питание PD-3050 и начните новый сеанс записи.';
  } finally {
    try { await port.release(); }
    catch { fault = `${fault || 'Загрузчик подтвердил запись.'} Пульт освободит UART автоматически.`; }
    session = null;
    renderControls();
  }
  if (fault) showStatus(fault, true);
  else showStatus(`Готово. Загрузчик подтвердил ${result.blocks} блоков и перезапустил плату. Проверьте связь с выбранным образом.`);
});

setup();
