#pragma once

#include <filesystem>
#include "dla/model.hpp"

namespace dla {

struct ImageOptions {
  int width = 1920;
  int height = 1080;
};

void validateImageOptions(ImageOptions image);
void saveExperiment(const Experiment& e, const std::filesystem::path& file);
[[nodiscard]] Experiment loadExperiment(const std::filesystem::path& file);
void exportResults(const Experiment& e, const std::filesystem::path& directory,
                   ImageOptions image = {});
void printSummary(const Experiment& e);

}  // namespace dla
