#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "dla/io.hpp"
#include "dla/model.hpp"

namespace {

template <class T>
T number(std::string_view text) {
  T value{};
  const auto [end, ec] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (ec != std::errc{} || end != text.data() + text.size()) {
    throw std::invalid_argument("Invalid number: " + std::string(text));
  }
  return value;
}

double real(const std::string& text) {
  std::size_t pos = 0;
  const double value = std::stod(text, &pos);
  if (pos != text.size() || !std::isfinite(value)) {
    throw std::invalid_argument("Invalid number: " + text);
  }
  return value;
}

bool reserveDirectory(const std::filesystem::path& path) {
  namespace fs = std::filesystem;
  std::error_code error;
  if (fs::create_directory(path, error)) return true;
  if (!error || error == std::errc::file_exists) return false;
  std::error_code status_error;
  if (fs::exists(fs::symlink_status(path, status_error))) return false;
  throw fs::filesystem_error("Cannot create output directory", path, error);
}

std::filesystem::path reserveOutput(std::filesystem::path path) {
  namespace fs = std::filesystem;
  if (!path.empty()) {
    if (path.has_parent_path()) fs::create_directories(path.parent_path());
    if (!reserveDirectory(path)) {
      throw std::runtime_error("Output name already in use: " + path.string());
    }
    return path;
  }

  const fs::path root = "results";
  fs::create_directories(root);
  for (std::size_t n = 1;; ++n) {
    path = root / ("run-" + std::to_string(n));
    if (reserveDirectory(path)) return path;
  }
}

void help() {
  std::cout << R"(DLA Laboratory — MVP
Usage:
  dla run [options]
  dla replay experiment.dla [--out DIR] [--width W --height H]

Options for run (default):
  --side 401           Odd square grid side, 21..4097
  --particles 1000     Target total mass, up to 10000000 and within area capacity
  --goal mass          mass (particles) | time (seconds) | radius | gyration
  --goal-value 25      Threshold in grid cells for radius or gyration goals
  --seed 42            RNG seed (uint32)
  --seed-count 1       Number of initial points (0 starts empty)
  --seed-radius 0      Radius of a filled initial disk; 0 selects points
  --stick-probability 1  Attachment probability per contact check, 0..1
  --launch circle      circle | square
  --area adaptive-square  adaptive-square | square | circle | half-plane | fixed-half-plane
  --boundary restart   restart | reflect | stick (fixed square if area omitted)
  --gap 5              Launch gap from the cluster (adaptive) or wall (fixed)
  --margin 24          Outer boundary beyond launch distance in adaptive areas
  --steps 100000       Limit per trajectory
  --attempts 100000    Maximum launch attempts, up to 10000000
  --seconds 30         Simulation time limit in seconds, up to 60
Common:
  --out DIR            An unused directory (default: first free results/run-N)
  --width 1920 --height 1080   Export image resolution

Files: experiment.dla, growth.csv, trajectories.csv, metrics.json, cluster.svg, replay.html
Open replay.html in a browser to play the saved growth and export PNG.
)";
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const std::string command = argc > 1 ? argv[1] : "run";
    if (command == "--help" || command == "-h") {
      help();
      return 0;
    }
    if (command != "run" && command != "replay") {
      throw std::invalid_argument("Expected run, replay or --help");
    }
    const bool replay = command == "replay";
    if (replay && argc < 3) throw std::invalid_argument("Missing experiment file");
    dla::Config c;
    dla::ImageOptions image;
    std::filesystem::path directory;
    for (int i = replay ? 3 : 2; i < argc; ++i) {
      const std::string key = argv[i];
      if (key == "--help") {
        help();
        return 0;
      }
      if (i + 1 >= argc) throw std::invalid_argument("Missing value for " + key);
      const std::string value = argv[++i];
      if (key == "--out") {
        if (value.empty()) throw std::invalid_argument("Empty --out directory");
        directory = value;
      } else if (key == "--width")
        image.width = number<int>(value);
      else if (key == "--height")
        image.height = number<int>(value);
      else if (replay)
        throw std::invalid_argument("Unknown replay option: " + key);
      else if (key == "--side")
        c.side = number<int>(value);
      else if (key == "--particles")
        c.target = number<std::size_t>(value);
      else if (key == "--goal")
        c.goal = dla::parseGoal(value);
      else if (key == "--goal-value")
        c.goal_value = number<double>(value);
      else if (key == "--seed")
        c.seed = number<std::uint32_t>(value);
      else if (key == "--seed-count")
        c.seed_count = number<std::size_t>(value);
      else if (key == "--seed-radius")
        c.seed_radius = number<int>(value);
      else if (key == "--stick-probability")
        c.stick_probability = number<double>(value);
      else if (key == "--launch")
        c.launch = dla::parseLaunch(value);
      else if (key == "--area")
        c.area = dla::parseArea(value);
      else if (key == "--boundary")
        c.boundary = dla::parseBoundary(value);
      else if (key == "--gap") c.launch_gap = number<int>(value);
      else if (key == "--margin") c.escape_margin = number<int>(value);
      else if (key == "--steps") c.max_steps = number<std::uint64_t>(value);
      else if (key == "--attempts")
        c.max_attempts = number<std::size_t>(value);
      else if (key == "--seconds")
        c.seconds = real(value);
      else
        throw std::invalid_argument("Unknown option: " + key);
    }
    dla::validateImageOptions(image);
    if (!replay) dla::validateRun(c);
    directory = reserveOutput(directory);
    try {
      const auto experiment =
          replay ? dla::loadExperiment(argv[2]) : dla::Simulation(c).run();
      dla::exportResults(experiment, directory, image);
      dla::printSummary(experiment);
    } catch (...) {
      std::error_code ignored;
      std::filesystem::remove(directory,
                              ignored);  // Only removes an empty directory.
      throw;
    }
    std::cout << "Output: " << directory.string() << '\n';
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "Error: " << e.what() << "\nUse dla --help\n";
    return 1;
  }
}
