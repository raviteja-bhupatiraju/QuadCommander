#include "qc/entry.hpp"

namespace qc {

StringInterner::StringInterner() {
    strings_.emplace_back();
    index_.emplace(std::string_view(strings_.back()), std::uint16_t{0});
}

std::uint16_t StringInterner::intern(std::string_view s) {
    std::lock_guard lock(mu_);
    if (const auto it = index_.find(s); it != index_.end()) {
        return it->second;
    }
    if (strings_.size() > 0xFFFF) {
        return 0;
    }
    const auto id = static_cast<std::uint16_t>(strings_.size());
    strings_.emplace_back(s);
    index_.emplace(std::string_view(strings_.back()), id);
    return id;
}

std::string_view StringInterner::get(std::uint16_t id) const {
    std::lock_guard lock(mu_);
    return id < strings_.size() ? std::string_view(strings_[id]) : std::string_view();
}

void EntryBatch::add(std::string_view name, Entry e) {
    e.nameOff = static_cast<std::uint32_t>(names.size());
    e.nameLen = static_cast<std::uint32_t>(name.size());
    names.append(name);
    entries.push_back(e);
}

std::string_view extension_of(std::string_view name) {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 == name.size()) {
        return {};
    }
    return name.substr(dot + 1);
}

std::string lower_ascii_ext(std::string_view name) {
    std::string ext(extension_of(name));
    for (auto& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return ext;
}

void DirListing::append(EntryBatch&& batch) {
    const auto base = static_cast<std::uint32_t>(arena_.size());
    arena_ += batch.names;
    entries_.reserve(entries_.size() + batch.entries.size());
    for (auto e : batch.entries) {
        e.nameOff += base;
        entries_.push_back(e);
    }
}

void DirListing::clear() {
    arena_.clear();
    entries_.clear();
}

}  // namespace qc
