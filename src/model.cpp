#include "dla/model.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

namespace dla {
namespace {

int distanceSquared(Point p) { return p.x * p.x + p.y * p.y; }

int pointMaxAbs(Point p) { return std::max(std::abs(p.x), std::abs(p.y)); }

Config checked(Config config) {
  validateRun(config);
  return config;
}

std::size_t capacityLimit(const Config& c) {
  return std::min<std::size_t>(10000000,
                               Domain(effectiveArea(c), c.side / 2).capacity());
}

bool clusterGoalReached(const Config& c, const Cluster& cluster) {
  switch (c.goal) {
    case Goal::Mass:
      return cluster.mass() >= c.target;
    case Goal::Radius:
      return cluster.radius() >= c.goal_value;
    case Goal::Gyration:
      return cluster.gyrationRadius() >= c.goal_value;
    case Goal::Time:
      return false;
  }
  throw std::logic_error("invalid goal");
}

Stop deadlineStop(const Config& c) {
  return c.goal == Goal::Time ? Stop::Target : Stop::TimeLimit;
}

Area seedArea(const Config& c) {
  const auto area = effectiveArea(c);
  if (area == Area::AdaptiveSquare && c.launch == Launch::Circle) {
    return Area::Circle;
  }
  return area;
}

int seedHalf(const Config& c) {
  const int half = c.side / 2;
  return effectiveArea(c) == Area::AdaptiveSquare ? half - c.launch_gap - 1
                                                  : half;
}

std::size_t initialMass(const Config& c) {
  return c.seed_radius == 0 ? c.seed_count
                            : Domain(Area::Circle, c.seed_radius).capacity();
}

Point diskCenter(const Config& c) {
  return {0, isHalfPlane(c.area) ? c.seed_radius : 0};
}

std::vector<Point> initialPoints(const Config& c, RandomWalk& random) {
  if (c.seed_radius == 0 && c.seed_count <= 1) {
    if (c.seed_count == 0) return {};
    return {{0, 0}};
  }

  if (c.seed_radius > 0) {
    std::vector<Point> points;
    const Point center = diskCenter(c);
    const int radius = c.seed_radius;
    const Domain disk(Area::Circle, radius);
    for (int y = -radius; y <= radius; ++y) {
      for (int x = -radius; x <= radius; ++x) {
        if (disk.contains({x, y})) points.push_back({x, y + center.y});
      }
    }
    return points;
  }

  const Area area = seedArea(c);
  int half = std::min(c.side / 4, seedHalf(c));
  if (Domain(area, half).capacity() < c.seed_count) half = seedHalf(c);
  const Domain region(area, half);
  std::vector<Point> points;
  points.reserve(region.capacity());
  for (int y = -half; y <= half; ++y) {
    for (int x = -half; x <= half; ++x) {
      if (region.contains({x, y})) points.push_back({x, y});
    }
  }
  // Partial Fisher–Yates samples distinct sites uniformly without replacement.
  for (std::size_t i = 0; i < c.seed_count; ++i) {
    const auto offset =
        random.uniform(static_cast<std::uint32_t>(points.size() - i));
    std::swap(points[i], points[i + offset]);
  }
  points.resize(c.seed_count);
  return points;
}

std::optional<Point> launchInside(std::vector<Point>& sites,
                                  const Domain& domain, const Cluster& cluster,
                                  int half, RandomWalk& random, int bottom,
                                  int top, const auto& expired) {
  while (!sites.empty()) {
    const auto i = random.uniform(static_cast<std::uint32_t>(sites.size()));
    const Point p = sites[i];
    if (!cluster.occupied(p)) return p;
    sites[i] = sites.back();
    sites.pop_back();
  }
  // A filled launch ring can leave otherwise accessible free cells.
  const auto side = static_cast<std::uint32_t>(2 * half + 1);
  const auto height = static_cast<std::uint32_t>(top - bottom + 1);
  for (std::size_t sample = 0;; ++sample) {
    if (sample % 256 == 0 && expired()) return std::nullopt;
    const Point p{static_cast<int>(random.uniform(side)) - half,
                  static_cast<int>(random.uniform(height)) + bottom};
    if (domain.contains(p) && !cluster.occupied(p)) return p;
  }
}

}  // namespace

Area effectiveArea(const Config& c) {
  if (c.area == Area::AdaptiveSquare && c.boundary == Boundary::Stick) {
    return Area::Square;
  }
  return c.area;
}

bool isHalfPlane(Area area) {
  return area == Area::HalfPlane || area == Area::FixedHalfPlane;
}

int halfPlaneHeight(const Config& c, int max_y) {
  return c.area == Area::HalfPlane
             ? std::min(c.side / 2, max_y + c.launch_gap + c.escape_margin)
             : c.side / 2;
}

bool Domain::contains(Point p) const {
  if (p.x < -half_ || p.x > half_ || p.y < -half_ || p.y > top_) {
    return false;
  }
  if (area_ == Area::Circle) return distanceSquared(p) <= half_ * half_;
  return !isHalfPlane(area_) || p.y >= 0;
}

bool Domain::touchesWall(Point p) const {
  if (!contains(p)) return false;
  if (isHalfPlane(area_)) return p.y == 0;
  if (area_ != Area::Circle) return pointMaxAbs(p) == half_;
  return std::any_of(kDirections.begin(), kDirections.end(), [&](Point d) {
    return !contains({p.x + d.x, p.y + d.y});
  });
}

std::size_t Domain::capacity() const {
  const int side = 2 * half_ + 1;
  if (area_ == Area::Circle) {
    std::size_t size = 0;
    int y = half_;
    for (int x = 0; x <= half_; ++x) {
      while (x * x + y * y > half_ * half_) --y;
      size += (x == 0 ? 1 : 2) * (2 * y + 1);
    }
    return size;
  }
  return static_cast<std::size_t>(side) *
         (isHalfPlane(area_) ? top_ + 1 : side);
}

void validate(const Config& c) {
  if (c.side < 21 || c.side > 4097 || c.side % 2 == 0) {
    throw std::invalid_argument("side must be odd, 21..4097");
  }
  const auto capacity = capacityLimit(c);
  if (c.target == 0 || c.target > 10000000 ||
      (c.goal == Goal::Mass && c.target > capacity)) {
    throw std::invalid_argument(
        "target must be 1..min(area capacity, 10000000)");
  }
  if (!std::isfinite(c.goal_value) || c.goal_value <= 0.0) {
    throw std::invalid_argument("goal value must be finite and positive");
  }
  if (c.launch_gap < 2 || c.launch_gap >= c.side / 2 || c.escape_margin < 1 ||
      c.escape_margin > 4097) {
    throw std::invalid_argument("invalid launch gap or escape margin");
  }
  const int max_seed_radius = isHalfPlane(c.area) ? c.side / 4 : c.side / 2;
  if (c.seed_radius < 0 || c.seed_radius > max_seed_radius ||
      (c.seed_radius > 0 && c.seed_count != 1)) {
    throw std::invalid_argument(
        "invalid seed radius or conflicting seed options");
  }
  if (initialMass(c) > (c.goal == Goal::Mass ? c.target : capacity) ||
      (c.seed_radius == 0 &&
       c.seed_count > Domain(seedArea(c), seedHalf(c)).capacity())) {
    throw std::invalid_argument(
        "initial cells exceed target or available seed sites");
  }
  if (!std::isfinite(c.stick_probability) || c.stick_probability < 0.0 ||
      c.stick_probability > 1.0) {
    throw std::invalid_argument("stick probability must be in [0, 1]");
  }
  if (c.max_steps == 0 || c.max_steps > 1000000000ULL || c.max_attempts == 0 ||
      c.max_attempts > 10000000 || !std::isfinite(c.seconds) ||
      c.seconds <= 0 || c.seconds > 3600) {
    throw std::invalid_argument("invalid simulation limits");
  }
}

void validateRun(const Config& c) {
  validate(c);
  if (c.seconds > 60)
    throw std::invalid_argument("a new run must use --seconds <= 60");
}

std::string name(Goal goal) {
  switch (goal) {
    case Goal::Mass:
      return "mass";
    case Goal::Time:
      return "time";
    case Goal::Radius:
      return "radius";
    case Goal::Gyration:
      return "gyration";
  }
  throw std::logic_error("invalid goal");
}

Goal parseGoal(const std::string& text) {
  if (text == "mass") return Goal::Mass;
  if (text == "time") return Goal::Time;
  if (text == "radius") return Goal::Radius;
  if (text == "gyration") return Goal::Gyration;
  throw std::invalid_argument("goal: mass, time, radius or gyration");
}

std::string name(Launch m) { return m == Launch::Circle ? "circle" : "square"; }
std::string name(Boundary m) {
  switch (m) {
    case Boundary::Restart:
      return "restart";
    case Boundary::Reflect:
      return "reflect";
    case Boundary::Stick:
      return "stick";
  }
  throw std::logic_error("invalid boundary");
}
std::string name(Area area) {
  switch (area) {
    case Area::AdaptiveSquare:
      return "adaptive-square";
    case Area::Square:
      return "square";
    case Area::Circle:
      return "circle";
    case Area::HalfPlane:
      return "half-plane";
    case Area::FixedHalfPlane:
      return "fixed-half-plane";
  }
  throw std::logic_error("invalid area");
}
std::string name(Outcome o) {
  switch (o) {
    case Outcome::Attached: return "attached";
    case Outcome::Escaped: return "escaped";
    case Outcome::StepLimit: return "step_limit";
    case Outcome::TimeLimit: return "time_limit";
  }
  throw std::logic_error("invalid outcome");
}
std::string name(Stop s) {
  switch (s) {
    case Stop::Target: return "target";
    case Stop::AreaLimit: return "area_limit";
    case Stop::AttemptLimit: return "attempt_limit";
    case Stop::TimeLimit: return "time_limit";
  }
  throw std::logic_error("invalid stop");
}
Launch parseLaunch(const std::string& s) {
  if (s == "circle") return Launch::Circle;
  if (s == "square") return Launch::Square;
  throw std::invalid_argument("launch: circle or square");
}
Boundary parseBoundary(const std::string& s) {
  if (s == "restart") return Boundary::Restart;
  if (s == "reflect") return Boundary::Reflect;
  if (s == "stick") return Boundary::Stick;
  throw std::invalid_argument("boundary: restart, reflect or stick");
}
Area parseArea(const std::string& s) {
  if (s == "adaptive-square") return Area::AdaptiveSquare;
  if (s == "square") return Area::Square;
  if (s == "circle") return Area::Circle;
  if (s == "half-plane") return Area::HalfPlane;
  if (s == "fixed-half-plane") return Area::FixedHalfPlane;
  throw std::invalid_argument(
      "area: adaptive-square, square, circle, half-plane or fixed-half-plane");
}
Outcome parseOutcome(const std::string& s) {
  if (s == "attached") return Outcome::Attached;
  if (s == "escaped") return Outcome::Escaped;
  if (s == "step_limit") return Outcome::StepLimit;
  if (s == "time_limit") return Outcome::TimeLimit;
  throw std::invalid_argument("invalid outcome");
}
Stop parseStop(const std::string& s) {
  if (s == "target") return Stop::Target;
  if (s == "area_limit") return Stop::AreaLimit;
  if (s == "attempt_limit") return Stop::AttemptLimit;
  if (s == "time_limit") return Stop::TimeLimit;
  throw std::invalid_argument("invalid stop");
}

std::uint32_t RandomWalk::uniform(std::uint32_t bound) {
  if (bound == 0) throw std::invalid_argument("empty random range");
  // Rejection avoids modulo bias and library-specific distribution mappings.
  constexpr std::uint64_t kRange = std::uint64_t{1} << 32;
  const auto limit = kRange - kRange % bound;
  std::uint32_t value;
  do {
    value = static_cast<std::uint32_t>(rng_());
  } while (value >= limit);
  return value % bound;
}

bool RandomWalk::bernoulli(double probability) {
  if (probability >= 1.0) return true;
  // Compare a uniform draw to p in 32-bit blocks. If a block ties, only the
  // fractional remainder is still undecided. Endpoints consume no RNG draws.
  while (probability > 0.0) {
    const double scaled = std::ldexp(probability, 32);
    const auto threshold = static_cast<std::uint32_t>(scaled);
    const auto draw = rng_();
    if (draw != threshold) return draw < threshold;
    probability = scaled - threshold;
  }
  return false;
}

Point RandomWalk::step(Point p) {
  const auto delta = kDirections[uniform(4)];
  return {p.x + delta.x, p.y + delta.y};
}

Cluster::Cluster(int side)
    : domain_(Area::Square, side / 2),
      boundary_(Boundary::Restart),
      occupied_(side) {
  add({0, 0});
}

Cluster::Cluster(const Config& c, const std::vector<Point>& initial_points)
    : domain_(effectiveArea(c), c.side / 2),
      boundary_(c.boundary),
      occupied_(c.side) {
  if (initial_points.size() != initialMass(c)) {
    throw std::invalid_argument("incorrect number of initial cells");
  }
  const Point center = diskCenter(c);
  const Domain disk(Area::Circle, c.seed_radius);
  for (const Point p : initial_points) {
    if (!domain_.contains(p) || occupied(p) ||
        (c.seed_radius > 0 && !disk.contains({p.x, p.y - center.y}))) {
      throw std::invalid_argument("invalid initial cell");
    }
    add(p);
  }
}

bool Cluster::occupied(Point p) const {
  return occupied_.contains(p) && occupied_.at(p) != 0;
}

bool Cluster::adjacent(Point p) const {
  return std::any_of(kDirections.begin(), kDirections.end(), [&](Point d) {
    return occupied({p.x + d.x, p.y + d.y});
  });
}

void Cluster::attach(Point p) {
  if (!domain_.contains(p) || occupied(p) ||
      !(adjacent(p) || touchesStickyWall(p))) {
    throw std::invalid_argument("invalid attachment");
  }
  add(p);
}

bool Cluster::touchesStickyWall(Point p) const {
  return boundary_ == Boundary::Stick && domain_.touchesWall(p);
}

void Cluster::add(Point p) {
  points_.push_back(p);
  occupied_.at(p) = 1;
  max_abs_ = std::max(max_abs_, pointMaxAbs(p));
  max_y_ = std::max(max_y_, p.y);
  max_r2_ = std::max(max_r2_, distanceSquared(p));
  sum_x_ += p.x;
  sum_y_ += p.y;
  sum_r2_ += distanceSquared(p);
}

double Cluster::radius() const { return std::sqrt(max_r2_); }

double Cluster::gyrationRadius() const {
  if (points_.empty()) return 0.0;
  const double n = static_cast<double>(mass());
  // E[|X - E[X]|^2] = E[|X|^2] - |E[X]|^2.
  return std::sqrt(std::max(
      0.0, sum_r2_ / n - (sum_x_ * sum_x_ + sum_y_ * sum_y_) / (n * n)));
}

Point Launcher::launch(Launch mode, int radius, RandomWalk& random) {
  const auto& ring = sites(mode, radius);
  return ring.at(random.uniform(static_cast<std::uint32_t>(ring.size())));
}

const std::vector<Point>& Launcher::sites(Launch mode, int radius) {
  if (radius < 1 || radius > 2048) {
    throw std::invalid_argument("invalid launch radius");
  }
  if (radius_ != radius || mode_ != mode) {
    sites_.clear();
    if (mode == Launch::Square) {
      for (int x = -radius; x <= radius; ++x) {
        sites_.push_back({x, -radius});
        sites_.push_back({x, radius});
      }
      for (int y = -radius + 1; y < radius; ++y) {
        sites_.push_back({-radius, y});
        sites_.push_back({radius, y});
      }
    } else {
      const int inner = radius * radius;
      const int outer = (radius + 1) * (radius + 1);
      // Digital annulus r <= |x| < r+1. Enumerate its rows, not its area.
      for (int x = -radius; x <= radius; ++x) {
        const int low2 = inner - x * x;
        const int high2 = outer - 1 - x * x;
        int low = static_cast<int>(std::sqrt(low2));
        while (low * low < low2) ++low;
        int high = static_cast<int>(std::sqrt(high2));
        while ((high + 1) * (high + 1) <= high2) ++high;
        while (high * high > high2) --high;
        for (int y = low; y <= high; ++y) {
          sites_.push_back({x, y});
          if (y != 0) sites_.push_back({x, -y});
        }
      }
    }
    radius_ = radius;
    mode_ = mode;
  }
  return sites_;
}

Simulation::Simulation(Config config) : config_(checked(config)) {}

Experiment Simulation::run() {
  using Clock = std::chrono::steady_clock;
  const auto start = Clock::now();
  const auto deadline =
      start + std::chrono::ceil<Clock::duration>(
                  std::chrono::duration<double>(config_.seconds));
  const auto expired = [&] { return Clock::now() >= deadline; };
  RandomWalk random(config_.seed);
  auto seeds = initialPoints(config_, random);
  Cluster cluster(config_, seeds);
  Launcher launcher;
  Experiment result{config_, {}, Stop::Target, 0.0, std::move(seeds)};
  const auto capacity = capacityLimit(config_);
  const auto reserve_mass =
      config_.goal == Goal::Mass ? config_.target : capacity;
  result.attempts.reserve(
      std::min({config_.max_attempts, reserve_mass * 3, std::size_t{100000}}));
  const Area area = effectiveArea(config_);
  const int half = config_.side / 2;
  const bool adaptive = area == Area::AdaptiveSquare;
  const bool adaptive_half = area == Area::HalfPlane;
  const Domain fixed_domain(area, half);
  std::vector<Point> fixed_sites;
  int ring_base = -1;
  bool reached = clusterGoalReached(config_, cluster);
  if (!adaptive && !adaptive_half && !reached && cluster.mass() < capacity) {
    fixed_sites = launcher.sites(config_.launch, half - config_.launch_gap);
    std::erase_if(fixed_sites, [&](Point p) {
      return !fixed_domain.contains(p) || cluster.touchesStickyWall(p);
    });
  }

  while (!reached) {
    if (expired()) {
      result.stop = deadlineStop(config_);
      break;
    }
    if (cluster.mass() >= capacity) {
      result.stop = Stop::AreaLimit;
      break;
    }
    if (result.attempts.size() >= config_.max_attempts) {
      result.stop = Stop::AttemptLimit;
      break;
    }
    Domain domain = fixed_domain;
    std::optional<Point> launch_point;
    if (adaptive) {
      const int base = config_.launch == Launch::Circle
                           ? static_cast<int>(std::ceil(cluster.radius()))
                           : cluster.maxAbs();
      const int launch_radius = base + config_.launch_gap;
      if (launch_radius >= half) {
        result.stop = Stop::AreaLimit;
        break;
      }
      domain =
          Domain(area, std::min(half, launch_radius + config_.escape_margin));
      launch_point = launcher.launch(config_.launch, launch_radius, random);
    } else if (adaptive_half) {
      const int tip = cluster.maxY();
      const int top = halfPlaneHeight(config_, tip);
      domain = Domain(area, half, top);
      if (ring_base != tip) {
        ring_base = tip;
        fixed_sites = launcher.sites(config_.launch,
                                     std::min(half, tip + config_.launch_gap));
        std::erase_if(fixed_sites, [&](Point site) {
          return site.y < std::min(half, tip + 1) || !domain.contains(site);
        });
      }
      launch_point = launchInside(fixed_sites, domain, cluster, half, random, 0,
                                  top, expired);
    } else {
      launch_point = launchInside(fixed_sites, domain, cluster, half, random,
                                  -half, half, expired);
    }
    if (!launch_point) {
      result.stop = deadlineStop(config_);
      break;
    }
    Point p = *launch_point;
    Attempt attempt{Outcome::StepLimit, 0, {}};
    // A single walker: never add a second mobile particle until it finishes.
    for (;;) {
      if (attempt.steps % 256 == 0 && expired()) {
        attempt.outcome = Outcome::TimeLimit;
        result.stop = deadlineStop(config_);
        break;
      }
      const bool touches_cluster = cluster.adjacent(p);
      if ((touches_cluster || cluster.touchesStickyWall(p)) &&
          random.bernoulli(config_.stick_probability)) {
        cluster.attach(p);
        attempt.outcome = Outcome::Attached;
        attempt.point = p;
        reached = clusterGoalReached(config_, cluster);
        break;
      }
      if (attempt.steps == config_.max_steps) break;
      const Point next = random.step(p);
      ++attempt.steps;
      if (!domain.contains(next)) {
        if (config_.boundary == Boundary::Restart) {
          attempt.outcome = Outcome::Escaped;
          break;
        }
        // Reflecting walls and failed sticky contacts reject outside steps.
      } else if (!touches_cluster || !cluster.occupied(next)) {
        // Only a walker touching the cluster can propose an occupied cell.
        p = next;
      }
    }
    result.attempts.push_back(attempt);
    if (attempt.outcome == Outcome::TimeLimit) break;
  }
  result.elapsed_seconds =
      std::chrono::duration<double>(Clock::now() - start).count();
  return result;
}

Cluster reconstruct(const Experiment& e) {
  validate(e.config);
  if (e.attempts.size() > e.config.max_attempts ||
      !std::isfinite(e.elapsed_seconds) || e.elapsed_seconds < 0) {
    throw std::invalid_argument("invalid experiment metadata");
  }
  Cluster c(e.config, e.initial_points);
  const auto capacity = capacityLimit(e.config);
  bool reached = clusterGoalReached(e.config, c);
  for (std::size_t i = 0; i < e.attempts.size(); ++i) {
    const auto& a = e.attempts[i];
    if (reached || c.mass() >= capacity || a.steps > e.config.max_steps ||
        (a.outcome == Outcome::StepLimit && a.steps != e.config.max_steps) ||
        (a.outcome == Outcome::Attached && e.config.stick_probability == 0.0) ||
        (a.outcome == Outcome::Escaped &&
         e.config.boundary != Boundary::Restart) ||
        (a.outcome == Outcome::TimeLimit &&
         (i + 1 != e.attempts.size() || e.stop != deadlineStop(e.config)))) {
      throw std::invalid_argument("inconsistent attempt history");
    }
    if (a.outcome == Outcome::Attached) {
      c.attach(a.point);
      reached = clusterGoalReached(e.config, c);
    }
  }
  const bool invalid_target =
      e.config.goal == Goal::Time
          ? (e.stop == Stop::Target && e.elapsed_seconds < e.config.seconds) ||
                e.stop == Stop::TimeLimit
          : (e.stop == Stop::Target) != reached;
  if (invalid_target || (e.stop == Stop::AttemptLimit &&
                         e.attempts.size() != e.config.max_attempts)) {
    throw std::invalid_argument("inconsistent stop reason");
  }
  return c;
}

}  // namespace dla
