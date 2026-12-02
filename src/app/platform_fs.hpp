// RealFs decorated with the platform layer: OS trash and accelerated file copy.
#pragma once
#include "qc/filesystem.hpp"
#include "qc/platform/platform.hpp"

namespace qc::app {

class PlatformFs final : public ForwardingFs {
public:
    PlatformFs(std::shared_ptr<IFileSystem> inner, std::shared_ptr<IPlatform> platform)
        : ForwardingFs(std::move(inner)), platform_(std::move(platform)) {}

    std::error_code trash(const std::filesystem::path& p) override { return platform_->trash(p); }
    std::error_code copy_file_data(const std::filesystem::path& src, const std::filesystem::path& dst,
                                   const ByteProgress& progress, const CancelToken& cancel) override;

private:
    std::shared_ptr<IPlatform> platform_;
};

}  // namespace qc::app
