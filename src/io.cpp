#include "dla/io.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace dla {
namespace {

std::ofstream output(const fs::path& p) {
  std::ofstream stream(p, std::ios::binary);
  if (!stream) throw std::runtime_error("Cannot write: " + p.string());
  stream.imbue(std::locale::classic());
  stream.exceptions(std::ios::badbit | std::ios::failbit);
  return stream;  // std::ofstream is movable, not copyable (RAII).
}

void expect(std::istream& in, const std::string& expected) {
  std::string token;
  if (!(in >> token) || token != expected) {
    throw std::runtime_error("Expected token: " + expected);
  }
}

std::string probabilityText(double probability) {
  char text[32];
  const auto [end, error] =
      std::to_chars(text, text + sizeof(text), probability);
  if (error != std::errc{}) {
    throw std::runtime_error("Cannot format stick probability");
  }
  return std::string(text, end);
}

struct LinearFit {
  std::size_t count = 0;
  double sum_x = 0, sum_y = 0, sum_xx = 0, sum_xy = 0;

  void add(double x, double y) {
    ++count;
    sum_x += x;
    sum_y += y;
    sum_xx += x * x;
    sum_xy += x * y;
  }

  std::optional<double> slope() const {
    if (count < 3) return std::nullopt;
    const double n = static_cast<double>(count);
    return (n * sum_xy - sum_x * sum_y) / (n * sum_xx - sum_x * sum_x);
  }
};

struct GrowthFit {
  LinearFit fit;
  double first_radius = 0, last_radius = 0;

  void add(double radius, std::size_t mass) {
    if (radius <= last_radius) return;
    if (fit.count == 0) first_radius = radius;
    last_radius = radius;
    fit.add(std::log(radius), std::log(static_cast<double>(mass)));
  }

  std::optional<double> dimension() const {
    return last_radius >= 2 * first_radius ? fit.slope() : std::nullopt;
  }
};

struct BoxScale {
  int size;
  std::size_t occupied;

  bool useInFit() const { return size >= 2 && occupied >= 4; }
};

std::vector<BoxScale> countBoxes(const std::vector<Point>& points, Point lower,
                                 Point upper) {
  std::vector<BoxScale> scales{{1, points.size()}};
  const int span = std::max(upper.x - lower.x, upper.y - lower.y);
  for (int size = 2; size / 2 <= span; size *= 2) {
    const int columns = (upper.x - lower.x) / size + 1;
    const int rows = (upper.y - lower.y) / size + 1;
    std::vector<unsigned char> occupied(columns * rows, 0);
    std::size_t count = 0;
    for (Point point : points) {
      const int x = (point.x - lower.x) / size;
      const int y = (point.y - lower.y) / size;
      auto& box = occupied[y * columns + x];
      count += box == 0;
      box = 1;
    }
    scales.push_back({size, count});
  }
  return scales;
}

struct LengthStats {
  std::size_t count = 0;
  std::uint64_t shortest = 0, longest = 0;
  double mean = 0, sum_squared_deltas = 0;

  void add(std::uint64_t steps) {
    shortest = count == 0 ? steps : std::min(shortest, steps);
    longest = std::max(longest, steps);
    const double delta = static_cast<double>(steps) - mean;
    mean += delta / static_cast<double>(++count);
    sum_squared_deltas += delta * (static_cast<double>(steps) - mean);
  }
};

void writeMetrics(const Experiment& e, const Cluster& cluster,
                  const GrowthFit& fit, const LengthStats& all,
                  const LengthStats& attached, const LengthStats& failed,
                  const fs::path& file) {
  std::optional<double> anisotropy, density;
  std::vector<BoxScale> scales;
  const auto& points = cluster.points();
  if (!points.empty()) {
    Point lower = points.front(), upper = lower;
    double sum_x = 0, sum_y = 0, sum_xx = 0, sum_yy = 0, sum_xy = 0;
    for (Point point : points) {
      lower.x = std::min(lower.x, point.x);
      lower.y = std::min(lower.y, point.y);
      upper.x = std::max(upper.x, point.x);
      upper.y = std::max(upper.y, point.y);
      const double x = point.x, y = point.y;
      sum_x += x;
      sum_y += y;
      sum_xx += x * x;
      sum_yy += y * y;
      sum_xy += x * y;
    }
    const double mass = static_cast<double>(points.size());
    density = mass / ((upper.x - lower.x + 1) * (upper.y - lower.y + 1));
    scales = countBoxes(points, lower, upper);
    const double xx = sum_xx - sum_x * sum_x / mass;
    const double yy = sum_yy - sum_y * sum_y / mass;
    const double xy = sum_xy - sum_x * sum_y / mass;
    if (xx + yy > 0) {
      anisotropy =
          std::clamp(std::hypot(xx - yy, 2 * xy) / (xx + yy), 0.0, 1.0);
    }
  }

  LinearFit box_fit;
  for (const auto& scale : scales) {
    if (scale.useInFit()) {
      box_fit.add(-std::log(scale.size),
                  std::log(static_cast<double>(scale.occupied)));
    }
  }

  auto out = output(file);
  out << std::setprecision(std::numeric_limits<double>::max_digits10) << "{\n";
  const auto field = [&](const char* key, std::optional<double> value) {
    out << "  \"" << key << "\": ";
    if (value)
      out << *value;
    else
      out << "null";
    out << ",\n";
  };
  const auto when = [](bool has_data, double value) -> std::optional<double> {
    return has_data ? std::optional(value) : std::nullopt;
  };
  field("mass", static_cast<double>(cluster.mass()));
  field("radius", cluster.radius());
  field("gyration", cluster.gyrationRadius());
  field("attempts", static_cast<double>(all.count));
  field("failed_attempts", static_cast<double>(failed.count));
  field("failed_fraction",
        when(all.count > 0,
             all.count ? static_cast<double>(failed.count) / all.count : 0.0));
  field("mean_steps", when(all.count > 0, all.mean));
  field("min_steps", when(all.count > 0, static_cast<double>(all.shortest)));
  field("max_steps", when(all.count > 0, static_cast<double>(all.longest)));
  field("std_steps",
        when(all.count > 0,
             all.count
                 ? std::sqrt(std::max(0.0, all.sum_squared_deltas) / all.count)
                 : 0.0));
  field("mean_steps_attached", when(attached.count > 0, attached.mean));
  field("mean_steps_failed", when(failed.count > 0, failed.mean));
  field("fractal_dimension", fit.dimension());
  field("fractal_samples", static_cast<double>(fit.fit.count));
  field("box_counting_dimension", box_fit.slope());
  field("box_counting_samples", static_cast<double>(box_fit.count));
  field("anisotropy", anisotropy);
  field("density", density);
  field("elapsed", e.elapsed_seconds);
  out << "  \"box_counting_scales\": [";
  const char* separator = "";
  for (const auto& scale : scales) {
    out << separator << "{\"size\": " << scale.size
        << ", \"occupied\": " << scale.occupied
        << ", \"used\": " << (scale.useInFit() ? "true" : "false") << '}';
    separator = ", ";
  }
  out << "],\n";
  out << "  \"goal\": \"" << name(e.config.goal) << "\",\n"
      << "  \"stop\": \"" << name(e.stop) << "\"\n}\n";
  out.close();
}

void writeTables(const Experiment& e, const fs::path& dir) {
  auto growth = output(dir / "growth.csv");
  auto trajectories = output(dir / "trajectories.csv");
  growth << "mass,radius,radius_gyration,attempt_index,steps_total\n";
  trajectories << "attempt,mass_before,outcome,steps,x,y\n";
  Cluster cluster(e.config, e.initial_points);
  LengthStats all, attached, failed;
  GrowthFit fit;
  fit.last_radius = cluster.radius();
  growth << std::setprecision(12) << cluster.mass() << ',' << cluster.radius()
         << ',' << cluster.gyrationRadius() << ",0,0\n";
  std::uint64_t total_steps = 0;
  for (std::size_t i = 0; i < e.attempts.size(); ++i) {
    const auto& a = e.attempts[i];
    total_steps += a.steps;
    all.add(a.steps);
    trajectories << i + 1 << ',' << cluster.mass() << ',' << name(a.outcome)
                 << ',' << a.steps << ',';
    if (a.outcome == Outcome::Attached) {
      attached.add(a.steps);
      trajectories << a.point.x << ',' << a.point.y;
      cluster.attach(a.point);
      fit.add(cluster.radius(), cluster.mass());
      growth << cluster.mass() << ',' << cluster.radius() << ','
             << cluster.gyrationRadius() << ',' << i + 1 << ',' << total_steps
             << '\n';
    } else {
      failed.add(a.steps);
      trajectories << ',';
    }
    trajectories << '\n';
  }
  growth.close();
  trajectories.close();
  writeMetrics(e, cluster, fit, all, attached, failed, dir / "metrics.json");
}

int viewExtent(const Cluster& cluster, const Config& config) {
  if (effectiveArea(config) == Area::AdaptiveSquare) {
    return std::max(5, cluster.maxAbs() + 4);
  }
  return config.side / 2 + 2;
}

void writeSvg(const Cluster& cluster, const Config& config, const fs::path& p,
              ImageOptions image) {
  auto out = output(p);
  const int half = viewExtent(cluster, config);
  const int side = 2 * half + 1;
  out << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << image.width
      << "\" height=\"" << image.height << "\" viewBox=\"" << -half - 0.5 << ' '
      << -half - 0.5 << ' ' << side << ' ' << side
      << "\" preserveAspectRatio=\"xMidYMid meet\" "
         "shape-rendering=\"crispEdges\">\n";
  out << "<rect x=\"" << -half - 0.5 << "\" y=\"" << -half - 0.5
      << "\" width=\"" << side << "\" height=\"" << side
      << "\" fill=\"#101827\"/>\n";
  const Area area = effectiveArea(config);
  if (area != Area::AdaptiveSquare) {
    const double edge = config.side / 2 + 0.5;
    const char* wall =
        config.boundary == Boundary::Stick ? "#4fd1b0" : "#64748b";
    out << "<g fill=\"none\" stroke-width=\"0.6\">\n";
    if (area == Area::Circle) {
      out << "<circle cx=\"0\" cy=\"0\" r=\"" << edge << "\" stroke=\"" << wall
          << "\"/>\n";
    } else {
      const bool half_plane = isHalfPlane(area);
      const double top =
          half_plane ? halfPlaneHeight(config, cluster.maxY()) + 0.5 : edge;
      out << "<rect x=\"" << -edge << "\" y=\"" << -top << "\" width=\""
          << 2 * edge << "\" height=\"" << (half_plane ? top + 0.5 : 2 * edge)
          << "\" stroke=\"" << (half_plane ? "#64748b" : wall) << "\"/>\n";
      if (half_plane && config.boundary == Boundary::Stick) {
        out << "<path d=\"M " << -edge << " 0.5 H " << edge << "\" stroke=\""
            << wall << "\"/>\n";
      }
    }
    out << "</g>\n";
  }
  for (std::size_t i = 0; i < cluster.mass(); ++i) {
    const auto point = cluster.points()[i];
    const auto hue = 220.0 - 160.0 * static_cast<double>(i) /
                                 static_cast<double>(std::max<std::size_t>(
                                     1, cluster.mass() - 1));
    out << "<rect x=\"" << point.x - 0.5 << "\" y=\"" << -point.y - 0.5
        << "\" width=\"1\" height=\"1\" fill=\"hsl(" << hue
        << ",85%,65%)\"/>\n";
  }
  out << "</svg>\n";
  out.close();
}

void writeReplay(const Cluster& cluster, const Experiment& e, const fs::path& p,
                 ImageOptions image) {
  auto out = output(p);
  out << R"HTML(<!doctype html>
<html lang="ru">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>DLA — просмотр эксперимента</title>
<style>
*{box-sizing:border-box}body{font:16px system-ui,sans-serif;background:#0e1220;color:#edf2fb;margin:0;padding:24px}
main{max-width:1100px;margin:auto}h1{font-size:25px;margin:0 0 8px}
small{color:#9daec6}section{display:flex;gap:10px;flex-wrap:wrap;align-items:center;margin:14px 0}
button,select{color:#edf2fb;background:#26344a;border:1px solid #485971;padding:8px 12px;border-radius:8px;font:inherit;cursor:pointer}
button:hover{background:#3a506d}button:focus-visible,select:focus-visible,input:focus-visible{outline:2px solid #4fd1b0}
#play{background:#137a67}label{font-size:13px;color:#b5c4d9}
#frame{width:100%;accent-color:#4fd1b0}#view{display:block;width:100%;height:auto;background:#101827;border:1px solid #354158;border-radius:10px;image-rendering:pixelated}
#view{cursor:grab;touch-action:none}#view:active{cursor:grabbing}
.stats{display:grid;grid-template-columns:repeat(auto-fit,minmax(135px,1fr));gap:10px;margin:12px 0}
.stats div{background:#1b2537;padding:10px;border-radius:8px}.stats b{display:block;font-size:20px}
@media(max-width:600px){body{padding:12px}h1{font-size:20px}}
</style>
<main>
<h1>Диффузионно-ограниченная агрегация</h1>
<small>Реальные данные C++-симуляции. Воспроизведение сохранённых событий присоединения.</small>
<div class="stats"><div><small>Масса</small><b id="mass">—</b></div><div><small>Радиус</small><b id="radius">—</b></div><div><small>Seed</small><b id="seed">—</b></div><div><small>Вероятность прилипания</small><b id="stick-probability" style="overflow-wrap:anywhere">—</b></div><div><small>Причина остановки</small><b id="stop" style="font-size:16px">—</b></div></div>
<small id="time-limit-note" hidden></small>
<canvas id="view" aria-label="Изображение кластера"></canvas>
<section><button id="play">▶ Воспроизвести</button><button id="first">В начало</button><button id="last">В конец</button>
<label>Скорость <select id="speed"><option value="20">20/с</option><option value="100" selected>100/с</option><option value="500">500/с</option><option value="2000">2000/с</option></select></label>
<label>Цвет <select id="palette"><option value="age">Эпоха роста</option><option value="mono">Чёрно-белый</option></select></label></section>
<label for="frame">Число занятых клеток (включая начальные)</label>
<input id="frame" type="range" value="0" min="0" max="0" aria-label="Положение воспроизведения">
<section><button id="plus">Приблизить</button><button id="minus">Отдалить</button><button id="left">←</button><button id="right">→</button><button id="up">↑</button><button id="down">↓</button><button id="fit">Сброс вида</button><button id="save">Сохранить PNG</button></section>
<small>Масштабируй колёсиком и перетаскивай изображение мышью. Щелчок перемещает центр. PNG сохраняет текущий кадр, масштаб и цветовую схему.</small>
</main>
<script>
const points = [)HTML";
  for (std::size_t i = 0; i < cluster.mass(); ++i) {
    const auto point = cluster.points()[i];
    if (i != 0) out << ',';
    out << '[' << point.x << ',' << point.y << ']';
  }
  out << "];\nconst seed = " << e.config.seed << ";\n";
  out << "const stickProbability = "
      << probabilityText(e.config.stick_probability) << ";\n";
  out << "const stop = '" << name(e.stop) << "';\n";
  out << "const goal = '" << name(e.config.goal) << "';\n";
  out << "const width = " << image.width << ", height = " << image.height
      << ";\nconst extent = " << viewExtent(cluster, e.config) << ";\n";
  out << "const initialMass = " << e.initial_points.size()
      << ";\nconst area = '" << name(effectiveArea(e.config))
      << "', edge = " << e.config.side / 2 + 0.5 << ", sticky = "
      << (e.config.boundary == Boundary::Stick ? "true" : "false") << ";\n";
  out << "const heightPadding = " << e.config.launch_gap + e.config.escape_margin << ";\n";
  out << R"HTML(
const $=id=>document.getElementById(id);
const canvas=$('view'), ctx=canvas.getContext('2d');
canvas.width=width; canvas.height=height;
const frame=$('frame'); frame.min=initialMass; frame.max=points.length; frame.value=points.length;
$('play').disabled=initialMass===points.length;
$('seed').textContent=seed;
$('stick-probability').textContent=stickProbability;
const goalNames={mass:'Целевая масса',time:'Целевое время',radius:'Целевой радиус',gyration:'Целевой радиус инерции'};
$('stop').textContent={target:goalNames[goal],area_limit:'Предел области',attempt_limit:'Лимит запусков',time_limit:'Лимит времени'}[stop] || stop;
let zoom=1, cx=0, cy=0, playing=false, previous=0, credit=0, animation=0;
const radii=[], tips=[]; let maxR=0, tip=0;
for(const [x,y] of points){maxR=Math.max(maxR,Math.hypot(x,y));radii.push(maxR);tip=Math.max(tip,y);tips.push(tip)}
if(stop==='time_limit'||(stop==='target'&&goal==='time')){
  const note=$('time-limit-note');
  note.hidden=false;
  const reason=stop==='target'?'Достигнуто целевое время.':'Достигнут лимит времени.';
  note.textContent=`${reason} Добавлено клеток: ${points.length-initialMass}. В кадре сохранено клеток: ${points.length}.`;
  if(points.length){
    let [minX,minY]=points[0], maxX=minX, maxY=minY;
    for(const [x,y] of points){
      minX=Math.min(minX,x);maxX=Math.max(maxX,x);
      minY=Math.min(minY,y);maxY=Math.max(maxY,y);
    }
    const half=Math.max(5,Math.max(maxX-minX,maxY-minY)/2+4);
    const fittedZoom=(2*extent+1)/(2*half+1);
    if(fittedZoom>1){zoom=fittedZoom;cx=(minX+maxX)/2;cy=(minY+maxY)/2}
  }
}
const maxZoom=Math.max(64,zoom*4);
function scale(){return Math.min(width,height)/(2*extent+1)*zoom}
function drawWalls(s,n){
  if(area==='adaptive-square')return;
  const x=width/2-cx*s, y=height/2+cy*s, r=edge*s;
  ctx.lineWidth=Math.max(1,.6*s);
  ctx.strokeStyle=sticky?'#4fd1b0':'#64748b';
  if(area==='circle'){
    ctx.beginPath();ctx.arc(x,y,r,0,2*Math.PI);ctx.stroke();
  }else if(area==='half-plane'||area==='fixed-half-plane'){
    const bottom=y+.5*s;
    const top=area==='half-plane'?Math.min(edge,(tips[n-1]??0)+heightPadding+.5)*s:r;
    ctx.strokeStyle='#64748b';ctx.strokeRect(x-r,y-top,2*r,top+.5*s);
    if(sticky){ctx.strokeStyle='#4fd1b0';ctx.beginPath();ctx.moveTo(x-r,bottom);ctx.lineTo(x+r,bottom);ctx.stroke()}
  }else{
    ctx.strokeRect(x-r,y-r,2*r,2*r);
  }
}
function draw(){
  const n=Number(frame.value), s=scale(), mono=$('palette').value==='mono';
  ctx.fillStyle=mono?'#ffffff':'#101827';ctx.fillRect(0,0,width,height);
  drawWalls(s,n);
  for(let i=0;i<n;i++){
    const [x,y]=points[i], px=width/2+(x-cx-.5)*s, py=height/2-(y-cy+.5)*s;
    ctx.fillStyle=mono?'#101010':'hsl('+(220-160*i/Math.max(1,points.length-1))+',85%,65%)';
    ctx.fillRect(Math.round(px),Math.round(py),Math.max(1,Math.round(px+s)-Math.round(px)),Math.max(1,Math.round(py+s)-Math.round(py)));
  }
  $('mass').textContent=n.toLocaleString('ru-RU');$('radius').textContent=(radii[n-1]??0).toFixed(2);
}
function pause(){playing=false;cancelAnimationFrame(animation);$('play').textContent='▶ Воспроизвести'}
function tick(now){
  if(!playing)return;
  if(previous)credit+=Math.min(.2,(now-previous)/1000)*Number($('speed').value);
  previous=now;
  const steps=Math.floor(credit);credit-=steps;
  if(steps>0){frame.value=Math.min(points.length,Number(frame.value)+steps);draw()}
  if(Number(frame.value)===points.length){pause();return}
  animation=requestAnimationFrame(tick);
}
$('play').onclick=()=>{if(initialMass===points.length)return;if(playing){pause();return}if(Number(frame.value)===points.length){frame.value=initialMass;draw()}
  previous=0;credit=0;playing=true;$('play').textContent='⏸ Пауза';animation=requestAnimationFrame(tick)};
$('first').onclick=()=>{pause();frame.value=initialMass;draw()};
$('last').onclick=()=>{pause();frame.value=points.length;draw()};
frame.oninput=()=>{pause();draw()};$('palette').onchange=draw;
$('plus').onclick=()=>{zoom=Math.min(maxZoom,zoom*1.4);draw()};
$('minus').onclick=()=>{zoom=Math.max(.2,zoom/1.4);draw()};
$('left').onclick=()=>{cx-=extent/(4*zoom);draw()};
$('right').onclick=()=>{cx+=extent/(4*zoom);draw()};
$('up').onclick=()=>{cy+=extent/(4*zoom);draw()};
$('down').onclick=()=>{cy-=extent/(4*zoom);draw()};
$('fit').onclick=()=>{zoom=1;cx=cy=0;draw()};
function canvasPoint(event){
  const r=canvas.getBoundingClientRect();
  return [(event.clientX-r.left)*width/r.width,(event.clientY-r.top)*height/r.height];
}
canvas.addEventListener('wheel',event=>{
  event.preventDefault();
  const oldScale=scale(), [x,y]=canvasPoint(event);
  const unit=event.deltaMode===1?16:event.deltaMode===2?canvas.clientHeight:1;
  zoom=Math.max(.2,Math.min(maxZoom,zoom*Math.exp(-event.deltaY*unit*.002)));
  const shift=1/oldScale-1/scale();
  cx+=(x-width/2)*shift;cy-=(y-height/2)*shift;
  draw();
},{passive:false});
let drag=null;
canvas.onpointerdown=event=>{
  if(event.button!==0||drag)return;
  const [x,y]=canvasPoint(event);
  drag={id:event.pointerId,x,y,startX:event.clientX,startY:event.clientY,moved:false};
  canvas.setPointerCapture(event.pointerId);
};
canvas.onpointermove=event=>{
  if(drag?.id!==event.pointerId)return;
  if(!drag.moved&&Math.hypot(event.clientX-drag.startX,event.clientY-drag.startY)<3)return;
  const [x,y]=canvasPoint(event), s=scale();
  cx-=(x-drag.x)/s;cy+=(y-drag.y)/s;
  drag.x=x;drag.y=y;drag.moved=true;
  draw();
};
canvas.onpointerup=event=>{
  if(drag?.id!==event.pointerId)return;
  if(!drag.moved){
    const [x,y]=canvasPoint(event), s=scale();
    cx+=(x-width/2)/s;cy-=(y-height/2)/s;
    draw();
  }
  drag=null;
};
canvas.onpointercancel=canvas.onlostpointercapture=event=>{
  if(drag?.id===event.pointerId)drag=null;
};
$('save').onclick=()=>{canvas.toBlob(blob=>{if(!blob)return;const url=URL.createObjectURL(blob);const a=document.createElement('a');a.href=url;a.download='dla-'+frame.value+'.png';a.click();setTimeout(()=>URL.revokeObjectURL(url),1000)},'image/png')};
window.addEventListener('pagehide',pause);draw();
</script>
</html>
)HTML";
  out.close();
}

}  // namespace

void saveExperiment(const Experiment& e, const fs::path& file) {
  (void)reconstruct(e);
  auto out = output(file);
  const auto& c = e.config;
  out << "DLA_MVP 5\n"
      << c.side << ' ' << c.target << ' ' << c.seed << ' ' << c.launch_gap
      << ' ' << c.escape_margin << ' ' << c.max_steps << ' ' << c.max_attempts
      << ' ' << std::setprecision(std::numeric_limits<double>::max_digits10)
      << c.seconds << ' ' << name(c.launch) << ' ' << name(c.boundary) << ' '
      << probabilityText(c.stick_probability) << ' ' << name(c.area) << ' '
      << c.seed_count << ' ' << c.seed_radius << ' ' << name(c.goal) << ' '
      << c.goal_value << '\n';
  out << name(e.stop) << ' ' << e.elapsed_seconds << ' ' << e.attempts.size()
      << '\n';
  out << "SEEDS " << e.initial_points.size() << '\n';
  for (const Point p : e.initial_points) out << p.x << ' ' << p.y << '\n';
  for (const auto& a : e.attempts) {
    out << name(a.outcome) << ' ' << a.steps << ' ' << a.point.x << ' '
        << a.point.y << '\n';
  }
  out << "END\n";
  out.close();
}

Experiment loadExperiment(const fs::path& file) {
  std::ifstream in(file);
  if (!in) throw std::runtime_error("Cannot read: " + file.string());
  in.imbue(std::locale::classic());
  expect(in, "DLA_MVP");
  std::string version;
  if (!(in >> version) || (version != "1" && version != "2" && version != "3" &&
                           version != "4" && version != "5")) {
    throw std::runtime_error("Unsupported experiment version");
  }
  Experiment e;
  auto& c = e.config;
  std::string launch, boundary, area, goal, stop;
  std::size_t count = 0;
  const bool has_initial_cells = version != "1" && version != "2";
  if (!(in >> c.side >> c.target >> c.seed >> c.launch_gap >> c.escape_margin >>
        c.max_steps >> c.max_attempts >> c.seconds >> launch >> boundary) ||
      (version != "1" && !(in >> c.stick_probability)) ||
      (has_initial_cells && !(in >> area >> c.seed_count >> c.seed_radius)) ||
      (version == "5" && !(in >> goal >> c.goal_value)) ||
      !(in >> stop >> e.elapsed_seconds >> count)) {
    throw std::runtime_error("Invalid experiment header");
  }
  c.launch = parseLaunch(launch);
  c.boundary = parseBoundary(boundary);
  if (has_initial_cells) {
    c.area = version == "3" && area == "half-plane" ? Area::FixedHalfPlane
                                                    : parseArea(area);
  }
  if (version == "5") c.goal = parseGoal(goal);
  e.stop = parseStop(stop);
  validate(c);
  if (count > c.max_attempts) throw std::runtime_error("Too many attempts");
  if (has_initial_cells) {
    expect(in, "SEEDS");
    std::size_t seed_size = 0;
    if (!(in >> seed_size) || seed_size > 10000000 ||
        (c.goal == Goal::Mass && seed_size > c.target)) {
      throw std::runtime_error("Invalid seed count");
    }
    e.initial_points.resize(seed_size);
    for (Point& p : e.initial_points) {
      if (!(in >> p.x >> p.y)) throw std::runtime_error("Truncated seed list");
    }
  }
  e.attempts.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    Attempt a;
    std::string outcome;
    if (!(in >> outcome >> a.steps >> a.point.x >> a.point.y)) {
      throw std::runtime_error("Truncated attempt list");
    }
    a.outcome = parseOutcome(outcome);
    e.attempts.push_back(a);
  }
  expect(in, "END");
  std::string trailing;
  if (in >> trailing) throw std::runtime_error("Unexpected trailing data");
  if (in.bad()) throw std::runtime_error("Read error");
  (void)reconstruct(e);
  return e;
}

void validateImageOptions(ImageOptions image) {
  if (image.width < 64 || image.height < 64 || image.width > 7680 ||
      image.height > 7680 ||
      static_cast<std::uint64_t>(image.width) * image.height > 40000000ULL) {
    throw std::invalid_argument("Invalid image dimensions");
  }
}

void exportResults(const Experiment& e, const fs::path& dir, ImageOptions image) {
  validateImageOptions(image);
  const auto cluster = reconstruct(e);
  fs::create_directories(dir);
  for (const auto* file : {"experiment.dla", "growth.csv", "trajectories.csv",
                           "metrics.json", "cluster.svg", "replay.html"}) {
    if (fs::exists(dir / file)) {
      throw std::runtime_error(
          "Output already exists: " + (dir / file).string() +
          "; choose a new --out directory.");
    }
  }
  saveExperiment(e, dir / "experiment.dla");
  writeTables(e, dir);
  writeSvg(cluster, e.config, dir / "cluster.svg", image);
  writeReplay(cluster, e, dir / "replay.html", image);
}

void printSummary(const Experiment& e) {
  const auto c = reconstruct(e);
  const auto attached = countMatching(e.attempts, [](const Attempt& a) {
    return a.outcome == Outcome::Attached;
  });
  const auto average = meanOf(e.attempts, [](const Attempt& a) {
    return static_cast<double>(a.steps);
  });
  std::cout << "Stop: " << name(e.stop) << "\nMass: " << c.mass()
            << "\nGoal: " << name(e.config.goal)
            << "\nRadius: " << c.radius()
            << "\nRadius of gyration: " << c.gyrationRadius()
            << "\nAttempts: " << e.attempts.size()
            << "\nInitial mass: " << e.initial_points.size()
            << "\nArea: " << name(effectiveArea(e.config))
            << "\nBoundary: " << name(e.config.boundary)
            << "\nSuccessful attachments: " << attached
            << "\nStick probability: "
            << probabilityText(e.config.stick_probability)
            << "\nMean steps (all attempts): " << average
            << "\nSimulation seconds: " << e.elapsed_seconds << '\n';
}

}  // namespace dla
