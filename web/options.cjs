const choices = (values) => values.map(([value, label]) => ({ value, label }));

module.exports = [
  { label: 'Начальное состояние', fields: [
    { key: 'goal', label: 'Цель остановки', value: 'mass', options: choices([
      ['mass', 'Масса'], ['time', 'Время'], ['radius', 'Максимальный радиус'], ['gyration', 'Радиус инерции'],
    ]) },
    { key: 'particles', label: 'Целевая масса', value: 1000, min: 1, max: 10000000 },
    { key: 'goal-value', label: 'Целевой радиус, клетки', value: 25, min: Number.MIN_VALUE, max: 4096, step: 'any' },
    { key: 'seed', label: 'Seed', value: 42, min: 0, max: 4294967295 },
    { key: 'seed-count', label: 'Начальные точки', value: 1, min: 0, max: 10000000 },
    { key: 'seed-radius', label: 'Радиус начального диска', value: 0, min: 0, max: 2048 },
  ] },
  { label: 'Область и движение', fields: [
    { key: 'side', label: 'Сторона решётки', value: 401, min: 21, max: 4097, step: 2 },
    { key: 'area', label: 'Форма области', value: 'adaptive-square', options: choices([
      ['adaptive-square', 'Адаптивный квадрат'], ['square', 'Квадрат'],
      ['circle', 'Круг'], ['half-plane', 'Адаптивная полуплоскость'],
      ['fixed-half-plane', 'Фиксированная полуплоскость'],
    ]) },
    { key: 'boundary', label: 'Поведение на границе', value: 'restart', options: choices([
      ['restart', 'Перезапуск'], ['reflect', 'Отражение'], ['stick', 'Прилипание'],
    ]) },
    { key: 'launch', label: 'Кольцо запуска', value: 'circle', options: choices([
      ['circle', 'Круговое'], ['square', 'Квадратное'],
    ]) },
    { key: 'stick-probability', label: 'Вероятность прилипания', value: 1, min: 0, max: 1, step: 'any' },
    { key: 'gap', label: 'Отступ запуска', value: 5, min: 2, max: 2047 },
    { key: 'margin', label: 'Отступ внешней границы', value: 24, min: 1, max: 4097 },
  ] },
  { label: 'Лимиты и экспорт', fields: [
    { key: 'steps', label: 'Шагов на попытку', value: 100000, min: 1, max: 1000000000 },
    { key: 'attempts', label: 'Число попыток', value: 100000, min: 1, max: 10000000 },
    { key: 'seconds', label: 'Время, с', value: 30, min: Number.MIN_VALUE, max: 60, step: 'any' },
    { key: 'width', label: 'Ширина изображения, px', value: 1920, min: 64, max: 7680 },
    { key: 'height', label: 'Высота изображения, px', value: 1080, min: 64, max: 7680 },
  ] },
];

module.exports.metrics = [
  ['mass', 'Масса кластера'], ['radius', 'Максимальный радиус'],
  ['mean_steps', 'Средняя длина траектории, шаги'],
  ['mean_steps_attached', 'Средняя длина успешной траектории, шаги'],
  ['mean_steps_failed', 'Средняя длина неудачной траектории, шаги'],
  ['min_steps', 'Кратчайшая траектория, шаги'], ['max_steps', 'Длиннейшая траектория, шаги'],
  ['std_steps', 'Стандартное отклонение длин, шаги'],
  ['fractal_dimension', 'Размерность по росту массы'],
  ['box_counting_dimension', 'Размерность box-counting'], ['gyration', 'Радиус инерции'],
  ['failed_fraction', 'Доля неудачных попыток'], ['anisotropy', 'Анизотропия роста'],
  ['density', 'Плотность кластера'], ['elapsed', 'Время расчёта, с'],
].map(([key, label]) => ({ key, label }));
