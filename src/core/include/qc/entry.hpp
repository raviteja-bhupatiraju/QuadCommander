// Compact directory entries. Names live in a per-listing arena; extensions are interned.
#pragma once
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace qc {

enum EntryFlag : std::uint32_t {
    kDir = 1,
    kSymlink = 2,
    kHidden = 4,
    kSystem = 8,
    kReadOnly = 16,
    kExecutable = 32,
    kBroken = 64,     // symlink whose target is missing
    kSizeKnown = 128,  // folder whose recursive size was measured into `size`
};

// 40 bytes per entry. Times are microseconds since the Unix epoch (0 = unknown).
struct Entry {
    std::uint32_t nameOff = 0;
    std::uint32_t nameLen = 0;
    std::int64_t size = 0;
    std::int64_t mtime = 0;
    std::int64_t ctime = 0;
    std::uint32_t flags = 0;
    std::uint16_t ext = 0;  // interned lower-case extension without the dot; 0 = none

    bool is_dir() const noexcept { return flags & kDir; }
    bool operator==(const Entry&) const = default;
};

// Thread-safe string table. Ids are stable; id 0 is the empty string.
class StringInterner {
public:
    StringInterner();
    std::uint16_t intern(std::string_view s);  // returns 0 once the table is full
    std::string_view get(std::uint16_t id) const;

private:
    mutable std::mutex mu_;
    std::deque<std::string> strings_;  // deque: references stay valid as it grows
    std::unordered_map<std::string_view, std::uint16_t> index_;
};

// A chunk produced by a worker; nameOff is relative to `names`.
struct EntryBatch {
    std::string names;
    std::vector<Entry> entries;
    void add(std::string_view name, Entry e);
};

// Lower-case extension of a UTF-8 file name (empty for dot-files and extensionless names).
std::string_view extension_of(std::string_view name);

// extension_of() lower-cased (ASCII), as stored in the interner.
std::string lower_ascii_ext(std::string_view name);

class DirListing {
public:
    explicit DirListing(std::shared_ptr<StringInterner> interner)
        : interner_(std::move(interner)) {}

    void append(EntryBatch&& batch);
    // Records a measured folder size (sets kSizeKnown). Only on a listing no worker reads.
    void set_dir_size(std::size_t i, std::int64_t bytes) noexcept {
        entries_[i].size = bytes;
        entries_[i].flags |= kSizeKnown;
    }
    // Same names and attributes in the same order (a refresh that found nothing new).
    bool operator==(const DirListing& o) const { return arena_ == o.arena_ && entries_ == o.entries_; }
    void clear();
    void reserve(std::size_t n) { entries_.reserve(n); }

    std::size_t size() const noexcept { return entries_.size(); }
    const Entry& operator[](std::size_t i) const noexcept { return entries_[i]; }
    std::string_view name(const Entry& e) const noexcept {
        return std::string_view(arena_).substr(e.nameOff, e.nameLen);
    }
    std::string_view name(std::size_t i) const noexcept { return name(entries_[i]); }
    std::string_view ext(const Entry& e) const { return interner_->get(e.ext); }
    const StringInterner& interner() const noexcept { return *interner_; }

private:
    std::string arena_;
    std::vector<Entry> entries_;
    std::shared_ptr<StringInterner> interner_;
};

}  // namespace qc
