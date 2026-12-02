// Shared helpers for the core tests. Real-disk tests only ever touch directories created here.
#pragma once
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "qc/file_io.hpp"
#include "qc/filesystem.hpp"
#include "qc/ops.hpp"

namespace qc_test {

// A unique scratch directory below `base` (default: the system temp dir), removed on destruction.
struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const std::filesystem::path& base = std::filesystem::temp_directory_path()) {
        static std::atomic<unsigned> counter{0};
        static const auto salt = std::random_device{}();  // distinguishes concurrent test processes
        path = base / ("qc_core_test_" + std::to_string(salt) + "_" + std::to_string(++counter) + "_" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

inline void write_file(const std::filesystem::path& p, const std::string& content) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << content;
}

inline std::string read_file(const std::filesystem::path& p) {
    const auto text = qc::read_text_file(p);
    return text ? *text : std::string("<unreadable>");
}

// Replays scripted decisions (the last one repeats) and records every conflict it saw.
struct ScriptedResolver final : qc::IConflictResolver {
    std::vector<qc::ConflictDecision> script;
    std::vector<qc::ConflictInfo> seen;
    explicit ScriptedResolver(std::vector<qc::ConflictDecision> s) : script(std::move(s)) {}
    explicit ScriptedResolver(qc::Resolution r, bool all = false) : script{{r, all}} {}
    qc::ConflictDecision resolve(const qc::ConflictInfo& info) override {
        seen.push_back(info);
        return script[std::min(seen.size(), script.size()) - 1];
    }
};

// Runs a plan to completion on the calling thread.
inline qc::JobSummary run_plan(const std::shared_ptr<qc::IFileSystem>& fs, const qc::Plan& plan,
                               std::shared_ptr<qc::IConflictResolver> resolver = nullptr,
                               const qc::OpOptions& opt = {}) {
    qc::FileOpJob job(fs, plan, opt, std::move(resolver));
    return job.run();
}

inline qc::Plan plan_of(qc::IFileSystem& fs, qc::OpKind kind, std::vector<std::filesystem::path> src,
                        const std::filesystem::path& dst, const qc::OpOptions& opt = {}) {
    return qc::make_plan(fs, kind, src, dst, opt);
}

// Names of the direct children, for tree assertions.
inline std::vector<std::string> names_in(qc::IFileSystem& fs, const std::filesystem::path& dir) {
    std::vector<std::string> out;
    if (const auto kids = fs.list_children(dir)) {
        for (const auto& k : *kids) {
            out.push_back(k.filename().string());
        }
    }
    return out;
}

// Wraps copy_file_data so a test can observe or interrupt each chunk.
class HookFs final : public qc::ForwardingFs {
public:
    using ChunkHook = std::function<void(std::uint64_t chunkIndex)>;
    using AfterCopy = std::function<void(const std::filesystem::path& src)>;
    using ForwardingFs::ForwardingFs;

    ChunkHook onChunk;     // called after every copied chunk
    AfterCopy afterCopy;   // called once a copy finished successfully

    std::error_code copy_file_data(const std::filesystem::path& src, const std::filesystem::path& dst,
                                   const qc::ByteProgress& progress, const qc::CancelToken& cancel) override {
        std::uint64_t chunk = 0;
        const auto ec = inner().copy_file_data(
            src, dst,
            [&](std::uint64_t n) {
                progress(n);
                if (onChunk) {
                    onChunk(++chunk);
                }
            },
            cancel);
        if (!ec && afterCopy) {
            afterCopy(src);
        }
        return ec;
    }
};

}  // namespace qc_test
