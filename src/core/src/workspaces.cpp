#include "qc/workspaces.hpp"

#include <algorithm>
#include <charconv>

namespace qc {
namespace {

constexpr std::string_view kSeparator = "@@workspace";

std::vector<std::string_view> lines_of(std::string_view text) {
    std::vector<std::string_view> out;
    while (!text.empty()) {
        const auto nl = text.find('\n');
        auto line = text.substr(0, nl);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        out.push_back(line);
        if (nl == std::string_view::npos) {
            break;
        }
        text.remove_prefix(nl + 1);
    }
    return out;
}

std::optional<std::size_t> number(std::string_view s) {
    std::size_t v = 0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    return ec == std::errc{} && p == s.data() + s.size() ? std::optional(v) : std::nullopt;
}

}  // namespace

std::optional<std::size_t> Workspaces::find(const std::string& name) const {
    const auto it = std::ranges::find_if(list_, [&](const Workspace& w) { return w.name == name; });
    return it == list_.end() ? std::nullopt : std::optional(static_cast<std::size_t>(it - list_.begin()));
}

std::optional<std::size_t> Workspaces::find_id(std::uint64_t id) const {
    const auto it = std::ranges::find_if(list_, [&](const Workspace& w) { return w.id == id; });
    return it == list_.end() ? std::nullopt : std::optional(static_cast<std::size_t>(it - list_.begin()));
}

std::size_t Workspaces::add(Workspace w) {
    w.id = ++nextId_;
    const std::size_t at = std::min(active_ + 1, list_.size());
    list_.insert(list_.begin() + static_cast<std::ptrdiff_t>(at), std::move(w));
    return at;
}

bool Workspaces::remove(std::size_t i) {
    if (list_.size() <= 1 || i >= list_.size()) {
        return false;
    }
    list_.erase(list_.begin() + static_cast<std::ptrdiff_t>(i));
    if (i < active_ || active_ >= list_.size()) {
        --active_;  // the one in front keeps its place; closing the last tab activates its left neighbour
    }
    return true;
}

void Workspaces::set_active(std::size_t i) {
    if (i < list_.size()) {
        active_ = i;
    }
}

void Workspaces::move(std::size_t from, std::size_t to) {
    if (from >= list_.size() || to >= list_.size() || from == to) {
        return;
    }
    auto w = std::move(list_[from]);
    list_.erase(list_.begin() + static_cast<std::ptrdiff_t>(from));
    list_.insert(list_.begin() + static_cast<std::ptrdiff_t>(to), std::move(w));
    if (active_ == from) {
        active_ = to;
    } else if (from < active_ && to >= active_) {
        --active_;
    } else if (from > active_ && to <= active_) {
        ++active_;
    }
}

void Workspaces::forget_missing(const std::vector<std::string>& existing) {
    for (auto& w : list_) {
        if (w.name && std::ranges::find(existing, *w.name) == existing.end()) {
            w.name.reset();
            w.dirty = false;  // an unsaved workspace has nothing to differ from
        }
    }
}

void Workspaces::rename(const std::string& from, const std::string& to) {
    for (auto& w : list_) {
        if (w.name == from) {
            w.name = to;
        }
    }
}

std::string Workspaces::save() const {
    std::string out = "active=" + std::to_string(active_) + "\n";
    for (const auto& w : list_) {
        out += std::string(kSeparator) + "\n";
        if (w.name) {
            out += "name=" + *w.name + "\n";
        }
        out += std::string("dirty=") + (w.dirty ? "1" : "0") + "\n";
        out += save_layout(w.setup);
    }
    return out;
}

Workspaces Workspaces::load(std::string_view text) {
    Workspaces ws;
    std::vector<Workspace> list;
    std::size_t active = 0;
    std::string block;
    std::optional<Workspace> cur;
    const auto finish = [&] {
        if (cur) {
            if (auto parsed = load_layout(block); !parsed.usedDefaults) {
                cur->setup = std::move(parsed.session);
                list.push_back(std::move(*cur));
            }
        }
        cur.reset();
        block.clear();
    };
    bool header = true;
    for (const auto line : lines_of(text)) {
        if (line == kSeparator) {
            finish();
            cur = Workspace{};
            header = true;
            continue;
        }
        if (!cur) {
            if (line.starts_with("active=")) {
                active = number(line.substr(7)).value_or(0);
            }
            continue;
        }
        if (header && (line.starts_with("name=") || line.starts_with("config="))) {  // config=: files from before the rename
            cur->name = std::string(line.substr(line.find('=') + 1));
        } else if (header && line.starts_with("dirty=")) {
            cur->dirty = line.substr(6) == "1";
        } else {
            header = false;
            block.append(line).append("\n");
        }
    }
    finish();
    if (!list.empty()) {
        for (auto& w : list) {
            w.id = ++ws.nextId_;
        }
        ws.list_ = std::move(list);
        ws.active_ = std::min(active, ws.list_.size() - 1);
    }
    return ws;
}

}  // namespace qc
