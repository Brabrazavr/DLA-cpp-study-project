const http = require('node:http');
const path = require('node:path');
const fs = require('node:fs/promises');
const { spawn } = require('node:child_process');
const { randomUUID } = require('node:crypto');
const { pipeline } = require('node:stream/promises');
const groups = require('./options.cjs');
const { metrics } = groups;

const project = path.resolve(__dirname, '..');
const cli = Object.fromEntries(process.argv.slice(2).map((arg) => {
  const match = /^--(dla|results|port)=(.+)$/.exec(arg);
  if (!match) throw new Error(`Unknown option: ${arg}`);
  return match.slice(1);
}));
const executable = path.resolve(cli.dla ?? path.join(project, 'build-web',
  process.platform === 'win32' ? 'dla.exe' : 'dla'));
const results = path.resolve(cli.results ?? path.join(project, 'results'));
const managed = path.join(results, 'experiments');
const examples = path.join(project, 'examples');
const fields = groups.flatMap(({ fields }) => fields);
const defaults = Object.fromEntries(fields.map(({ key, value }) => [key, value]));
const headerFields = [
  'side', 'particles', 'seed', 'gap', 'margin', 'steps', 'attempts', 'seconds',
  'launch', 'boundary', 'stick-probability', 'area', 'seed-count', 'seed-radius', 'goal', 'goal-value',
];
const artifacts = {
  'replay.html': 'text/html; charset=utf-8',
  'cluster.svg': 'image/svg+xml',
  'growth.csv': 'text/csv; charset=utf-8',
  'trajectories.csv': 'text/csv; charset=utf-8',
  'metrics.json': 'application/json; charset=utf-8',
  'experiment.dla': 'text/plain; charset=utf-8',
};
const pages = {
  '/': ['index.html', 'text/html; charset=utf-8'],
  '/style.css': ['style.css', 'text/css; charset=utf-8'],
  '/app.js': ['app.js', 'text/javascript; charset=utf-8'],
  '/chart.js': ['chart.js', 'text/javascript; charset=utf-8'],
};
let lastJob = null;

class RequestError extends Error {
  constructor(status, message) {
    super(message);
    this.status = status;
  }
}

function sendJson(res, data, status = 200) {
  res.writeHead(status, { 'Content-Type': 'application/json; charset=utf-8' });
  res.end(JSON.stringify(data));
}

async function body(req, limit) {
  if (Number(req.headers['content-length']) > limit) {
    throw new RequestError(413, 'Превышен допустимый размер файла.');
  }
  const chunks = [];
  let bytes = 0;
  for await (const chunk of req.iterator({ destroyOnReturn: false })) {
    bytes += chunk.length;
    if (bytes > limit) throw new RequestError(413, 'Превышен допустимый размер файла.');
    chunks.push(chunk);
  }
  return Buffer.concat(chunks, bytes);
}

async function jsonBody(req) {
  const data = (await body(req, 32 * 1024)).toString('utf8');
  try {
    return JSON.parse(data);
  } catch {
    throw new RequestError(400, 'Не удалось прочитать параметры.');
  }
}

function configFrom(value) {
  if (!value || typeof value !== 'object' || Array.isArray(value)) {
    throw new RequestError(400, 'Укажите настройки эксперимента.');
  }
  const config = {};
  for (const field of fields) {
    const entry = !Object.hasOwn(value, field.key) && ['goal', 'goal-value'].includes(field.key)
      ? field.value : value[field.key];
    const valid = field.options
      ? field.options.some(({ value }) => entry === value)
      : Number.isFinite(entry) && entry >= field.min && entry <= field.max &&
        (field.step === 'any' || Number.isInteger((entry - field.min) / (field.step ?? 1)));
    if (!valid) throw new RequestError(400, `Проверьте поле «${field.label}».`);
    config[field.key] = entry;
  }
  return config;
}

function readHeader(text) {
  const [signature, configLine, resultLine] = text.split(/\r?\n/, 3);
  const version = /^DLA_MVP ([12345])$/.exec(signature)?.[1];
  const values = configLine?.trim().split(/\s+/) ?? [];
  const expected = { 1: 10, 2: 11, 3: 14, 4: 14, 5: 16 }[version];
  if (values.length !== expected || !resultLine) {
    throw new RequestError(400, 'Файл не похож на сохранённый эксперимент DLA.');
  }
  const config = { ...defaults };
  values.forEach((value, i) => {
    const key = headerFields[i];
    config[key] = typeof defaults[key] === 'number' ? Number(value) : value;
  });
  if (version === '3' && config.area === 'half-plane') config.area = 'fixed-half-plane';
  const [stop, elapsed, attempts] = resultLine.trim().split(/\s+/);
  return { config, stop, elapsed: Number(elapsed), attempts: Number(attempts) };
}

async function filePart(file, tail = false) {
  const handle = await fs.open(file, 'r');
  try {
    const { size } = await handle.stat();
    const buffer = Buffer.alloc(Math.min(size, 4096));
    const { bytesRead } = await handle.read(buffer, 0, buffer.length,
      tail ? size - buffer.length : 0);
    return buffer.toString('utf8', 0, bytesRead);
  } finally {
    await handle.close();
  }
}

async function regularFile(file) {
  try {
    return (await fs.lstat(file)).isFile();
  } catch (error) {
    if (error.code === 'ENOENT') return false;
    throw error;
  }
}

async function directories(parent) {
  try {
    return (await fs.readdir(parent, { withFileTypes: true }))
      .filter((entry) => entry.isDirectory()).map((entry) => entry.name);
  } catch (error) {
    if (error.code === 'ENOENT') return [];
    throw error;
  }
}

async function catalog() {
  const roots = [['managed', managed], ['results', results], ['examples', examples]];
  const sections = await Promise.all(roots.map(async ([group, root]) => {
    const items = await Promise.all((await directories(root)).map(async (name) => {
      const directory = path.join(root, name);
      const editable = group === 'managed';
      if (!await regularFile(path.join(directory, editable ? 'config.json' : 'experiment.dla'))) return null;
      return { id: `${group}/${name}`, name, group, editable, directory };
    }));
    return items.filter(Boolean).sort((a, b) => a.name.localeCompare(b.name, 'ru', { numeric: true }));
  }));
  return sections.flat();
}

async function experiment(id) {
  const found = (await catalog()).find((item) => item.id === id);
  if (!found) throw new RequestError(404, 'Эксперимент не найден.');
  return found;
}

function publicItem({ id, name, group, editable }) {
  return { id, name, group, editable };
}

async function readRun(directory) {
  const header = readHeader(await filePart(path.join(directory, 'experiment.dla')));
  const growth = (await filePart(path.join(directory, 'growth.csv'), true)).trimEnd().split(/\r?\n/).at(-1);
  const [mass, radius, gyration, , steps] = growth.split(',').map(Number);
  const svg = await filePart(path.join(directory, 'cluster.svg'));
  const size = /\bwidth="(\d+)" height="(\d+)"/.exec(svg);
  if (size) [header.config.width, header.config.height] = size.slice(1).map(Number);
  const file = path.join(directory, 'metrics.json');
  const measured = await regularFile(file) ? JSON.parse(await fs.readFile(file, 'utf8')) : null;
  return { ...header, mass, radius, gyration, steps, measured };
}

async function runFolders(item) {
  if (!item.editable) return [{ name: 'Сохранённый запуск', id: 'saved', directory: item.directory }];
  const names = (await directories(item.directory)).filter((name) => /^run-[1-9]\d*$/.test(name));
  const folders = await Promise.all(names.map(async (name) => {
    const directory = path.join(item.directory, name);
    if (lastJob?.state === 'running' && lastJob.directory === directory) return null;
    if (!await regularFile(path.join(directory, 'replay.html'))) return null;
    return { name, id: name, directory };
  }));
  return folders.filter(Boolean).sort((a, b) => b.name.localeCompare(a.name, 'en', { numeric: true }));
}

async function findRun(item, id) {
  const match = (await runFolders(item)).find((run) => run.id === id);
  if (!match) throw new RequestError(404, 'Запуск не найден.');
  return match;
}

async function writeJson(file, data) {
  const pending = path.join(path.dirname(file), `.${randomUUID()}.tmp`);
  try {
    await fs.writeFile(pending, `${JSON.stringify(data, null, 2)}\n`, { flag: 'wx' });
    await fs.rename(pending, file);
  } finally {
    await fs.unlink(pending).catch(() => {});
  }
}

const writeConfig = (directory, config) => writeJson(path.join(directory, 'config.json'), config);

async function createExperiment(value, config) {
  const name = typeof value === 'string' ? value.trim() : '';
  if (!name || name.length > 80 || /[<>:"/\\|?*\x00-\x1f]|\.$/.test(name) ||
      /^(con|prn|aux|nul|com[0-9¹²³]|lpt[0-9¹²³])(?:\.|$)/i.test(name)) {
    throw new RequestError(400, 'Введите имя папки до 80 символов без недопустимых знаков.');
  }
  const directory = path.join(managed, name);
  try {
    await fs.mkdir(directory);
  } catch (error) {
    if (error.code === 'EEXIST') throw new RequestError(409, 'Эксперимент с таким именем уже есть.');
    throw error;
  }
  try {
    await writeConfig(directory, config);
  } catch (error) {
    await fs.rmdir(directory).catch(() => {});
    throw error;
  }
  return { id: `managed/${name}`, directory };
}

async function nextNumber(directory, prefix) {
  const names = new Set((await fs.readdir(directory)).map((name) => name.toLowerCase()));
  let number = 1;
  while (names.has(`${prefix}-${number}`)) number++;
  return `${prefix}-${number}`;
}

function publicJob() {
  if (!lastJob) return null;
  const { id, experiment, run, state, log, series, completed, total } = lastJob;
  return { id, experiment, run, state, log, series, completed, total };
}

function beginJob(item) {
  if (lastJob?.state === 'running') throw new RequestError(409, 'Дождитесь завершения текущего запуска.');
  const job = { id: randomUUID(), experiment: item.id, state: 'running', log: '' };
  lastJob = job;
  return job;
}

function execute(job, args) {
  const child = spawn(executable, [...args, '--out', job.run], {
    cwd: path.dirname(job.directory), windowsHide: true,
  });
  const append = (text) => { job.log = (job.log + text).slice(-16000); };
  child.stdout.setEncoding('utf8').on('data', append);
  child.stderr.setEncoding('utf8').on('data', append);
  child.on('error', (error) => append(error.message));
  return new Promise((resolve) => child.on('close', (code) => resolve(code === 0)));
}

const runArguments = (config) => ['run', ...Object.entries(config).flatMap(([key, value]) => [`--${key}`, String(value)])];

async function startRun(item, config) {
  if (!item.editable) throw new RequestError(400, 'Сначала создайте копию эксперимента.');
  const job = beginJob(item);
  try {
    await writeConfig(item.directory, config);
    job.run = await nextNumber(item.directory, 'run');
    job.directory = path.join(item.directory, job.run);
    void execute(job, runArguments(config)).then((ok) => { job.state = ok ? 'done' : 'failed'; });
    return publicJob();
  } catch (error) {
    job.state = 'failed';
    job.log = error.message;
    throw error;
  }
}

async function importRun(req, name) {
  const limit = 512 * 1024 * 1024;
  if (Number(req.headers['content-length']) > limit) throw new RequestError(413, 'Превышен допустимый размер файла.');
  const filename = `.import-${randomUUID()}.dla`;
  let temp = path.join(managed, filename);
  let job;
  try {
    const handle = await fs.open(temp, 'wx');
    try {
      let received = 0;
      for await (const chunk of req.iterator({ destroyOnReturn: false })) {
        received += chunk.length;
        if (received > limit) throw new RequestError(413, 'Превышен допустимый размер файла.');
        await handle.writeFile(chunk);
      }
    } finally {
      await handle.close();
    }
    const { config } = readHeader(await filePart(temp));
    job = beginJob({ id: null });
    const item = await createExperiment(name, configFrom({ ...config, seconds: Math.min(config.seconds, 60) }));
    job.experiment = item.id;
    const localFile = path.join(item.directory, filename);
    await fs.rename(temp, localFile);
    temp = localFile;
    job.run = 'run-1';
    job.directory = path.join(item.directory, job.run);
    void execute(job, ['replay', path.basename(temp)]).then(async (ok) => {
      job.state = ok ? 'done' : 'failed';
      await fs.unlink(temp).catch((error) => console.error(error));
    });
    return { id: item.id, job: publicJob() };
  } catch (error) {
    if (job) {
      job.state = 'failed';
      job.log = error.message;
    }
    await fs.unlink(temp).catch(() => {});
    throw error;
  }
}

async function listSeries(item) {
  if (!item.editable) return [];
  const names = (await directories(item.directory)).filter((name) => /^series-[1-9]\d*$/.test(name));
  const available = await Promise.all(names.map(async (name) =>
    await regularFile(path.join(item.directory, name, 'series.json')) ? name : null));
  return available.filter(Boolean).sort((a, b) => b.localeCompare(a, 'en', { numeric: true }));
}

async function readSeries(item, id) {
  if (!(await listSeries(item)).includes(id)) throw new RequestError(404, 'Серия не найдена.');
  const file = path.join(item.directory, id, 'series.json');
  const data = JSON.parse(await fs.readFile(file, 'utf8'));
  data.id = id;
  if (!data.sweeps) {
    const { parameter, values, spacing = 'list', range } = data;
    data.sweeps = [{ parameter, values, spacing, range }];
    data.total = values.length * data.repeats;
    for (const row of data.rows) row.parameters = { [parameter]: row.value };
  }
  if (data.state === 'running' && !(lastJob?.experiment === item.id && lastJob.series === id && lastJob.state === 'running')) {
    data.state = 'interrupted';
  }
  return data;
}

function rangeValues(field, spacing, range, config) {
  const { start, end, count } = range ?? {};
  if (field.options || !Number.isInteger(count) || count < 2 || count > 100 ||
      !Number.isFinite(start) || !Number.isFinite(end) || start === end ||
      (spacing === 'logspace' && (start <= 0 || end <= 0))) {
    throw new RequestError(400, 'Укажите разные границы и от 2 до 100 точек. Для logspace обе границы должны быть положительными.');
  }
  for (const value of [start, end]) configFrom({ ...config, [field.key]: value });
  const from = spacing === 'logspace' ? Math.log10(start) : start;
  const to = spacing === 'logspace' ? Math.log10(end) : end;
  return Array.from({ length: count }, (_, i) => {
    if (i === 0) return start;
    if (i === count - 1) return end;
    const position = from + (to - from) * (i / (count - 1));
    const value = spacing === 'logspace' ? 10 ** position : position;
    if (field.step === 'any') return Math.min(Math.max(start, end), Math.max(Math.min(start, end), value));
    const step = field.step ?? 1;
    return field.min + Math.round((value - field.min) / step) * step;
  });
}

function parseSweep(input, config) {
  const { parameter, spacing = 'list', range } = input ?? {};
  const field = fields.find(({ key }) => key === parameter && key !== 'width' && key !== 'height');
  if (!field || !['list', 'linspace', 'logspace'].includes(spacing)) {
    throw new RequestError(400, 'Выберите параметр и способ задания значений.');
  }
  const values = spacing === 'list' ? input.values : rangeValues(field, spacing, range, config);
  if (Array.isArray(values) && new Set(values).size !== values.length) {
    throw new RequestError(400, 'Значения повторяются. Для дискретного параметра уменьшите число точек или расширьте диапазон.');
  }
  if (!Array.isArray(values) || values.length < 2 || values.length > 100) {
    throw new RequestError(400, 'Для каждого параметра укажите от 2 до 100 разных значений.');
  }
  for (const value of values) configFrom({ ...config, [parameter]: value });
  return { parameter, values, spacing, ...(spacing === 'list' ? {} : { range }) };
}

function seriesConfig(data) {
  const { repeats } = data ?? {};
  const config = configFrom(data?.config);
  const input = data.sweeps ?? [data];
  if (!Array.isArray(input) || input.length === 0 || !Number.isInteger(repeats) || repeats < 1 || repeats > 10) {
    throw new RequestError(400, 'Укажите хотя бы один изменяемый параметр и от 1 до 10 повторов.');
  }
  const sweeps = input.map((sweep) => parseSweep(sweep, config));
  const keys = new Set(sweeps.map(({ parameter }) => parameter));
  if (keys.size !== sweeps.length) throw new RequestError(400, 'Выберите каждый параметр только один раз.');
  if (keys.has('seed') && repeats !== 1) throw new RequestError(400, 'При переборе seed используйте один повтор.');
  const total = sweeps.reduce((count, sweep) => count * sweep.values.length, repeats);
  if (total > 100) throw new RequestError(400, `Получилось ${total} запусков. Уменьшите число комбинаций или повторов до 100 запусков.`);
  return { sweeps, repeats, total, config };
}

async function calculateSeries(job, item, series, file) {
  try {
    const combinations = series.sweeps.reduce((previous, { parameter, values }) => previous.flatMap(
      (parameters) => values.map((value) => ({ ...parameters, [parameter]: value }))), [{}]);
    for (const parameters of combinations) {
      for (let repeat = 0; repeat < series.repeats; ++repeat) {
        const seed = (series.config.seed + repeat) >>> 0;
        const config = { ...series.config, seed, ...parameters };
        const run = await nextNumber(item.directory, 'run');
        job.run = run;
        job.directory = path.join(item.directory, run);
        const changes = Object.entries(parameters).map(([key, value]) => `${key} = ${value}`).join(', ');
        job.log = `${job.series} · ${job.completed + 1} / ${job.total} · ${changes} · seed = ${config.seed}\n`;
        const ok = await execute(job, runArguments(config));
        const row = { parameters, seed: config.seed, run: ok ? run : null, error: ok ? null : job.log };
        if (ok) row.metrics = JSON.parse(await fs.readFile(path.join(job.directory, 'metrics.json'), 'utf8'));
        series.rows.push(row);
        job.completed = series.rows.length;
        await writeJson(file, series);
      }
    }
    series.state = series.rows.every(({ error }) => !error) ? 'done' : 'partial';
  } catch (error) {
    job.log += `\n${error.message}`;
    series.state = 'failed';
  }
  try {
    await fs.writeFile(path.join(path.dirname(file), 'series.csv'), seriesCsv(series), { flag: 'wx' });
    await writeJson(file, series);
    job.state = series.state === 'failed' ? 'failed' : 'done';
  } catch (error) {
    job.log += `\n${error.message}`;
    job.state = 'failed';
  }
}

async function startSeries(item, input) {
  if (!item.editable) throw new RequestError(400, 'Сначала создайте копию эксперимента.');
  const series = { ...seriesConfig(input), state: 'running', rows: [] };
  const job = beginJob(item);
  try {
    series.id = await nextNumber(item.directory, 'series');
    job.completed = 0;
    job.total = series.total;
    const directory = path.join(item.directory, series.id);
    await fs.mkdir(directory);
    const file = path.join(directory, 'series.json');
    await writeJson(file, series);
    job.series = series.id;
    void calculateSeries(job, item, series, file);
    return publicJob();
  } catch (error) {
    job.state = 'failed';
    job.log = error.message;
    throw error;
  }
}

function seriesCsv(series) {
  const keys = metrics.map(({ key }) => key);
  const parameters = series.sweeps.map(({ parameter }) => parameter);
  const rows = series.rows.map((row) => [...parameters.map((key) => row.parameters[key]), row.seed, row.run,
    row.metrics?.goal ?? row.parameters.goal ?? series.config.goal ?? 'mass', row.metrics?.stop ?? 'error',
    ...keys.map((key) => row.metrics?.[key])].join(','));
  return [[...parameters.map((key) => `param_${key}`), 'seed', 'run', 'goal', 'stop', ...keys].join(','), ...rows, ''].join('\n');
}

function sendSeriesCsv(res, series) {
  res.writeHead(200, { 'Content-Type': 'text/csv; charset=utf-8', 'Content-Disposition': `attachment; filename="${series.id}.csv"` });
  res.end(seriesCsv(series));
}

async function sendFile(res, file, type) {
  if (!await regularFile(file)) throw new RequestError(404, 'Файл не найден.');
  const handle = await fs.open(file, 'r');
  res.setHeader('Content-Type', type);
  await pipeline(handle.createReadStream(), res);
}

async function route(req, res, origin) {
  if (req.headers.host !== new URL(origin).host || (req.headers.origin && req.headers.origin !== origin)) {
    throw new RequestError(403, 'Откройте интерфейс по локальному адресу из терминала.');
  }
  if (req.method !== 'GET' && req.headers['x-dla-ui'] !== '1') {
    throw new RequestError(403, 'Запрос должен исходить из интерфейса DLA.');
  }
  const { pathname, searchParams } = new URL(req.url, origin);
  const id = searchParams.get('id');
  if (req.method === 'GET') {
    if (Object.hasOwn(pages, pathname)) {
      const [name, type] = pages[pathname];
      return sendFile(res, path.join(__dirname, 'public', name), type);
    }
    if (pathname === '/api/catalog') return sendJson(res, { groups, metrics, experiments: (await catalog()).map(publicItem) });
    if (pathname === '/api/status') return sendJson(res, publicJob());
    if (pathname === '/api/experiment') {
      const item = await experiment(id);
      const runs = await runFolders(item);
      const config = item.editable
        ? { ...defaults, ...JSON.parse(await fs.readFile(path.join(item.directory, 'config.json'), 'utf8')) }
        : (await readRun(item.directory)).config;
      return sendJson(res, { ...publicItem(item), config, runs: runs.map(({ id, name }) => ({ id, name })), series: await listSeries(item) });
    }
    if (pathname === '/api/series' || pathname === '/api/series.csv') {
      const data = await readSeries(await experiment(id), searchParams.get('series'));
      return pathname.endsWith('.csv') ? sendSeriesCsv(res, data) : sendJson(res, data);
    }
    if (pathname === '/api/run' || pathname === '/artifact') {
      const run = await findRun(await experiment(id), searchParams.get('run'));
      if (pathname === '/api/run') return sendJson(res, await readRun(run.directory));
      const name = searchParams.get('file');
      if (!Object.hasOwn(artifacts, name)) throw new RequestError(404, 'Файл не найден.');
      if (name === 'replay.html') {
        res.setHeader('Content-Security-Policy', "sandbox allow-scripts allow-downloads; default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data: blob:");
      }
      if (name !== 'replay.html' && name !== 'cluster.svg') res.setHeader('Content-Disposition', `attachment; filename="${name}"`);
      return sendFile(res, path.join(run.directory, name), artifacts[name]);
    }
  }
  if (req.method === 'POST' && pathname === '/api/create') {
    const data = await jsonBody(req);
    const item = await createExperiment(data?.name, configFrom(data?.config ?? defaults));
    return sendJson(res, { id: item.id }, 201);
  }
  if (req.method === 'POST' && pathname === '/api/import') {
    return sendJson(res, await importRun(req, searchParams.get('name')), 202);
  }
  if (req.method === 'PUT' && pathname === '/api/config') {
    const item = await experiment(id);
    if (!item.editable) throw new RequestError(400, 'Сначала создайте копию эксперимента.');
    const config = configFrom(await jsonBody(req));
    if (lastJob?.experiment === id && lastJob.state === 'running') throw new RequestError(409, 'Дождитесь завершения текущего запуска.');
    await writeConfig(item.directory, config);
    return sendJson(res, { saved: true });
  }
  if (req.method === 'POST' && pathname === '/api/run') {
    return sendJson(res, await startRun(await experiment(id), configFrom(await jsonBody(req))), 202);
  }
  if (req.method === 'POST' && pathname === '/api/series') {
    return sendJson(res, await startSeries(await experiment(id), await jsonBody(req)), 202);
  }
  throw new RequestError(404, 'Страница не найдена.');
}

async function main() {
  const port = Number(cli.port ?? 8765);
  if (!Number.isInteger(port) || port < 0 || port > 65535) throw new Error('Invalid port.');
  await fs.access(executable);
  await fs.mkdir(managed, { recursive: true });
  let origin;
  const server = http.createServer((req, res) => {
    res.setHeader('Cache-Control', 'no-store');
    res.setHeader('X-Content-Type-Options', 'nosniff');
    route(req, res, origin).catch((error) => {
      if (!error.status) console.error(error);
      if (res.headersSent) return res.destroy();
      sendJson(res, { error: error.status ? error.message : 'Ошибка локального сервера. Проверьте терминал.' }, error.status ?? 500);
    });
  });
  server.on('error', (error) => {
    console.error(error.message);
    process.exitCode = 1;
  });
  server.listen(port, '127.0.0.1', () => {
    origin = `http://127.0.0.1:${server.address().port}`;
    console.log(`DLA Laboratory: ${origin}`);
    console.log(`Experiments: ${managed}`);
  });
}

main().catch((error) => {
  console.error(error.message);
  process.exitCode = 1;
});
