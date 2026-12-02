// NOT COMPILED ON THIS HOST (macOS only). C++ helpers shared by mac_files.cpp and mac_platform.mm.
#pragma once
#include <vector>

#include "qc/platform/platform.hpp"

namespace qc::mac {

std::vector<Volume> mounted_volumes(bool query_space);
std::expected<SpaceInfo, std::error_code> space_of(const std::filesystem::path& p);

}  // namespace qc::mac
