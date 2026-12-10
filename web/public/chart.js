'use strict';

function decimalAxis(min, max, capacity) {
  if (min === max) {
    const pad = (Math.abs(min) || 1) * .1;
    min = min >= 0 ? Math.max(0, min-pad) : min-pad;
    max += pad;
  }
  const rough = Math.max(Number.MIN_VALUE, (max - min) / Math.max(1, capacity - 1));
  const exponent = Math.ceil(Math.log10(rough));
  const step = 10 ** exponent;
  const first = Math.floor(min / step);
  const last = Math.ceil(max / step);
  const ticks = Array.from({ length: last - first + 1 }, (_, i) => {
    const value = (first + i) * step;
    return { position: value, label: decimalTick(value, exponent) };
  });
  return { low: first * step, high: last * step, ticks, position: (value) => value };
}

function decimalTick(value, stepExponent) {
  if (value === 0) return '0';
  const magnitude = Math.abs(value);
  if (magnitude < .001 || magnitude >= 100000) {
    const exponent = Math.floor(Math.log10(magnitude));
    const digits = Math.min(15, Math.max(0, exponent - stepExponent));
    return value.toExponential(digits).replace('e+', 'e');
  }
  return value.toLocaleString('ru', { maximumFractionDigits: Math.max(0, -stepExponent) });
}

function logarithmicAxis(min, max, capacity) {
  let low = Math.floor(Math.log10(min));
  let high = Math.ceil(Math.log10(max));
  if (low === high) { low--; high++; }
  const step = Math.max(1, Math.ceil((high - low) / Math.max(1, capacity - 1)));
  const ticks = [];
  for (let exponent = low; exponent <= high; exponent += step) {
    const superscript = String(exponent).replace(/./g, (c) => c === '-' ? '⁻' : '⁰¹²³⁴⁵⁶⁷⁸⁹'[Number(c)]);
    ticks.push({ position: exponent, label: `10${superscript}` });
  }
  return { low, high, ticks, position: Math.log10 };
}

function categoryAxis(values, labelValue) {
  const ticks = values.map((value, i) => ({ position: i, label: labelValue(value) }));
  return { low: 0, high: values.length - 1, ticks, position: (value) => values.indexOf(value) };
}

function drawSeriesChart(canvas, values, rows, key, options) {
  const grouped = new Map(values.map((value) => [value, []]));
  for (const row of rows) {
    const metric = row.metrics?.[key];
    if (Number.isFinite(metric)) grouped.get(row.value)?.push(metric * options.yFactor);
  }
  const measured = [...grouped].filter(([, column]) => column.length);
  if (!measured.length) return false;
  const width = canvas.clientWidth;
  const height = canvas.clientHeight;
  if (width === 0 || height === 0) return false;
  const dpr = window.devicePixelRatio || 1;
  canvas.width = Math.round(width * dpr);
  canvas.height = Math.round(height * dpr);
  const ctx = canvas.getContext('2d');
  ctx.scale(dpr, dpr);
  ctx.fillStyle = '#fffefa';
  ctx.fillRect(0, 0, width, height);

  const numeric = typeof values[0] === 'number';
  const ordered = numeric ? [...values].sort((a, b) => a - b) : values;
  const samples = measured.flatMap(([, column]) => column);
  const observedX = measured.map(([value]) => value);
  const top = options.subtitle ? 31 : 14, bottom = height - 57;
  const yAxis = decimalAxis(Math.min(...samples), Math.max(...samples), Math.floor((bottom-top)/34));
  ctx.font = '12px system-ui';
  const yLabelWidth = Math.max(...yAxis.ticks.map(({ label }) => ctx.measureText(label).width));
  const left = Math.min(yLabelWidth + 40, width / 3), right = width - 18;
  const tickCapacity = Math.max(2, Math.floor((right-left) / 80));
  const numericAxis = options.logX ? logarithmicAxis : decimalAxis;
  const xAxis = numeric ? numericAxis(Math.min(...observedX), Math.max(...observedX), tickCapacity)
    : categoryAxis(ordered, options.labelValue);
  const x = (position) => left + (right-left) * (position-xAxis.low) / (xAxis.high-xAxis.low);
  const y = (value) => bottom - (bottom-top) * (value-yAxis.low) / (yAxis.high-yAxis.low);

  ctx.fillStyle = '#536762';
  ctx.strokeStyle = '#dce3db';
  ctx.textAlign = 'right';
  ctx.textBaseline = 'middle';
  for (const { position, label } of yAxis.ticks) {
    const at = y(position);
    ctx.beginPath(); ctx.moveTo(left, at); ctx.lineTo(right, at); ctx.stroke();
    ctx.fillText(label, left-7, at, left-29);
  }
  let labelEnd = -Infinity;
  ctx.textAlign = 'center';
  for (const { position, label } of xAxis.ticks) {
    const at = x(position);
    const labelWidth = Math.min(90, ctx.measureText(label).width);
    const center = Math.max(labelWidth / 2 + 4, Math.min(width - labelWidth / 2 - 4, at));
    if (center - labelWidth / 2 < labelEnd + 8) continue;
    ctx.beginPath(); ctx.moveTo(at, bottom); ctx.lineTo(at, bottom + 4); ctx.stroke();
    ctx.fillText(label, center, bottom+15, labelWidth);
    labelEnd = center + labelWidth / 2;
  }
  ctx.strokeStyle = '#9bafa3';
  ctx.beginPath(); ctx.moveTo(left, top); ctx.lineTo(left, bottom); ctx.lineTo(right, bottom); ctx.stroke();
  ctx.fillStyle = '#172a27';
  ctx.font = '600 13px system-ui';
  ctx.fillText(options.xTitle, (left+right)/2, height-14, right-left);
  if (options.subtitle) ctx.fillText(options.subtitle, (left+right)/2, 12, right-left);
  ctx.save();
  ctx.translate(13, (top+bottom)/2);
  ctx.rotate(-Math.PI/2);
  ctx.fillText(options.yTitle, 0, 0, bottom-top+15);
  ctx.restore();

  let previous = null;
  for (const value of ordered) {
    const column = grouped.get(value);
    if (!column.length) { previous = null; continue; }
    const center = [x(xAxis.position(value)), y(column.reduce((a,b) => a+b, 0) / column.length)];
    ctx.fillStyle = '#82b5a2';
    for (const metric of column) {
      ctx.beginPath(); ctx.arc(center[0], y(metric), 3, 0, 2*Math.PI); ctx.fill();
    }
    ctx.strokeStyle = '#136753';
    ctx.fillStyle = '#136753';
    if (previous) {
      ctx.beginPath(); ctx.moveTo(...previous); ctx.lineTo(...center); ctx.stroke();
    }
    ctx.beginPath(); ctx.arc(...center, 4, 0, 2*Math.PI); ctx.fill();
    previous = center;
  }
  return true;
}
