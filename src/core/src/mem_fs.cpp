// In-memory IFileSystem used by tests. A mutex guards the whole tree; callbacks (list sinks and
// copy progress) are always invoked with the lock released so they may call back into the fs.
#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>

#include "qc/filesystem.hpp"
#include "qc/path_util.hpp"

namespace qc {
namespace fs = std::filesystem;

namespace {
constexpr std::size_t kFirstBatch = 200;
constexpr std::uint64_t kUnlimited = std::uint64_t{1} << 60;
constexpr int kMaxLinkHops = 16;

std::error_code errc_of(std::errc e) { return std::make_error_code(e); }

std::string key_of(const fs::path& p) {
    auto k = p.lexically_normal().generic_string();
    if (k.size() > 1 && k.back() == '/') {
        k.pop_back();
    }
    return k;
}
std::string child_prefix(const std::string& dir) { return dir == "/" ? dir : dir + "/"; }
bool is_below(const std::string& dirKey, const std::string& key) {
    return key.size() > dirKey.size() && key.starts_with(child_prefix(dirKey));
}
std::string parent_key(const std::string& key) { return key_of(fs::path(key).parent_path()); }

std::int64_t now_us() {
    using namespace std::chrono;
    return duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
}

std::uint32_t flags_for_mode(std::uint32_t flags, std::uint32_t mode) {
    flags &= ~(kReadOnly | kExecutable);
    if ((mode & 0222U) == 0) {
        flags |= kReadOnly;
    }
    if ((mode & 0111U) != 0 && !(flags & kDir)) {
        flags |= kExecutable;
    }
    return flags;
}
}  // namespace

struct MemFs::Impl {
    struct Node {
        FileStat st;
        std::string linkTarget;
    };
    struct Failure {
        std::error_code ec;
        FsOp ops;
        std::uint64_t afterBytes;
    };
    struct Mount {
        std::uint64_t volume;
        std::uint64_t free;
    };
    struct Trashed {
        std::string origin;
        std::vector<std::pair<std::string, Node>> nodes;
    };

    mutable std::mutex mu;
    std::map<std::string, Node> nodes;  // key: generic normalized path
    std::map<std::string, std::error_code> listFailures;
    std::map<std::string, Failure> failures;
    std::map<std::string, Mount> mounts;  // key: mount point
    std::vector<Trashed> trashLog;
    std::uint64_t nextId = 1;

    Impl() { mounts["/"] = {1, kUnlimited}; }

    Node& make_node(const std::string& key, std::uint32_t flags, std::uint32_t mode) {
        auto& n = nodes[key];
        n = {};
        n.st.flags = flags_for_mode(flags, mode);
        n.st.mode = mode;
        n.st.id = nextId++;
        n.st.mtime = 0;
        return n;
    }

    Mount& mount_of(const std::string& key) {
        const std::string* best = nullptr;
        for (const auto& [point, m] : mounts) {
            const bool covers = point == "/" || key == point || is_below(point, key);
            if (covers && (!best || point.size() > best->size())) {
                best = &point;
            }
        }
        return mounts.at(*best);
    }

    const Failure* failure_for(const std::string& key, FsOp op) const {
        const auto it = failures.find(key);
        const bool armed = it != failures.end() &&
                           (static_cast<std::uint32_t>(it->second.ops) & static_cast<std::uint32_t>(op)) != 0;
        return armed ? &it->second : nullptr;
    }

    bool failed(const std::string& key, FsOp op, std::error_code& ec) const {
        const auto* f = failure_for(key, op);
        if (f) {
            ec = f->ec;
        }
        return f != nullptr;
    }

    // Resolves a symlink chain to the final node key.
    std::expected<std::string, std::error_code> resolve(std::string key) const {
        for (int hop = 0; hop < kMaxLinkHops; ++hop) {
            const auto it = nodes.find(key);
            if (it == nodes.end()) {
                return std::unexpected(errc_of(std::errc::no_such_file_or_directory));
            }
            if (!(it->second.st.flags & kSymlink)) {
                return key;
            }
            const fs::path target = it->second.linkTarget;
            key = key_of(target.is_absolute() ? target : fs::path(parent_key(key)) / target);
        }
        return std::unexpected(errc_of(std::errc::too_many_symbolic_link_levels));
    }

    // stat as RealFs reports it: identity of the item, kind/size/mtime of the final target.
    std::expected<FileStat, std::error_code> stat_of(const std::string& key) const {
        const auto it = nodes.find(key);
        if (it == nodes.end()) {
            return std::unexpected(errc_of(std::errc::no_such_file_or_directory));
        }
        FileStat s = it->second.st;
        if (!(s.flags & kSymlink)) {
            return s;
        }
        const auto target = resolve(key);
        if (!target) {
            s.flags |= kBroken;
            s.size = 0;
            return s;
        }
        const auto& t = nodes.at(*target).st;
        s.flags |= (t.flags & (kDir | kReadOnly | kExecutable));
        s.size = t.size;
        s.mtime = t.mtime;
        return s;
    }

    bool has_children(const std::string& key) const {
        const auto it = nodes.upper_bound(child_prefix(key));
        return it != nodes.end() && is_below(key, it->first);
    }

    std::error_code check_new_entry(const std::string& key) const {
        const auto parent = nodes.find(parent_key(key));
        if (parent == nodes.end()) {
            return errc_of(std::errc::no_such_file_or_directory);
        }
        if (!parent->second.st.is_dir()) {
            return errc_of(std::errc::not_a_directory);
        }
        return nodes.contains(key) ? errc_of(std::errc::file_exists) : std::error_code{};
    }
};

MemFs::MemFs() : impl_(std::make_shared<Impl>()) {
    impl_->make_node("/", kDir, 0755);
}

void MemFs::add_dir(const fs::path& p) {
    std::lock_guard lock(impl_->mu);
    const auto add = [&](auto&& self, const std::string& k) -> void {
        if (impl_->nodes.contains(k)) {
            return;
        }
        if (k != "/") {
            self(self, parent_key(k));
        }
        impl_->make_node(k, kDir, 0755);
    };
    add(add, key_of(p));
}

void MemFs::add_file(const fs::path& p, std::int64_t size, std::int64_t mtime) {
    add_dir(p.parent_path());
    std::lock_guard lock(impl_->mu);
    auto& n = impl_->make_node(key_of(p), 0, 0644);
    n.st.size = size;
    n.st.mtime = mtime;
}

void MemFs::add_symlink(const fs::path& p, std::string target) {
    add_dir(p.parent_path());
    std::lock_guard lock(impl_->mu);
    impl_->make_node(key_of(p), kSymlink, 0777).linkTarget = std::move(target);
}

void MemFs::fail_listing(const fs::path& p, std::error_code ec) {
    std::lock_guard lock(impl_->mu);
    impl_->listFailures[key_of(p)] = ec;
}

void MemFs::inject_failure(const fs::path& p, std::error_code ec, FsOp ops, std::uint64_t afterBytes) {
    std::lock_guard lock(impl_->mu);
    impl_->failures[key_of(p)] = {ec, ops, afterBytes};
}

void MemFs::clear_failures() {
    std::lock_guard lock(impl_->mu);
    impl_->failures.clear();
    impl_->listFailures.clear();
}

void MemFs::add_volume(const fs::path& mountPoint, std::uint64_t volumeId, std::uint64_t freeBytes) {
    add_dir(mountPoint);
    std::lock_guard lock(impl_->mu);
    impl_->mounts[key_of(mountPoint)] = {volumeId, freeBytes};
}

void MemFs::set_free_space(const fs::path& p, std::uint64_t freeBytes) {
    std::lock_guard lock(impl_->mu);
    impl_->mount_of(key_of(p)).free = freeBytes;
}

std::vector<fs::path> MemFs::trashed() const {
    std::lock_guard lock(impl_->mu);
    std::vector<fs::path> out;
    for (const auto& t : impl_->trashLog) {
        out.emplace_back(t.origin);
    }
    return out;
}

bool MemFs::exists(const fs::path& p) const {
    std::lock_guard lock(impl_->mu);
    return impl_->nodes.contains(key_of(p));
}

std::error_code MemFs::list(const fs::path& dir, StringInterner& interner, const BatchSink& sink,
                            const CancelToken& cancel, std::size_t batchSize) {
    std::vector<EntryBatch> batches;
    {
        std::lock_guard lock(impl_->mu);
        const auto k = key_of(dir);
        if (const auto f = impl_->listFailures.find(k); f != impl_->listFailures.end()) {
            return f->second;
        }
        const auto self = impl_->nodes.find(k);
        if (self == impl_->nodes.end()) {
            return errc_of(std::errc::no_such_file_or_directory);
        }
        // A symlink to a directory lists its target, like the OS does.
        const auto target = impl_->resolve(k);
        if (!target || !impl_->nodes.at(*target).st.is_dir()) {
            return errc_of(std::errc::not_a_directory);
        }
        const auto prefix = child_prefix(*target);
        EntryBatch batch;
        for (auto it = impl_->nodes.upper_bound(prefix); it != impl_->nodes.end(); ++it) {
            if (!it->first.starts_with(prefix)) {
                break;
            }
            const std::string_view rest = std::string_view(it->first).substr(prefix.size());
            if (rest.empty() || rest.find('/') != std::string_view::npos) {
                continue;  // the directory itself, or a deeper descendant
            }
            if (cancel.cancelled()) {
                return {};
            }
            const auto st = impl_->stat_of(it->first).value();
            Entry e;
            e.flags = st.flags | (rest.front() == '.' ? kHidden : 0U);  // POSIX convention, like RealFs
            e.size = st.size;
            e.mtime = st.mtime;
            if (!e.is_dir()) {
                e.ext = interner.intern(lower_ascii_ext(rest));
            }
            batch.add(rest, e);
            if (batch.entries.size() >= (batches.empty() ? std::min(batchSize, kFirstBatch) : batchSize)) {
                batches.push_back(std::move(batch));
                batch = {};
            }
        }
        if (!batch.entries.empty()) {
            batches.push_back(std::move(batch));
        }
    }
    for (auto& b : batches) {
        sink(std::move(b));
    }
    return {};
}

std::expected<FileStat, std::error_code> MemFs::stat(const fs::path& p) {
    std::lock_guard lock(impl_->mu);
    return impl_->stat_of(key_of(p));
}

std::error_code MemFs::make_dir(const fs::path& p) {
    std::lock_guard lock(impl_->mu);
    const auto k = key_of(p);
    std::error_code ec;
    if (impl_->failed(k, FsOp::MakeDir, ec)) {
        return ec;
    }
    if (ec = impl_->check_new_entry(k); ec) {
        return ec;
    }
    impl_->make_node(k, kDir, 0755).st.mtime = now_us();
    return {};
}

std::error_code MemFs::rename(const fs::path& from, const fs::path& to) {
    std::lock_guard lock(impl_->mu);
    auto& nodes = impl_->nodes;
    const auto a = key_of(from);
    const auto b = key_of(to);
    std::error_code ec;
    if (impl_->failed(a, FsOp::Rename, ec) || impl_->failed(b, FsOp::Rename, ec)) {
        return ec;
    }
    const auto src = nodes.find(a);
    if (src == nodes.end()) {
        return errc_of(std::errc::no_such_file_or_directory);
    }
    if (a == b) {
        return {};
    }
    const auto parent = nodes.find(parent_key(b));
    if (parent == nodes.end() || !parent->second.st.is_dir()) {
        return errc_of(std::errc::no_such_file_or_directory);
    }
    if (impl_->mount_of(a).volume != impl_->mount_of(b).volume) {
        return errc_of(std::errc::cross_device_link);
    }
    if (is_below(a, b)) {
        return errc_of(std::errc::invalid_argument);
    }
    if (const auto dst = nodes.find(b); dst != nodes.end()) {
        const bool srcDir = src->second.st.is_dir() && !src->second.st.is_symlink();
        const bool dstDir = dst->second.st.is_dir() && !dst->second.st.is_symlink();
        if (srcDir != dstDir) {
            return errc_of(dstDir ? std::errc::is_a_directory : std::errc::not_a_directory);
        }
        if (dstDir && impl_->has_children(b)) {
            return errc_of(std::errc::directory_not_empty);
        }
        nodes.erase(dst);
    }
    // Re-key the node and its whole subtree; ids and attributes travel with the nodes.
    std::vector<std::pair<std::string, Impl::Node>> moved;
    moved.emplace_back(b, src->second);
    for (auto it = nodes.upper_bound(child_prefix(a)); it != nodes.end() && is_below(a, it->first); ++it) {
        moved.emplace_back(b + it->first.substr(a.size()), it->second);
    }
    nodes.erase(a);
    std::erase_if(nodes, [&](const auto& kv) { return is_below(a, kv.first); });
    for (auto& [k, n] : moved) {
        nodes[k] = std::move(n);
    }
    return {};
}

std::error_code MemFs::remove(const fs::path& p) {
    std::lock_guard lock(impl_->mu);
    const auto k = key_of(p);
    std::error_code ec;
    if (impl_->failed(k, FsOp::Remove, ec)) {
        return ec;
    }
    const auto it = impl_->nodes.find(k);
    if (it == impl_->nodes.end()) {
        return errc_of(std::errc::no_such_file_or_directory);
    }
    if (it->second.st.is_dir() && !it->second.st.is_symlink() && impl_->has_children(k)) {
        return errc_of(std::errc::directory_not_empty);
    }
    if (!it->second.st.is_dir() && !it->second.st.is_symlink()) {
        auto& m = impl_->mount_of(k);
        m.free = std::min<std::uint64_t>(kUnlimited, m.free + static_cast<std::uint64_t>(it->second.st.size));
    }
    impl_->nodes.erase(it);
    return {};
}

std::error_code MemFs::create_symlink(const fs::path& target, const fs::path& link) {
    std::lock_guard lock(impl_->mu);
    const auto k = key_of(link);
    std::error_code ec;
    if (impl_->failed(k, FsOp::Symlink, ec) || (ec = impl_->check_new_entry(k))) {
        return ec;
    }
    impl_->make_node(k, kSymlink, 0777).linkTarget = target.generic_string();
    return {};
}

std::error_code MemFs::create_hardlink(const fs::path& existing, const fs::path& link) {
    std::lock_guard lock(impl_->mu);
    const auto src = key_of(existing);
    const auto k = key_of(link);
    std::error_code ec;
    if (impl_->failed(k, FsOp::Symlink, ec) || (ec = impl_->check_new_entry(k))) {
        return ec;
    }
    const auto it = impl_->nodes.find(src);
    if (it == impl_->nodes.end()) {
        return errc_of(std::errc::no_such_file_or_directory);
    }
    if (it->second.st.is_dir() || it->second.st.is_symlink()) {
        return errc_of(std::errc::operation_not_permitted);
    }
    if (impl_->mount_of(src).volume != impl_->mount_of(k).volume) {
        return errc_of(std::errc::cross_device_link);
    }
    impl_->nodes[k] = it->second;  // same id: both names are one file
    return {};
}

std::expected<fs::path, std::error_code> MemFs::read_symlink(const fs::path& link) {
    std::lock_guard lock(impl_->mu);
    const auto it = impl_->nodes.find(key_of(link));
    if (it == impl_->nodes.end()) {
        return std::unexpected(errc_of(std::errc::no_such_file_or_directory));
    }
    if (!(it->second.st.flags & kSymlink)) {
        return std::unexpected(errc_of(std::errc::invalid_argument));
    }
    return fs::path(it->second.linkTarget);
}

std::error_code MemFs::copy_file_data(const fs::path& src, const fs::path& dst,
                                      const ByteProgress& progress, const CancelToken& cancel) {
    const auto dk = key_of(dst);
    std::uint64_t total = 0;
    // A failure with afterBytes == 0 fails the copy up front; otherwise it trips mid-copy.
    constexpr auto kNoLimit = ~std::uint64_t{0};
    std::uint64_t writeLimit = kNoLimit;
    std::uint64_t readLimit = kNoLimit;
    std::error_code writeEc, readEc;
    {
        std::lock_guard lock(impl_->mu);
        const auto sk = impl_->resolve(key_of(src));
        if (!sk) {
            return sk.error();
        }
        const auto& sn = impl_->nodes.at(*sk);
        if (sn.st.is_dir()) {
            return errc_of(std::errc::is_a_directory);
        }
        if (const auto* f = impl_->failure_for(*sk, FsOp::ReadData)) {
            if (f->afterBytes == 0) {
                return f->ec;
            }
            readLimit = f->afterBytes;
            readEc = f->ec;
        }
        if (const auto* f = impl_->failure_for(dk, FsOp::WriteData)) {
            if (f->afterBytes == 0) {
                return f->ec;
            }
            writeLimit = f->afterBytes;
            writeEc = f->ec;
        }
        std::error_code ec;
        if ((ec = impl_->check_new_entry(dk)) && ec != errc_of(std::errc::file_exists)) {
            return ec;
        }
        const auto existing = impl_->nodes.find(dk);
        if (existing != impl_->nodes.end()) {
            if (existing->second.st.is_dir()) {
                return errc_of(std::errc::is_a_directory);
            }
            if (existing->second.st.id == sn.st.id) {
                return errc_of(std::errc::device_or_resource_busy);  // would truncate itself
            }
        }
        total = static_cast<std::uint64_t>(sn.st.size);
        // Truncate/create the destination: contents are in-memory sizes only.
        auto& d = impl_->make_node(dk, 0, 0644);
        d.st.mtime = now_us();
    }
    std::uint64_t done = 0;
    while (done < total) {
        if (cancel.cancelled()) {
            return errc_of(std::errc::operation_canceled);
        }
        const std::uint64_t chunk = std::min<std::uint64_t>(kCopyChunkBytes, total - done);
        {
            std::lock_guard lock(impl_->mu);
            if (done + chunk > readLimit) {
                return readEc;
            }
            if (done + chunk > writeLimit) {
                return writeEc;
            }
            auto& m = impl_->mount_of(dk);
            if (m.free < chunk) {
                return errc_of(std::errc::no_space_on_device);
            }
            m.free -= chunk;
            impl_->nodes.at(dk).st.size = static_cast<std::int64_t>(done + chunk);
        }
        done += chunk;
        progress(chunk);
    }
    return {};
}

std::error_code MemFs::set_times(const fs::path& p, std::int64_t mtime) {
    std::lock_guard lock(impl_->mu);
    const auto k = key_of(p);
    std::error_code ec;
    if (impl_->failed(k, FsOp::Attributes, ec)) {
        return ec;
    }
    const auto it = impl_->nodes.find(k);
    if (it == impl_->nodes.end()) {
        return errc_of(std::errc::no_such_file_or_directory);
    }
    it->second.st.mtime = mtime;
    return {};
}

std::error_code MemFs::set_permissions(const fs::path& p, std::uint32_t mode) {
    std::lock_guard lock(impl_->mu);
    const auto k = key_of(p);
    std::error_code ec;
    if (impl_->failed(k, FsOp::Attributes, ec)) {
        return ec;
    }
    const auto it = impl_->nodes.find(k);
    if (it == impl_->nodes.end()) {
        return errc_of(std::errc::no_such_file_or_directory);
    }
    it->second.st.mode = mode & 07777U;
    it->second.st.flags = flags_for_mode(it->second.st.flags, it->second.st.mode);
    return {};
}

std::expected<std::uint64_t, std::error_code> MemFs::free_space(const fs::path& p) {
    std::lock_guard lock(impl_->mu);
    return impl_->mount_of(key_of(p)).free;
}

std::expected<bool, std::error_code> MemFs::same_file(const fs::path& a, const fs::path& b) {
    std::lock_guard lock(impl_->mu);
    const auto ka = impl_->resolve(key_of(a));
    const auto kb = impl_->resolve(key_of(b));
    if (!ka || !kb) {
        return std::unexpected(!ka ? ka.error() : kb.error());
    }
    return impl_->nodes.at(*ka).st.id == impl_->nodes.at(*kb).st.id;
}

std::expected<std::uint64_t, std::error_code> MemFs::volume_id(const fs::path& p) {
    std::lock_guard lock(impl_->mu);
    return impl_->mount_of(key_of(p)).volume;  // path need not exist: mounts are prefix-based
}

std::error_code MemFs::trash(const fs::path& p) {
    std::lock_guard lock(impl_->mu);
    const auto k = key_of(p);
    std::error_code ec;
    if (impl_->failed(k, FsOp::Trash, ec)) {
        return ec;
    }
    const auto it = impl_->nodes.find(k);
    if (it == impl_->nodes.end()) {
        return errc_of(std::errc::no_such_file_or_directory);
    }
    Impl::Trashed rec{k, {{k, it->second}}};
    for (auto c = impl_->nodes.upper_bound(child_prefix(k)); c != impl_->nodes.end() && is_below(k, c->first); ++c) {
        rec.nodes.emplace_back(c->first, c->second);
    }
    std::erase_if(impl_->nodes, [&](const auto& kv) { return kv.first == k || is_below(k, kv.first); });
    impl_->trashLog.push_back(std::move(rec));
    return {};
}

}  // namespace qc
