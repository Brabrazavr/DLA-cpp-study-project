#pragma once

#include <array>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "dla/grid.hpp"

namespace dla {

inline constexpr std::array<Point, 4> kDirections{
    Point{1, 0}, Point{-1, 0}, Point{0, 1}, Point{0, -1}};

enum class Launch { Circle, Square };
enum class Boundary { Restart, Reflect, Stick };
enum class Area { AdaptiveSquare, Square, Circle, HalfPlane, FixedHalfPlane };
enum class Outcome { Attached, Escaped, StepLimit, TimeLimit };
enum class Stop { Target, AreaLimit, AttemptLimit, TimeLimit };
enum class Goal { Mass, Time, Radius, Gyration };

struct Config {
  int side = 401;
  std::size_t target = 1000;  // Includes all initial cells.
  std::uint32_t seed = 42;
  int launch_gap = 5;
  int escape_margin = 24;
  std::uint64_t max_steps = 100000;
  std::size_t max_attempts = 100000;
  double seconds = 30.0;
  Launch launch = Launch::Circle;
  Boundary boundary = Boundary::Restart;
  double stick_probability = 1.0;
  Area area = Area::AdaptiveSquare;
  std::size_t seed_count = 1;
  int seed_radius = 0;  // Positive for a filled disk.
  Goal goal = Goal::Mass;
  double goal_value = 25.0;  // Threshold for Radius or Gyration.
};

void validate(const Config& config);
void validateRun(const Config& config);
std::string name(Launch mode);
std::string name(Boundary mode);
std::string name(Area area);
std::string name(Outcome outcome);
std::string name(Stop stop);
std::string name(Goal goal);
Launch parseLaunch(const std::string& text);
Boundary parseBoundary(const std::string& text);
Area parseArea(const std::string& text);
Outcome parseOutcome(const std::string& text);
Stop parseStop(const std::string& text);
Goal parseGoal(const std::string& text);

template <class Range, class Function>
double meanOf(const Range& values, Function transform) {
  if (values.empty()) return 0.0;
  double sum = 0.0;
  for (const auto& value : values) sum += transform(value);
  return sum / static_cast<double>(values.size());
}

template <class Range, class Predicate>
std::size_t countMatching(const Range& values, Predicate predicate) {
  std::size_t count = 0;
  for (const auto& value : values) {
    if (predicate(value)) ++count;
  }
  return count;
}

class RandomWalk {
 public:
  explicit RandomWalk(std::uint32_t seed) : rng_(seed) {}
  [[nodiscard]] Point step(Point p);
  [[nodiscard]] std::uint32_t uniform(std::uint32_t bound);
  [[nodiscard]] bool bernoulli(double probability);

 private:
  std::mt19937 rng_;
};

class Domain {
 public:
  Domain(Area area, int half) : Domain(area, half, half) {}
  Domain(Area area, int half, int top) : area_(area), half_(half), top_(top) {}
  [[nodiscard]] bool contains(Point p) const;
  [[nodiscard]] bool touchesWall(Point p) const;
  [[nodiscard]] std::size_t capacity() const;

 private:
  Area area_;
  int half_;
  int top_;
};

[[nodiscard]] Area effectiveArea(const Config& config);
[[nodiscard]] bool isHalfPlane(Area area);
[[nodiscard]] int halfPlaneHeight(const Config& config, int max_y);

class Cluster {
 public:
  explicit Cluster(int side);
  Cluster(const Config& config, const std::vector<Point>& initial_points);
  [[nodiscard]] bool occupied(Point p) const;
  [[nodiscard]] bool adjacent(Point p) const;
  [[nodiscard]] bool touchesStickyWall(Point p) const;
  void attach(Point p);
  [[nodiscard]] std::size_t mass() const { return points_.size(); }
  [[nodiscard]] double radius() const;
  [[nodiscard]] double gyrationRadius() const;
  [[nodiscard]] int maxAbs() const { return max_abs_; }
  [[nodiscard]] int maxY() const { return max_y_; }
  [[nodiscard]] const std::vector<Point>& points() const { return points_; }

 private:
  void add(Point p);

  Domain domain_;
  Boundary boundary_;
  Grid<std::uint8_t> occupied_;
  std::vector<Point> points_;
  int max_abs_ = 0;
  int max_y_ = 0;
  int max_r2_ = 0;
  double sum_x_ = 0.0;
  double sum_y_ = 0.0;
  double sum_r2_ = 0.0;
};

// Generates a uniform choice among discrete sites of the chosen launch ring.
class Launcher {
 public:
  [[nodiscard]] Point launch(Launch mode, int radius, RandomWalk& random);
  [[nodiscard]] const std::vector<Point>& sites(Launch mode, int radius);

 private:
  int radius_ = -1;
  Launch mode_ = Launch::Circle;
  std::vector<Point> sites_;
};

struct Attempt {
  Outcome outcome{};
  std::uint64_t steps{};
  Point point{};  // Final attached point; otherwise unused.
  bool operator==(const Attempt&) const = default;
};

struct Experiment {
  Config config;
  std::vector<Attempt> attempts;
  Stop stop = Stop::Target;
  double elapsed_seconds = 0.0;
  std::vector<Point> initial_points{{0, 0}};
};

class Simulation {
 public:
  explicit Simulation(Config config);
  [[nodiscard]] Experiment run();

 private:
  Config config_;
};

// Rebuilds a cluster from immutable attachment history and validates it.
[[nodiscard]] Cluster reconstruct(const Experiment& experiment);

}  // namespace dla
