'use strict';

const $ = (id) => document.getElementById(id);
const number = new Intl.NumberFormat('ru', { maximumFractionDigits: 4 });
const sections = { managed: 'Рабочая папка', results: 'Результаты PowerShell', examples: 'Примеры' };
const stopLabels = { target: 'Цель достигнута', area_limit: 'Предел области или массы', attempt_limit: 'Лимит попыток', time_limit: 'Лимит времени' };
const goalLabels = { mass: 'Достигнута целевая масса', time: 'Достигнуто целевое время', radius: 'Достигнут максимальный радиус', gyration: 'Достигнут радиус инерции' };
let groups = [];
let metricFields = [];
let library = [];
let selected = null;
let selectedRun = '';
let currentSeries = null;
let job = null;
let pending = false;
let opening = 0;
let readingRun = 0;
let readingSeries = 0;
let dialogAction = null;
let noticeOwner = null;
const drafts = new Map();

function node(tag, text) {
  const element = document.createElement(tag);
  if (text !== undefined) element.textContent = text;
  return element;
}

function endpoint(path, query = {}) {
  const params = new URLSearchParams(query);
  return params.size ? `${path}?${params}` : path;
}

async function request(path, { method = 'GET', data, file } = {}) {
  const response = await fetch(path, {
    method,
    headers: file ? { 'X-DLA-UI': '1' } : { 'Content-Type': 'application/json', 'X-DLA-UI': '1' },
    body: file ?? (data === undefined ? undefined : JSON.stringify(data)),
  });
  const payload = await response.json();
  if (!response.ok) throw new Error(payload.error ?? 'Не удалось выполнить запрос.');
  return payload;
}

function announce(message = '', error = false, owner = null) {
  noticeOwner = owner;
  const notice = $('notice');
  notice.hidden = !message;
  notice.textContent = message;
  notice.classList.toggle('error', error);
}

function online(message, connected = true) {
  const indicator = $('server-state');
  indicator.classList.toggle('online', connected);
  indicator.querySelector('span').textContent = message;
}

function renderLibrary() {
  const projects = $('projects');
  projects.replaceChildren();
  Object.entries(sections).forEach(([group, label]) => {
    const items = library.filter((item) => item.group === group);
    if (!items.length) return;
    const section = node('section');
    section.className = 'project-group';
    section.append(node('h3', label));
    for (const item of items) {
      const button = node('button', item.name);
      button.type = 'button';
      button.title = item.name;
      if (item.id === selected?.id) button.setAttribute('aria-current', 'true');
      button.onclick = () => openExperiment(item.id).catch(showError);
      section.append(button);
    }
    projects.append(section);
  });
}

async function refreshLibrary() {
  const data = await request('/api/catalog');
  const first = !groups.length;
  groups = data.groups;
  metricFields = data.metrics;
  library = data.experiments;
  if (first) seriesOptions();
  renderLibrary();
}

function formConfig() {
  return Object.fromEntries(groups.flatMap(({ fields }) => fields.map((field) => {
    const value = $('parameters').elements.namedItem(field.key);
    const invalid = !Number.isFinite(value.valueAsNumber) || value.valueAsNumber < field.min || value.valueAsNumber > field.max;
    const numberValue = value.disabled && invalid ? field.value : value.valueAsNumber;
    return [field.key, field.options ? value.value : numberValue];
  })));
}

function updateGoalInputs() {
  const inputs = $('parameters').elements;
  const goal = inputs.namedItem('goal').value;
  inputs.namedItem('particles').disabled = goal !== 'mass';
  inputs.namedItem('goal-value').disabled = goal !== 'radius' && goal !== 'gyration';
  inputs.namedItem('seconds').closest('label').firstChild.textContent = goal === 'time'
    ? 'Целевое время, с' : 'Лимит времени, с';
}

function stopLabel(stop, goal) {
  return (stop === 'target' && goalLabels[goal]) || stopLabels[stop] || stop || '—';
}

function renderForm(config) {
  const form = $('parameters');
  form.replaceChildren();
  for (const group of groups) {
    const fieldset = node('fieldset');
    fieldset.disabled = !selected.editable;
    fieldset.append(node('legend', group.label));
    for (const field of group.fields) {
      const label = node('label');
      label.className = 'field';
      label.title = {
        launch: 'Форма линии, с которой запускают новую частицу.',
        gap: 'Отступ линии запуска от кластера в адаптивной области или от стенки в фиксированной.',
        margin: 'Дополнительное расстояние до внешней границы адаптивной области.',
      }[field.key] ?? '';
      label.append(node('span', field.label));
      const input = node(field.options ? 'select' : 'input');
      if (field.options) {
        for (const choice of field.options) {
          const option = node('option', choice.label);
          option.value = choice.value;
          input.append(option);
        }
      } else {
        Object.assign(input, { type: 'number', min: field.min, max: field.max, step: field.step ?? 1, required: true });
      }
      input.name = field.key;
      input.value = config[field.key] ?? '';
      label.append(input);
      fieldset.append(label);
    }
    form.append(fieldset);
  }
  $('config-state').textContent = selected.editable
    ? (drafts.has(selected.id) ? 'Есть несохранённые изменения' : '')
    : 'Сохранённая конфигурация';
  updateGoalInputs();
}

function updateControls() {
  const busy = job?.state === 'running';
  const ownJob = busy && job.experiment === selected?.id;
  $('run').disabled = pending || busy || !selected?.editable;
  $('run').textContent = ownJob ? 'Вычисление…' : 'Запустить';
  $('save-config').disabled = pending || ownJob || !selected?.editable;
  $('import').disabled = busy;
  $('start-series').disabled = pending || busy || !selected?.editable;
}

function renderProcess() {
  const current = job?.experiment === selected?.id ? job : null;
  $('process').hidden = !current;
  $('process-log').textContent = current?.log || (current?.state === 'running' ? 'Процесс запущен. Результаты появятся после завершения.' : '');
  if (current?.state === 'failed') $('process').open = true;
}

async function openExperiment(id, preferred) {
  const requestId = ++opening;
  const data = await request(endpoint('/api/experiment', { id }));
  if (requestId !== opening) return;
  selected = data;
  selectedRun = '';
  currentSeries = null;
  $('workspace').hidden = false;
  $('welcome').hidden = true;
  $('experiment-title').textContent = data.name;
  $('experiment-location').textContent = data.editable ? `results/experiments/${data.name}` : data.id;
  $('copy').hidden = data.editable;
  $('save-config').hidden = !data.editable;
  $('run').hidden = !data.editable;
  announce();
  try { localStorage.setItem('dla-experiment', id); } catch {}
  renderLibrary();
  renderForm(drafts.get(id) ?? data.config);
  updateControls();
  renderProcess();
  await Promise.all([renderRuns(preferred), renderSeriesList()]);
}

async function renderRuns(preferred = selectedRun) {
  const runs = $('runs');
  runs.replaceChildren();
  for (const run of selected.runs) {
    const option = node('option', run.name);
    option.value = run.id;
    runs.append(option);
  }
  $('run-selector').hidden = selected.runs.length === 0;
  runs.value = selected.runs.some(({ id }) => id === preferred) ? preferred : selected.runs[0]?.id ?? '';
  await showRun(runs.value);
}

async function showRun(run) {
  const requestId = ++readingRun;
  selectedRun = run;
  $('preview').removeAttribute('src');
  $('run-result').hidden = true;
  const empty = $('run-empty');
  empty.hidden = false;
  empty.textContent = run ? 'Открываем результаты…' : 'Запусков пока нет.';
  if (!run) return;
  const query = { id: selected.id, run };
  const data = await request(endpoint('/api/run', query));
  if (requestId !== readingRun) return;
  const metrics = $('metrics');
  metrics.replaceChildren();
  showMetrics(metrics, [
    ['Масса', number.format(data.mass)], ['Радиус', number.format(data.radius)],
    ['Радиус инерции', number.format(data.gyration)], ['Попытки', number.format(data.attempts)],
    ['Время расчёта, с', number.format(data.elapsed)], ['Причина остановки', stopLabel(data.stop, data.config.goal)],
  ]);
  $('extended-metrics').hidden = !data.measured;
  if (data.measured) {
    showMetrics($('measured'), metricFields.filter(({ key }) => !['mass', 'radius', 'gyration', 'elapsed'].includes(key))
      .map(({ label, key }) => [label, formatMetric(data.measured[key], key)]));
  }
  const artifacts = $('artifacts');
  artifacts.replaceChildren();
  for (const [file, label] of [
    ['growth.csv', 'Рост CSV'], ['trajectories.csv', 'Траектории CSV'], ['experiment.dla', 'Снимок эксперимента'],
    ...(data.measured ? [['metrics.json', 'Метрики JSON']] : []),
    ['cluster.svg', 'SVG'], ['replay.html', 'Открыть HTML'],
  ]) {
    const link = node('a', label);
    link.href = endpoint('/artifact', { ...query, file });
    if (file.endsWith('.html') || file.endsWith('.svg')) {
      link.target = '_blank';
      link.rel = 'noopener';
    }
    artifacts.append(link);
  }
  empty.hidden = true;
  $('run-result').hidden = false;
  $('preview').src = endpoint('/artifact', { ...query, file: 'replay.html' });
}

function showMetrics(container, pairs) {
  container.replaceChildren(...pairs.map(([label, value]) => {
    const cell = node('div');
    cell.append(node('dt', label), node('dd', value));
    return cell;
  }));
}

function formatMetric(value, key) {
  if (!Number.isFinite(value)) return '—';
  if (key === 'failed_fraction') return `${number.format(100*value)} %`;
  if (value !== 0 && Math.abs(value) < .0001) return value.toExponential(2);
  return number.format(value);
}

function fillSelect(element, items, preferred) {
  element.replaceChildren(...items.map(([value, name]) => {
    const option = node('option', name);
    option.value = value;
    return option;
  }));
  if (items.some(([value]) => String(value) === String(preferred))) element.value = preferred;
}

const sweepField = (row, key) => row.querySelector(`[data-sweep="${key}"]`);
const sweepRows = () => [...$('series-sweeps').children];
const sweepFields = () => groups.flatMap(({ fields }) => fields).filter(({ key }) => key !== 'width' && key !== 'height');

function setupSweep(row, parameter) {
  fillSelect(sweepField(row, 'parameter'), sweepFields().map(({ key, label }) => [key, label]), parameter);
  sweepField(row, 'parameter').onchange = () => {
    for (const key of ['values', 'start', 'end']) sweepField(row, key).value = '';
    updateSweepControls();
  };
  sweepField(row, 'spacing').onchange = updateSweepControls;
  sweepField(row, 'remove').onclick = () => { row.remove(); updateSweepControls(); };
}

function seriesOptions() {
  setupSweep($('series-sweep'), 'stick-probability');
  fillSelect($('series-metric'), metricFields.map(({ key, label }) => [key, label]), 'mean_steps');
  updateSweepControls();
}

function seriesField(key) {
  return groups.flatMap(({ fields }) => fields).find((field) => field.key === key);
}

function updateSweepControls() {
  const rows = sweepRows();
  const keys = new Set(rows.map((row) => sweepField(row, 'parameter').value));
  $('series-repeats').disabled = keys.has('seed');
  if (keys.has('seed')) $('series-repeats').value = '1';
  $('add-series-parameter').disabled = rows.length >= sweepFields().length;
  for (const row of rows) {
    const input = sweepField(row, 'parameter');
    for (const option of input.options) option.disabled = option.value !== input.value && keys.has(option.value);
    updateSweepHint(row, seriesField(input.value));
  }
}

function updateSweepHint(row, field) {
  const control = sweepField(row, 'spacing');
  if (field.options) control.value = 'list';
  control.disabled = Boolean(field.options);
  const spacing = control.value;
  const range = spacing !== 'list';
  sweepField(row, 'list').hidden = range;
  sweepField(row, 'values').disabled = range;
  sweepField(row, 'range').hidden = !range;
  sweepField(row, 'range').disabled = !range;
  for (const key of ['start', 'end']) {
    const input = sweepField(row, key);
    input.min = spacing === 'logspace' ? Math.max(field.min ?? 0, Number.MIN_VALUE) : field.min ?? '';
    input.max = field.max ?? '';
  }
  sweepField(row, 'values').placeholder = field.options ? field.options.map(({ value }) => value).slice(0, 3).join('; ')
    : field.step === 'any' ? '0.2; 0.5; 1' : '10; 20; 30';
  sweepField(row, 'hint').textContent = field.options
    ? `Допустимые значения: ${field.options.map(({ value }) => value).join(', ')}.`
    : spacing === 'logspace' ? 'Положительные границы. Например, от 0,01 до 1 за 3 точки получится 0,01; 0,1; 1.'
      : spacing === 'linspace' ? 'Обе границы входят в диапазон. Для дискретных параметров промежуточные точки округляются.'
        : 'Остальные параметры берутся из текущей формы. Повторы используют одинаковый набор seed для каждого значения.';
}

function addSweep() {
  const keys = new Set(sweepRows().map((row) => sweepField(row, 'parameter').value));
  const field = sweepFields().find(({ key }) => !keys.has(key));
  if (!field) return;
  const row = $('series-sweep').cloneNode(true);
  row.removeAttribute('id');
  row.querySelectorAll('[id]').forEach((input) => input.removeAttribute('id'));
  for (const key of ['values', 'start', 'end']) sweepField(row, key).value = '';
  sweepField(row, 'spacing').value = 'list';
  sweepField(row, 'count').value = '5';
  sweepField(row, 'remove').hidden = false;
  $('series-sweeps').append(row);
  setupSweep(row, field.key);
  updateSweepControls();
  sweepField(row, 'parameter').focus();
}

async function renderSeriesList(preferred = '') {
  $('series-panel').hidden = !selected.editable;
  $('series-result').hidden = true;
  $('series-selector').hidden = !selected.series.length;
  const list = $('series-list');
  list.replaceChildren(...selected.series.map((id) => node('option', id)));
  list.value = selected.series.includes(preferred) ? preferred : selected.series[0] ?? '';
  await openSeries(list.value);
}

async function openSeries(id) {
  const requestId = ++readingSeries;
  currentSeries = null;
  if (!id) return;
  const query = { id: selected.id, series: id };
  const data = await request(endpoint('/api/series', query));
  if (requestId !== readingSeries) return;
  currentSeries = data;
  const states = { running: 'выполняется', done: 'завершена', partial: 'завершена с ошибками', failed: 'ошибка', interrupted: 'прервана' };
  const parameters = data.sweeps.map(({ parameter }) => [parameter, seriesField(parameter).label]);
  $('series-description').textContent = `${parameters.map(([, label]) => label).join(' × ')} · ${data.rows.length} из ${data.total} запусков · серия ${states[data.state]}`;
  $('series-download').href = endpoint('/api/series.csv', query);
  $('series-axis-label').hidden = parameters.length === 1;
  fillSelect($('series-axis'), parameters, $('series-axis').value);
  renderSeriesFilters();
  $('series-result').hidden = false;
  renderSeriesMetric();
}

function valueLabel(parameter, value) {
  return seriesField(parameter).options?.find((option) => option.value === value)?.label ?? String(value);
}

function renderSeriesFilters() {
  if (!currentSeries) return;
  const panel = $('series-filters');
  const selectedValues = new Map([...panel.querySelectorAll('select')].map((input) => [input.name, input.value]));
  const filters = currentSeries.sweeps.filter(({ parameter }) => parameter !== $('series-axis').value);
  panel.replaceChildren(...filters.map(({ parameter, values }) => {
    const label = node('label', seriesField(parameter).label);
    const input = node('select');
    input.name = parameter;
    fillSelect(input, values.map((value) => [value, valueLabel(parameter, value)]), selectedValues.get(parameter));
    input.onchange = renderSeriesMetric;
    label.append(input);
    return label;
  }));
  panel.hidden = filters.length === 0;
}

function renderSeriesMetric() {
  if (!currentSeries) return;
  const { sweeps, rows } = currentSeries;
  const { parameter, values, spacing } = sweeps.find((sweep) => sweep.parameter === $('series-axis').value);
  const filters = [...$('series-filters').querySelectorAll('select')];
  const selectedRows = rows.filter(({ parameters }) => filters.every((input) => String(parameters[input.name]) === input.value));
  const key = $('series-metric').value;
  const field = seriesField(parameter);
  const labelMetric = (value) => formatMetric(value, key);
  const metricLabel = metricFields.find((metric) => metric.key === key).label;
  $('series-columns').replaceChildren(...[...sweeps.map((sweep) => seriesField(sweep.parameter).label),
    'Seed запуска', metricLabel, 'Исход', 'Запуск'].map((label) => node('th', label)));
  const chart = $('series-chart');
  chart.hidden = false;
  const logX = spacing === 'logspace';
  const plotted = selectedRows.map(({ parameters, metrics }) => ({ value: parameters[parameter], metrics }));
  const visible = drawSeriesChart(chart, values, plotted, key, {
    labelValue: (value) => valueLabel(parameter, value), logX,
    subtitle: filters.map((input) => `${seriesField(input.name).label} = ${input.selectedOptions[0].textContent}`).join(' · '),
    xTitle: logX ? `${field.label} (лог. шкала)` : field.label,
    yTitle: key === 'failed_fraction' ? `${metricLabel}, %` : metricLabel,
    yFactor: key === 'failed_fraction' ? 100 : 1,
  });
  chart.hidden = !visible;
  $('series-png').disabled = !visible;
  $('series-legend').hidden = !visible;
  $('series-empty').hidden = visible;
  $('series-rows').replaceChildren(...rows.map((entry) => {
    const row = node('tr');
    const goal = entry.metrics?.goal ?? entry.parameters.goal ?? currentSeries.config.goal;
    row.append(...[...sweeps.map(({ parameter }) => valueLabel(parameter, entry.parameters[parameter])),
      entry.seed, labelMetric(entry.metrics?.[key]),
      entry.error ? 'Ошибка запуска' : stopLabel(entry.metrics?.stop, goal)].map((value) => node('td', value)));
    if (entry.error) row.title = entry.error;
    const cell = node('td');
    if (entry.run && selected.runs.some(({ id }) => id === entry.run)) {
      const button = node('button', entry.run);
      button.type = 'button';
      button.onclick = () => {
        $('runs').value = entry.run;
        showRun(entry.run).then(() => $('results-title').scrollIntoView()).catch(showError);
      };
      cell.append(button);
    } else cell.textContent = entry.run ?? '—';
    row.append(cell);
    return row;
  }));
}

function showError(error) { announce(error.message, true); }

function askName(mode, initial, action) {
  dialogAction = action;
  $('dialog-title').textContent = mode;
  $('confirm').textContent = mode === 'Импорт эксперимента' ? 'Открыть' : 'Создать';
  $('dialog-error').hidden = true;
  $('name').value = initial;
  $('name-dialog').showModal();
  $('name').select();
}

async function create(name, config) {
  return request('/api/create', { method: 'POST', data: { name, config } });
}

async function checkStatus() {
  const previous = job;
  const status = await request('/api/status');
  job = status;
  online(status?.state === 'running' ? 'Идёт расчёт' : 'Локальный сервер');
  updateControls();
  renderProcess();
  if (!selected || status?.experiment !== selected.id) return;
  if (status.state === 'running') {
    if (status.series && (status.completed !== previous?.completed || status.id !== previous?.id)) {
      announce(`Серия выполняется · ${status.completed} из ${status.total} запусков.`, false, status.id);
      if (!selected.series.includes(status.series)) {
        selected.series.unshift(status.series);
        await renderSeriesList($('series-list').value || status.series);
      } else if ($('series-list').value === status.series) {
        await openSeries(status.series);
      }
    } else if (!status.series && noticeOwner !== status.id) {
      announce('Эксперимент выполняется. Можно открыть другие результаты.', false, status.id);
    }
  } else if (status.state !== 'running' && (status.id !== previous?.id || previous.state === 'running')) {
    if (status.series || status.state === 'done') {
      const id = selected.id;
      const latest = await request(endpoint('/api/experiment', { id }));
      if (selected?.id !== id) return;
      selected.runs = latest.runs;
      selected.series = latest.series;
      await Promise.all([renderRuns(status.series ? selectedRun : status.run),
        renderSeriesList(status.series || $('series-list').value)]);
    }
    if (status.state === 'done') {
      announce(status.series ? 'Серия сохранена.' : 'Запуск сохранён.');
    } else {
      announce('Запуск завершился с ошибкой. Откройте журнал процесса.', true);
    }
  }
}

$('new').onclick = () => askName('Новый эксперимент', '', (name) => create(name));
$('copy').onclick = () => {
  const { name, config } = selected;
  askName('Копия эксперимента', `${name} — копия`, (copy) =>
    create(copy, { ...config, seconds: Math.min(config.seconds, 60) }));
};
$('import').onclick = () => $('file').click();
$('file').onchange = () => {
  const file = $('file').files[0];
  $('file').value = '';
  if (!file) return;
  askName('Импорт эксперимента', file.name.replace(/\.dla$/i, ''), (name) =>
    request(endpoint('/api/import', { name }), { method: 'POST', file }));
};
$('cancel').onclick = () => $('name-dialog').close();
$('name-form').onsubmit = async (event) => {
  event.preventDefault();
  if ($('confirm').disabled) return;
  $('confirm').disabled = true;
  $('cancel').disabled = true;
  $('dialog-error').hidden = true;
  try {
    const { id, job: importedJob } = await dialogAction($('name').value);
    if (importedJob) job = importedJob;
    $('name-dialog').close();
    await refreshLibrary();
    await openExperiment(id);
  } catch (error) {
    if ($('name-dialog').open) {
      $('dialog-error').textContent = error.message;
      $('dialog-error').hidden = false;
    } else showError(error);
  } finally {
    $('confirm').disabled = false;
    $('cancel').disabled = false;
  }
};
$('name-dialog').addEventListener('cancel', (event) => {
  if ($('confirm').disabled) event.preventDefault();
});
$('runs').onchange = () => showRun($('runs').value).catch(showError);
$('add-series-parameter').onclick = addSweep;
$('series-list').onchange = () => openSeries($('series-list').value).catch(showError);
$('series-metric').onchange = renderSeriesMetric;
$('series-axis').onchange = () => { renderSeriesFilters(); renderSeriesMetric(); };
$('series-png').onclick = () => {
  if (!currentSeries) return;
  const axis = currentSeries.sweeps.length > 1 ? `-${$('series-axis').value}` : '';
  const filename = `${currentSeries.id}-${$('series-metric').value}${axis}.png`;
  $('series-chart').toBlob((blob) => {
    if (!blob) return announce('Не удалось сохранить график.', true);
    const url = URL.createObjectURL(blob);
    const link = node('a');
    link.href = url;
    link.download = filename;
    link.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  }, 'image/png');
};
window.addEventListener('resize', renderSeriesMetric);
$('parameters').oninput = () => {
  updateGoalInputs();
  drafts.set(selected.id, formConfig());
  $('config-state').textContent = 'Есть несохранённые изменения';
};

async function submitConfig(run) {
  if (pending || !selected?.editable || !$('parameters').reportValidity()) return;
  const { id } = selected;
  const config = formConfig();
  pending = true;
  updateControls();
  try {
    const result = await request(endpoint(run ? '/api/run' : '/api/config', { id }), {
      method: run ? 'POST' : 'PUT', data: config,
    });
    const draft = drafts.get(id);
    if (!draft || JSON.stringify(draft) === JSON.stringify(config)) drafts.delete(id);
    if (run) job = result;
    if (selected.id === id) {
      selected.config = config;
      $('config-state').textContent = drafts.has(id) ? 'Есть несохранённые изменения' : '';
      announce(run ? 'Эксперимент выполняется.' : 'Параметры сохранены.', false, run ? job.id : null);
      renderProcess();
    }
  } catch (error) {
    showError(error);
  } finally {
    pending = false;
    updateControls();
  }
}

$('parameters').onsubmit = (event) => { event.preventDefault(); void submitConfig(true); };
$('save-config').onclick = () => submitConfig(false);

function sweepInput(row) {
  const field = seriesField(sweepField(row, 'parameter').value);
  const spacing = sweepField(row, 'spacing').value;
  if (spacing === 'list') {
    const parts = sweepField(row, 'values').value.split(';').map((part) => part.trim());
    if (parts.some((part) => !part)) throw new Error('Введите значения через точку с запятой.');
    const values = field.options ? parts : parts.map((part) => Number(part.replace(',', '.')));
    return { parameter: field.key, spacing, values };
  }
  const [start, end, count] = ['start', 'end', 'count'].map((key) => sweepField(row, key).valueAsNumber);
  return { parameter: field.key, spacing, range: { start, end, count } };
}

$('series-form').onsubmit = async (event) => {
  event.preventDefault();
  if (pending || !selected?.editable || !$('parameters').reportValidity()) return;
  const { id } = selected;
  pending = true;
  updateControls();
  try {
    job = await request(endpoint('/api/series', { id }), { method: 'POST', data: {
      config: formConfig(), sweeps: sweepRows().map(sweepInput), repeats: $('series-repeats').valueAsNumber,
    } });
    if (selected.id === id) {
      if (!selected.series.includes(job.series)) selected.series.unshift(job.series);
      announce(`Серия выполняется · ${job.completed} из ${job.total} запусков.`, false, job.id);
      await renderSeriesList(job.series);
      renderProcess();
    }
  } catch (error) {
    showError(error);
  } finally {
    pending = false;
    updateControls();
  }
};

async function boot() {
  try {
    await refreshLibrary();
    let remembered = '';
    try { remembered = localStorage.getItem('dla-experiment'); } catch {}
    const initial = library.find(({ id }) => id === remembered) ?? library.find(({ editable }) => editable);
    if (initial) await openExperiment(initial.id);
    await checkStatus();
  } catch (error) { showError(error); }
  async function poll() {
    try { await checkStatus(); } catch { online('Нет соединения', false); }
    setTimeout(poll, job?.state === 'running' ? 500 : 1500);
  }
  setTimeout(poll, 500);
}

void boot();
