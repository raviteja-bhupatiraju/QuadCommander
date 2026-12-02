// Rotating log file in the config directory; installs itself as the core log sink.
#pragma once
#include <filesystem>

#include "qc/log.hpp"

namespace qc::app {

enum class Verbosity { Errors, Warnings, Info, Debug };
void install_file_logging(const std::filesystem::path& logFile, Verbosity v);
void set_verbosity(Verbosity v);
Verbosity parse_verbosity(const std::string& s);

}  // namespace qc::app
