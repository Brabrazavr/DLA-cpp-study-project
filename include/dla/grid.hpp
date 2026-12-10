#pragma once

#include <cstddef>
#include <stdexcept>
#include <vector>

namespace dla {

struct Point {
  int x{};
  int y{};
  bool operator==(const Point&) const = default;
};

// A grid stores values in one contiguous block, with the origin at its center.
template <class T>
class Grid {
 public:
  explicit Grid(int side, T initial = {})
      : side_(side), cells_(checkedSize(side), initial) {}

  [[nodiscard]] int side() const { return side_; }
  [[nodiscard]] int half() const { return side_ / 2; }
  [[nodiscard]] bool contains(Point p) const {
    return p.x >= -half() && p.x <= half() && p.y >= -half() &&
           p.y <= half();
  }
  T& at(Point p) { return cells_.at(index(p)); }
  const T& at(Point p) const { return cells_.at(index(p)); }

 private:
  static std::size_t checkedSize(int side) {
    if (side < 3 || side > 4097 || side % 2 == 0) {
      throw std::invalid_argument("Grid side must be odd, 3..4097");
    }
    return static_cast<std::size_t>(side) * static_cast<std::size_t>(side);
  }

  [[nodiscard]] std::size_t index(Point p) const {
    if (!contains(p)) throw std::out_of_range("Point outside grid");
    return static_cast<std::size_t>(p.y + half()) *
               static_cast<std::size_t>(side_) +
           static_cast<std::size_t>(p.x + half());
  }

  int side_;
  std::vector<T> cells_;
};

}  // namespace dla
