#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "dla/grid.hpp"
#include "dla/io.hpp"
#include "dla/model.hpp"

namespace fs = std::filesystem;

namespace {

int checks = 0;
void require(bool ok, const std::string& message) {
  ++checks;
  if (!ok) throw std::runtime_error(message);
}

template <class Function>
void throws(Function function, const std::string& message) {
  ++checks;
  try {
    function();
  } catch (const std::exception&) {
    return;
  }
  throw std::runtime_error(message);
}

void testGrid() {
  dla::Grid<int> grid(21, 13);
  require(grid.at({-10, -10}) == 13, "grid initialization");
  grid.at({10, 10}) = 8;
  require(grid.at({10, 10}) == 8, "grid mutation");
  throws([&] { (void)grid.at({11, 0}); }, "grid bounds");
  throws([] { dla::Grid<int> grid(22); }, "even grid");
}

void testWalk() {
  dla::RandomWalk a(18), b(18);
  dla::Point p{}, q{};
  for (int i = 0; i < 500; ++i) {
    const auto next = a.step(p);
    q = b.step(q);
    require(std::abs(next.x-p.x)+std::abs(next.y-p.y) == 1,
            "each step has length one");
    require(next == q, "seed reproducibility");
    p = next;
  }
  require(dla::RandomWalk(5489).uniform(4) == 0,
          "standard mt19937 first value modulo four");
  throws([&] { (void)a.uniform(0); }, "invalid RNG bound");
  require(!a.bernoulli(0.0) && a.bernoulli(1.0), "Bernoulli endpoints");
  require(a.uniform(1000) == b.uniform(1000), "endpoints preserve RNG state");
  require(dla::RandomWalk(5489).bernoulli(std::ldexp(3499211612.5, -32)),
          "Bernoulli draws a second block when the first ties");
  double mean_r2 = 0;
  constexpr int kSamples = 10000;
  constexpr int kSteps = 100;
  for (int i = 0; i < kSamples; ++i) {
    dla::Point v{};
    for (int j = 0; j < kSteps; ++j) v = a.step(v);
    mean_r2 += (v.x * v.x + v.y * v.y) / static_cast<double>(kSamples);
  }
  require(std::abs(mean_r2 - kSteps) < 6, "E[|X_t|^2] ~= t");
}

void testCluster() {
  dla::Cluster c(21);
  require(c.mass() == 1 && c.radius() == 0, "seed");
  require(!c.adjacent({1,1}) && c.adjacent({1,0}), "4-neighbour contact");
  throws([&] { c.attach({1,1}); }, "disconnected point");
  c.attach({1,0});
  require(c.mass() == 2 && c.radius() == 1, "attachment");
  require(std::abs(c.gyrationRadius() - 0.5) < 1e-12, "gyration radius");
  throws([&] { c.attach({1,0}); }, "duplicate");
  throws([&] { c.attach({100,0}); }, "out of bounds");
}

void testLauncher() {
  dla::Launcher launcher;
  dla::RandomWalk random(123);
  for (int r = 2; r <= 20; ++r) {
    for (int i = 0; i < 50; ++i) {
      const auto a = launcher.launch(dla::Launch::Circle, r, random);
      const int r2 = a.x*a.x + a.y*a.y;
      require(r2 >= r*r && r2 < (r+1)*(r+1), "digital annulus");
      const auto b = launcher.launch(dla::Launch::Square, r, random);
      require(std::max(std::abs(b.x),std::abs(b.y)) == r, "square perimeter");
    }
  }
}

void testSimulation() {
  dla::Config c;
  c.side = 101;
  c.target = 100;
  c.seconds = 10;
  const auto a = dla::Simulation(c).run();
  const auto b = dla::Simulation(c).run();
  require(a.stop == dla::Stop::Target, "reached target");
  require(a.attempts == b.attempts, "reproducible histories");
  require(dla::reconstruct(a).mass() == 100, "mass");
  c.launch = dla::Launch::Square;
  c.boundary = dla::Boundary::Reflect;
  auto reflected = dla::Simulation(c).run();
  require(reflected.stop == dla::Stop::Target, "reflecting model");
  for (const auto& a : reflected.attempts) {
    require(a.outcome != dla::Outcome::Escaped, "no exits on reflection");
  }
  c.target = 1;
  const auto only_seed = dla::Simulation(c).run();
  require(only_seed.stop == dla::Stop::Target && only_seed.attempts.empty(),
          "seed-only experiment");
  c.target = 10;
  c.max_steps = 1;
  c.max_attempts = 2;
  const auto limited = dla::Simulation(c).run();
  require(limited.stop == dla::Stop::AttemptLimit, "attempt limit");
  require(limited.attempts.size() == 2, "exact attempts");
  c.target = 440;
  c.side = 21;
  c.max_steps = 100000;
  c.max_attempts = 10000;
  c.launch_gap = 3;
  c.escape_margin = 3;
  c.boundary = dla::Boundary::Restart;
  auto small = dla::Simulation(c).run();
  require(small.stop == dla::Stop::AreaLimit, "area limit");
  c.seconds = 1e-12;
  const auto timed = dla::Simulation(c).run();
  require(timed.stop == dla::Stop::TimeLimit, "wall-clock limit");
  c.seconds = std::numeric_limits<double>::quiet_NaN();
  throws([&] { dla::validate(c); }, "reject NaN");
  c.seconds = 1;
  c.side = 10;
  throws([&] { dla::validate(c); }, "invalid config");
  dla::Config large;
  large.side = 4097;
  large.target = 10000000;
  large.max_attempts = 10000000;
  large.seconds = 60;
  dla::validateRun(large);
  ++large.target;
  throws([&] { dla::validateRun(large); }, "mass ceiling");
  --large.target;
  large.seconds = 61;
  throws([&] { (void)dla::Simulation(large); },
         "new runs limit time to one minute");
}

void testProbabilisticSticking() {
  dla::Config c;
  c.target = 2;
  c.max_attempts = 2;
  const auto classic = dla::Simulation(c).run();
  require(classic.stop == dla::Stop::Target, "classic first contact attaches");

  c.stick_probability = 0.3;
  const auto rejected = dla::Simulation(c).run();
  require(rejected.stop == dla::Stop::AttemptLimit &&
              rejected.attempts.back().outcome == dla::Outcome::Escaped &&
              rejected.attempts.back().steps > classic.attempts.back().steps,
          "walker can reject contact, continue and escape");

  c.max_attempts = 1000;
  c.target = 100;
  const auto grown = dla::Simulation(c).run();
  require(
      grown.stop == dla::Stop::Target && dla::reconstruct(grown).mass() == 100,
      "intermediate probability permits connected growth");
  require(grown.attempts == dla::Simulation(c).run().attempts,
          "probabilistic history reproducible");

  c.stick_probability = 0.0;
  c.boundary = dla::Boundary::Reflect;
  c.max_steps = 300;
  c.max_attempts = 3;
  const auto zero = dla::Simulation(c).run();
  require(zero.stop == dla::Stop::AttemptLimit &&
              zero.attempts.size() == c.max_attempts &&
              dla::reconstruct(zero).mass() == 1,
          "zero probability only leaves the seed");
  require(std::all_of(zero.attempts.begin(), zero.attempts.end(),
                      [&](const dla::Attempt& attempt) {
                        return attempt.outcome == dla::Outcome::StepLimit &&
                               attempt.steps == c.max_steps;
                      }),
          "zero probability respects step limits");
  auto impossible = classic;
  impossible.config.stick_probability = 0.0;
  throws([&] { (void)dla::reconstruct(impossible); },
         "reject attachment at zero probability");

  for (const double invalid :
       {-0.1, 1.1, std::numeric_limits<double>::infinity(),
        std::numeric_limits<double>::quiet_NaN()}) {
    c.stick_probability = invalid;
    throws([&] { dla::validate(c); }, "reject invalid probability");
  }
}

void testInitialClusters() {
  dla::Config c;
  c.side = 41;
  c.target = 8;
  c.seed_count = 8;
  const auto scattered = dla::Simulation(c).run();
  require(scattered.initial_points == dla::Simulation(c).run().initial_points,
          "initial points reproducible");
  require(scattered.attempts.empty() && dla::reconstruct(scattered).mass() == 8,
          "all initial points count toward target");
  auto duplicate = scattered;
  duplicate.initial_points.back() = duplicate.initial_points.front();
  throws([&] { (void)dla::reconstruct(duplicate); }, "reject duplicate seed");

  c.area = dla::Area::HalfPlane;
  c.seed_count = 1;
  c.seed_radius = 2;
  c.target = 13;
  const auto disk = dla::Simulation(c).run();
  const auto cluster = dla::reconstruct(disk);
  require(disk.attempts.empty() && cluster.mass() == 13 &&
              cluster.occupied({0, 0}) && cluster.occupied({0, 4}) &&
              cluster.occupied({2, 2}) && !cluster.occupied({2, 3}),
          "filled disk fits above half-plane edge");
  c.target = 12;
  throws([&] { dla::validate(c); }, "reject target smaller than disk");
  c.target = 13;
  c.seed_count = 2;
  throws([&] { dla::validate(c); }, "reject conflicting point and disk modes");
}

void testStickyWalls() {
  dla::Config c;
  c.side = 41;
  c.target = 40;
  c.seed_count = 0;
  c.boundary = dla::Boundary::Stick;
  for (const auto area :
       {dla::Area::Square, dla::Area::Circle, dla::Area::HalfPlane}) {
    c.area = area;
    c.launch =
        area == dla::Area::Circle ? dla::Launch::Square : dla::Launch::Circle;
    const dla::Domain domain(area, c.side / 2);
    const auto e = dla::Simulation(c).run();
    require(e.initial_points.empty() && e.stop == dla::Stop::Target &&
                dla::reconstruct(e).mass() == c.target,
            "growth from empty domain using sticky walls");
    dla::Cluster cluster(c, e.initial_points);
    require(cluster.radius() == 0.0 && cluster.gyrationRadius() == 0.0,
            "empty cluster metrics");
    for (const auto& attempt : e.attempts) {
      require(attempt.outcome != dla::Outcome::Escaped,
              "sticky walls enclose walkers");
      if (attempt.outcome == dla::Outcome::Attached) {
        require(domain.contains(attempt.point) &&
                    (domain.touchesWall(attempt.point) ||
                     cluster.adjacent(attempt.point)),
                "attachment requires wall or existing cluster");
        cluster.attach(attempt.point);
      }
    }
  }

  const dla::Domain half_plane(dla::Area::HalfPlane, c.side / 2);
  require(half_plane.touchesWall({0, 0}) && !half_plane.touchesWall({20, 1}) &&
              !half_plane.touchesWall({0, 20}) && !half_plane.contains({0, -1}),
          "only the baseline of the closed half-plane is sticky");
  c.side = 101;
  c.escape_margin = 3;
  const int initial_top = dla::halfPlaneHeight(c, 0);
  const int grown_top = dla::halfPlaneHeight(c, 10);
  require(initial_top == 8 && grown_top == 18 &&
              dla::halfPlaneHeight(c, 50) == 50 &&
              !dla::Domain(c.area, 50, initial_top).contains({0, 9}) &&
              dla::Domain(c.area, 50, grown_top).contains({0, 9}),
          "adaptive half-plane expands only at the top and respects grid cap");
  c.side = 41;
  auto invalid = dla::Simulation(c).run();
  invalid.attempts.front().outcome = dla::Outcome::Attached;
  invalid.attempts.front().point = {0, 20};
  throws([&] { (void)dla::reconstruct(invalid); },
         "reject attachment to reflecting wall");

  c.stick_probability = 0.0;
  c.max_steps = 300;
  c.max_attempts = 4;
  const auto zero = dla::Simulation(c).run();
  require(zero.stop == dla::Stop::AttemptLimit &&
              dla::reconstruct(zero).mass() == 0,
          "p=0 also suppresses wall attachment");
  c.target = half_plane.capacity() + 1;
  throws([&] { dla::validate(c); }, "target limited by domain capacity");
}

void testBoxCounting(const fs::path& directory) {
  for (const int height : {1, 32}) {
    dla::Experiment e;
    e.config.side = 101;
    e.config.target = e.config.seed_count = 32 * height;
    e.initial_points.clear();
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < 32; ++x) e.initial_points.push_back({x - 16, y - 16});
    }
    const auto run = directory / (height == 1 ? "box-line" : "box-square");
    dla::exportResults(e, run);
    std::ifstream input(run / "metrics.json");
    const std::string json{std::istreambuf_iterator<char>(input), {}};
    const std::string key = "\"box_counting_dimension\": ";
    const auto offset = json.find(key);
    require(offset != std::string::npos &&
                std::abs(std::stod(json.substr(offset + key.size())) -
                         (height == 1 ? 1.0 : 2.0)) < 1e-12,
            "box-counting on a translated line and a filled square");
  }
}

void testGoals(const fs::path& directory) {
  dla::Config c;
  c.side = 101;
  c.target = 1;
  c.goal = dla::Goal::Radius;
  c.goal_value = 4.0;
  const auto radius_run = dla::Simulation(c).run();
  const auto radius_cluster = dla::reconstruct(radius_run);
  require(radius_run.stop == dla::Stop::Target &&
              radius_cluster.mass() > c.target &&
              radius_cluster.radius() >= c.goal_value,
          "maximum radius goal overrides target mass");

  c.goal = dla::Goal::Gyration;
  c.goal_value = 2.0;
  const auto gyration_run = dla::Simulation(c).run();
  require(gyration_run.stop == dla::Stop::Target &&
              dla::reconstruct(gyration_run).gyrationRadius() >= c.goal_value,
          "gyration radius goal");
  const auto saved = directory / "goal.dla";
  dla::saveExperiment(gyration_run, saved);
  const auto restored = dla::loadExperiment(saved);
  require(restored.config.goal == c.goal &&
              restored.config.goal_value == c.goal_value &&
              restored.attempts == gyration_run.attempts,
          "goal survives saving and loading");

  c.goal = dla::Goal::Time;
  c.seconds = .005;
  c.stick_probability = 0;
  c.boundary = dla::Boundary::Reflect;
  const auto timed = dla::Simulation(c).run();
  require(timed.stop == dla::Stop::Target &&
              timed.elapsed_seconds >= c.seconds &&
              dla::reconstruct(timed).mass() == 1,
          "time goal is recorded as fulfilled");

  c.goal = dla::Goal::Radius;
  c.goal_value = 4;
  c.seed_radius = 4;
  const auto initial = dla::Simulation(c).run();
  require(initial.attempts.empty() && initial.stop == dla::Stop::Target,
          "initial cluster can fulfill a radius goal");
  dla::saveExperiment(initial, saved);
  require(dla::loadExperiment(saved).initial_points == initial.initial_points,
          "non-mass goal can save more seed cells than particles option");
}

void testIO() {
  dla::Config c;
  c.target = 35;
  c.side = 101;
  c.seed_count = 5;
  c.area = dla::Area::Circle;
  c.boundary = dla::Boundary::Stick;
  c.stick_probability = 0.30000000000000004;
  const auto e = dla::Simulation(c).run();
  const fs::path dir = "dla_test_output";
  if (fs::exists(dir))
    throw std::runtime_error("Choose a fresh test directory");
  fs::create_directory(dir);
  const fs::path run = dir / "run";
  dla::exportResults(e, run, {3840,2160});
  const auto loaded = dla::loadExperiment(run / "experiment.dla");
  require(
      e.attempts == loaded.attempts && e.config.seed == loaded.config.seed &&
          e.initial_points == loaded.initial_points &&
          e.config.seed_count == loaded.config.seed_count &&
          e.config.area == loaded.config.area &&
          e.config.boundary == loaded.config.boundary &&
          e.config.stick_probability == loaded.config.stick_probability &&
          e.stop == loaded.stop && e.elapsed_seconds == loaded.elapsed_seconds,
      "roundtrip");
  require(fs::file_size(run / "replay.html") > 500, "replay output");
  require(fs::file_size(run / "cluster.svg") > 100, "SVG output");
  std::string head;
  {
    std::ifstream svg(run / "cluster.svg");
    std::getline(svg, head);
  }
  require(head.find("width=\"3840\"") != std::string::npos &&
              head.find("height=\"2160\"") != std::string::npos,
          "4K SVG");
  throws([&] { dla::exportResults(e, run); }, "no accidental overwrite");
  throws([&] { dla::exportResults(e, dir / "bad-image", {0, 10}); },
         "bad dimensions");
  throws([&] { (void)dla::loadExperiment(dir / "not-found.dla"); },
         "missing file");
  const fs::path legacy = dir / "legacy.dla";
  {
    std::ofstream out(legacy);
    out << "DLA_MVP 1\n401 2 42 5 24 100000 100000 120 circle restart\n"
        << "target 0.01 1\nattached 125 0 -1\nEND\n";
  }
  const auto loaded_legacy = dla::loadExperiment(legacy);
  require(loaded_legacy.config.stick_probability == 1.0 &&
              loaded_legacy.config.seconds == 120.0 &&
              dla::reconstruct(loaded_legacy).mass() == 2,
          "version 1 retains classical probability");
  const fs::path legacy_half = dir / "legacy_half.dla";
  {
    std::ofstream out(legacy_half);
    out << "DLA_MVP 3\n101 1 42 5 3 100000 100000 30 circle stick 1 half-plane "
           "1 0\n"
        << "target 0 0\nSEEDS 1\n0 0\nEND\n";
  }
  const auto loaded_half = dla::loadExperiment(legacy_half);
  require(loaded_half.config.area == dla::Area::FixedHalfPlane &&
              dla::halfPlaneHeight(loaded_half.config, 0) == 50,
          "version 3 half-plane keeps its fixed height");
  const fs::path bad = dir / "bad.dla";
  {
    std::ofstream out(bad);
    out << "DLA_MVP 6\n";
  }
  throws([&] { (void)dla::loadExperiment(bad); }, "bad file");
  auto broken = e;
  for (auto& a : broken.attempts) {
    if (a.outcome == dla::Outcome::Attached) {
      a.point = e.initial_points.front();
      break;
    }
  }
  throws([&] { (void)dla::reconstruct(broken); }, "invalid point history");
  dla::Experiment timed;
  timed.config.target = 3;
  timed.stop = dla::Stop::TimeLimit;
  timed.elapsed_seconds = timed.config.seconds;
  timed.attempts = {{dla::Outcome::Attached, 20, {1, 0}},
                    {dla::Outcome::TimeLimit, 256, {}}};
  dla::exportResults(timed, dir / "timed");
  const auto partial = dla::loadExperiment(dir / "timed" / "experiment.dla");
  require(partial.stop == dla::Stop::TimeLimit &&
              partial.attempts == timed.attempts &&
              dla::reconstruct(partial).mass() == 2,
          "time limit preserves completed attachments");
  {
    std::ifstream metrics(dir / "timed" / "metrics.json");
    const std::string json{std::istreambuf_iterator<char>(metrics), {}};
    require(
        json.find("\"failed_fraction\": 0.5,") != std::string::npos &&
            json.find("\"mean_steps\": 138,") != std::string::npos &&
            json.find("\"anisotropy\": 1,") != std::string::npos &&
            json.find("\"density\": 1,") != std::string::npos &&
            json.find("\"fractal_dimension\": null,") != std::string::npos &&
            json.find("\"box_counting_dimension\": null,") != std::string::npos,
        "partial metrics retain failures, trajectory lengths and cluster "
        "shape");
  }
  testBoxCounting(dir);
  testGoals(dir);
  fs::remove_all(dir);
}

}  // namespace

int main() {
  try {
    testGrid();
    testWalk();
    testCluster();
    testLauncher();
    testSimulation();
    testProbabilisticSticking();
    testInitialClusters();
    testStickyWalls();
    testIO();
    std::cout << "PASS: " << checks << " checks\n";
    return 0;
  } catch(const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
  }
}
