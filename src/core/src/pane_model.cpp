#include "qc/pane_model.hpp"

#include <algorithm>
#include <chrono>
#include <unordered_set>

#include "qc/format.hpp"
#include "qc/listing.hpp"
#include "qc/path_util.hpp"
#include "qc/tree_size.hpp"

namespace qc {
namespace fs = std::filesystem;

std::shared_ptr<PaneModel> PaneModel::create(Deps deps) {
    return std::shared_ptr<PaneModel>(new PaneModel(std::move(deps)));
}

PaneModel::PaneModel(Deps d)
    : d_(std::move(d)), interner_(std::make_shared<StringInterner>()) {
    listing_ = std::make_shared<DirListing>(interner_);
    viewList_ = listing_;
    options_.sort.caseSensitive = d_.caseSensitive;
}

PaneModel::~PaneModel() {
    loadCancel_.cancel();
    viewCancel_.cancel();
}

void PaneModel::add_observer(PaneObserver* o) { observers_.push_back(o); }
void PaneModel::remove_observer(PaneObserver* o) { std::erase(observers_, o); }

void PaneModel::notify(const std::function<void(PaneObserver&)>& f) {
    const auto copy = observers_;  // observers may unregister while being notified
    for (auto* o : copy) {
        f(*o);
    }
}

// ---- navigation --------------------------------------------------------------------------

void PaneModel::navigate(const fs::path& p, bool recordHistory) {
    prevPath_ = path_;
    if (recordHistory) { autoFallback_ = false; }  // a navigation the user asked for
    path_ = p.lexically_normal();
    if (path_.has_filename() == false && path_ != path_.root_path()) {
        path_ = path_.parent_path();  // strip a trailing separator
    }
    recordHistory_ = recordHistory;
    selected_.clear();
    focus_.clear();
    start_load(Mode::Navigate);
    notify([](PaneObserver& o) { o.on_path_changed(); });
    notify([](PaneObserver& o) { o.on_selection_changed(); });
}

bool PaneModel::can_up() const { return path_.has_parent_path() && path_.parent_path() != path_; }

void PaneModel::up() {
    if (can_up()) {
        const auto child = to_utf8(path_.filename());
        navigate(path_.parent_path());
        focus_ = child;  // so the UI can place the cursor on the folder we came from
    }
}

void PaneModel::back() {
    if (history_.can_back()) {
        navigate(history_.back(), false);
    }
}

void PaneModel::forward() {
    if (history_.can_forward()) {
        navigate(history_.forward(), false);
    }
}

void PaneModel::refresh() {
    if (!path_.empty()) {
        start_load(Mode::Refresh);
    }
}

void PaneModel::start_load(Mode mode) {
    if (loading_ && mode_ == Mode::Navigate) {
        mode = Mode::Navigate;  // a refresh of a folder still being opened restarts that navigation (its rows are partial)
    }
    loadCancel_.cancel();
    loadCancel_ = CancelSource();
    mode_ = mode;
    const auto gen = ++gen_;
    pending_ = std::make_shared<DirListing>(interner_);
    if (mode == Mode::Navigate) {
        sizeCancel_.cancel();
        sizeCancel_ = CancelSource();
        ++sizeGen_;
        dirSizes_.clear();
        if (std::exchange(sizeTasks_, 0) > 0) {
            notify([](PaneObserver& o) { o.on_sizing_changed(false); });
        }
        listing_ = pending_;
        viewList_ = listing_;
        view_.clear();
        shownBytesValid_ = false;
        viewCancel_.cancel();
        ++viewGen_;  // a sort of the previous folder may already be posted; it must not apply here
        notify([](PaneObserver& o) { o.on_rows_reset(); });
    }
    if (!loading_) {
        loading_ = true;
        notify([](PaneObserver& o) { o.on_loading_changed(true); });
    }
    const std::weak_ptr<PaneModel> weak = weak_from_this();
    const auto post = d_.post;
    ListCallbacks cb;
    cb.onBatch = [weak, post](std::uint64_t g, EntryBatch&& b) {
        post([weak, g, batch = std::move(b)]() mutable {
            if (auto self = weak.lock()) {
                self->on_batch(g, std::move(batch));
            }
        });
    };
    cb.onDone = [weak, post](std::uint64_t g, std::error_code ec) {
        post([weak, g, ec] {
            if (auto self = weak.lock()) {
                self->on_done(g, ec);
            }
        });
    };
    list_async(*d_.pool, d_.fs, interner_, {path_, gen, loadCancel_.token(), 2000}, std::move(cb));
}

void PaneModel::on_batch(std::uint64_t gen, EntryBatch&& b) {
    if (gen != gen_) {
        return;  // stale result from a previous folder
    }
    const auto before = pending_->size();
    pending_->append(std::move(b));
    if (mode_ != Mode::Navigate) {
        return;  // refresh swaps in at the end
    }
    // While streaming, new rows are appended in arrival order; the final sort follows `done`.
    std::size_t added = 0;
    for (auto i = before; i < pending_->size(); ++i) {
        const Entry& e = (*pending_)[i];
        if ((!options_.showHidden && (e.flags & kHidden)) ||
            (!options_.showSystem && (e.flags & kSystem)) ||
            (filter_.active() && !filter_.matches(pending_->name(e)))) {
            continue;
        }
        view_.push_back(static_cast<std::uint32_t>(i));
        ++added;
    }
    if (added > 0) {
        shownBytesValid_ = false;
        notify([added](PaneObserver& o) { o.on_rows_appended(added); });
    }
}

void PaneModel::on_done(std::uint64_t gen, std::error_code ec) {
    if (gen != gen_) {
        return;
    }
    loading_ = false;
    const bool partial = is_partial_listing(ec);  // rows were read, then the read failed: show them, report it
    if (ec && !partial && ec != std::errc::operation_canceled) {
        notify([](PaneObserver& o) { o.on_loading_changed(false); });
        handle_load_error(ec);
        return;
    }
    bool unchanged = false;
    if (mode_ == Mode::Refresh) {
        stamp_sizes(*pending_);
        unchanged = *pending_ == *listing_;  // skip the sort and the row reset (and their flicker)
        if (!unchanged) {
            listing_ = pending_;
        }
    }
    autoFallback_ = false;
    if (recordHistory_ && mode_ == Mode::Navigate) {
        history_.visit(path_);
    }
    if (!unchanged) {
        rebuild_view();
    }
    notify([](PaneObserver& o) { o.on_loading_changed(false); });
    if (partial) {
        const auto where = path_;
        notify([&](PaneObserver& o) {
            o.on_error(where, ec, qc::format("\"{}\" is only partly listed: {}", to_utf8(where), ec.message()));
        });
    }
}

void PaneModel::handle_load_error(std::error_code ec) {
    const auto failed = path_;
    const bool vanished = ec == std::errc::no_such_file_or_directory ||
                          ec == std::errc::not_a_directory;
    const auto notice = vanished ? qc::format("\"{}\" no longer exists", to_utf8(failed))
                                 : qc::format("Cannot open \"{}\": {}", to_utf8(failed), ec.message());
    notify([&](PaneObserver& o) { o.on_error(failed, ec, notice); });
    if (vanished && can_up()) {
        navigate(path_.parent_path());  // nearest existing parent, found one step per round trip
    } else if (!vanished && mode_ == Mode::Navigate && !autoFallback_ && !prevPath_.empty() && prevPath_ != failed) {
        autoFallback_ = true;  // once: if that folder fails too (a dropped share), stay and show the message
        navigate(fs::path(prevPath_), false);  // stay where we were (copy: navigate() rewrites prevPath_)
    }
}

// ---- view ---------------------------------------------------------------------------------

void PaneModel::rebuild_view() {
    viewCancel_.cancel();
    viewCancel_ = CancelSource();
    const auto vg = ++viewGen_;
    if (loading_ && mode_ == Mode::Navigate) {
        // Partial listing: small enough to rebuild inline; the final sort runs async.
        apply_view(build_view(*listing_, options_, filter_), listing_);
        return;
    }
    const std::weak_ptr<PaneModel> weak = weak_from_this();
    const auto post = d_.post;
    d_.pool->submit([snapshot = listing_, opts = options_,
                     flt = filter_, token = viewCancel_.token(), weak, post, vg] {
        auto v = build_view(*snapshot, opts, flt, token);
        if (token.cancelled()) {
            return;
        }
        post([weak, vg, snapshot, v = std::move(v)]() mutable {
            if (auto self = weak.lock(); self && self->viewGen_ == vg) {
                self->apply_view(std::move(v), snapshot);
            }
        });
    });
}

void PaneModel::apply_view(View&& v, std::shared_ptr<DirListing> over) {
    view_ = std::move(v);
    viewList_ = std::move(over);
    shownBytesValid_ = false;
    prune_selection();
    notify([](PaneObserver& o) { o.on_rows_reset(); });
}

void PaneModel::prune_selection() {
    if (loading_ || selected_.empty()) {
        return;
    }
    // Only visible rows stay selected: an item hidden by the filter or the hidden-files setting
    // must never be acted on while the user cannot see it.
    NameSet existing;
    for (std::size_t r = 0; r < view_.size(); ++r) {
        if (const auto it = selected_.find(name(r)); it != selected_.end()) {
            existing.insert(*it);
        }
    }
    if (existing.size() != selected_.size()) {
        selected_ = std::move(existing);
        notify([](PaneObserver& o) { o.on_selection_changed(); });
    }
}

void PaneModel::set_sort(const SortSpec& s) {
    options_.sort = s;
    rebuild_view();
}

void PaneModel::toggle_sort(SortKey key) {
    auto s = options_.sort;
    s.ascending = (s.key == key) ? !s.ascending : true;
    s.key = key;
    set_sort(s);
}

void PaneModel::set_show_hidden(bool v, bool showSystem) {
    options_.showHidden = v;
    options_.showSystem = showSystem;
    rebuild_view();
}

void PaneModel::set_filter(Filter f) {
    filter_ = std::move(f);
    rebuild_view();
}

fs::path PaneModel::path_of(std::size_t row) const { return path_ / from_utf8(name(row)); }

std::optional<std::size_t> PaneModel::row_of(std::string_view n) const {
    for (std::size_t r = 0; r < view_.size(); ++r) {
        if (name(r) == n) {
            return r;
        }
    }
    return std::nullopt;
}

// ---- selection ----------------------------------------------------------------------------

bool PaneModel::is_selected(std::size_t row) const {
    return !selected_.empty() && row < view_.size() && selected_.contains(name(row));
}

void PaneModel::select_only(std::size_t row) {
    selected_.clear();
    if (row < view_.size()) {
        selected_.insert(std::string(name(row)));
    }
    notify([](PaneObserver& o) { o.on_selection_changed(); });
}

void PaneModel::toggle(std::size_t row) {
    if (row >= view_.size()) {
        return;
    }
    const std::string n(name(row));
    if (!selected_.erase(n)) {
        selected_.insert(n);
    }
    notify([](PaneObserver& o) { o.on_selection_changed(); });
}

void PaneModel::select_range(std::size_t from, std::size_t to, bool additive) {
    if (!additive) {
        selected_.clear();
    }
    if (view_.empty()) {
        return;
    }
    const auto lo = std::min(from, to);
    const auto hi = std::min(std::max(from, to), view_.size() - 1);
    for (auto r = lo; r <= hi; ++r) {
        selected_.insert(std::string(name(r)));
    }
    notify([](PaneObserver& o) { o.on_selection_changed(); });
}

void PaneModel::select_all() {
    selected_.clear();
    for (std::size_t r = 0; r < view_.size(); ++r) {
        selected_.insert(std::string(name(r)));
    }
    notify([](PaneObserver& o) { o.on_selection_changed(); });
}

void PaneModel::select_none() {
    selected_.clear();
    notify([](PaneObserver& o) { o.on_selection_changed(); });
}

void PaneModel::invert_selection() {
    NameSet next;
    for (std::size_t r = 0; r < view_.size(); ++r) {
        const std::string n(name(r));
        if (!selected_.contains(n)) {
            next.insert(n);
        }
    }
    selected_ = std::move(next);
    notify([](PaneObserver& o) { o.on_selection_changed(); });
}

void PaneModel::select_matching(const Filter& f, bool select) {
    for (std::size_t r = 0; r < view_.size(); ++r) {
        if (f.matches(name(r))) {
            const std::string n(name(r));
            if (select) {
                selected_.insert(n);
            } else {
                selected_.erase(n);
            }
        }
    }
    notify([](PaneObserver& o) { o.on_selection_changed(); });
}

void PaneModel::select_same_extension(std::size_t row) {
    if (row >= view_.size()) {
        return;
    }
    const auto id = entry(row).ext;
    for (std::size_t r = 0; r < view_.size(); ++r) {
        if (entry(r).ext == id && !entry(r).is_dir()) {
            selected_.insert(std::string(name(r)));
        }
    }
    notify([](PaneObserver& o) { o.on_selection_changed(); });
}

void PaneModel::select_names(const std::vector<std::string>& names) {
    selected_.clear();
    selected_.insert(names.begin(), names.end());
    notify([](PaneObserver& o) { o.on_selection_changed(); });
}

std::int64_t PaneModel::selected_bytes() const {
    std::int64_t total = 0;
    for (std::size_t r = 0; r < view_.size() && !selected_.empty(); ++r) {
        const auto& e = entry(r);
        if ((!e.is_dir() || (e.flags & kSizeKnown)) && selected_.contains(name(r))) {
            total += entry(r).size;
        }
    }
    return total;
}

std::int64_t PaneModel::shown_bytes() const {
    if (shownBytesValid_) { return shownBytesCache_; }  // the status line asks on every selection change
    std::int64_t total = 0;
    for (std::size_t r = 0; r < view_.size(); ++r) {
        const auto& e = entry(r);
        if (!e.is_dir() || (e.flags & kSizeKnown)) { total += e.size; }
    }
    shownBytesValid_ = true;
    shownBytesCache_ = total;
    return total;
}

std::vector<std::string> PaneModel::selected_names() const {
    std::vector<std::string> out;
    for (std::size_t r = 0; r < view_.size() && out.size() < selected_.size(); ++r) {
        if (selected_.contains(name(r))) {
            out.emplace_back(name(r));
        }
    }
    return out;
}

std::vector<fs::path> PaneModel::selected_paths() const {
    std::vector<fs::path> out;
    for (const auto& n : selected_names()) {
        out.push_back(path_ / from_utf8(n));
    }
    return out;
}

std::optional<std::size_t> PaneModel::find_prefix(std::string_view prefix, std::size_t from) const {
    if (prefix.empty() || view_.empty()) {
        return std::nullopt;
    }
    const auto starts = [&](std::size_t r) {
        const auto n = name(r);
        return n.size() >= prefix.size() &&
               std::equal(prefix.begin(), prefix.end(), n.begin(), [](char a, char b) {
                   return std::tolower(static_cast<unsigned char>(a)) ==
                          std::tolower(static_cast<unsigned char>(b));
               });
    };
    for (std::size_t i = 0; i < view_.size(); ++i) {
        const auto r = (from + i) % view_.size();
        if (starts(r)) {
            return r;
        }
    }
    return std::nullopt;
}

// ---- folder sizes ---------------------------------------------------------------------------

void PaneModel::calculate_folder_sizes(std::vector<std::string> names) {
    if (loading_ || !viewList_) {
        return;
    }
    const auto measurable = [&](std::size_t r) { return entry(r).is_dir() && !(entry(r).flags & kSymlink); };
    const std::unordered_set<std::string_view> wanted(names.begin(), names.end());
    std::vector<std::string> todo;
    for (std::size_t r = 0; r < view_.size(); ++r) {
        if (measurable(r) && (wanted.empty() || wanted.contains(name(r)))) {
            todo.emplace_back(name(r));
        }
    }
    if (todo.empty()) {
        return;
    }
    if (sizeTasks_++ == 0) {
        notify([](PaneObserver& o) { o.on_sizing_changed(true); });
    }
    const std::weak_ptr<PaneModel> weak = weak_from_this();
    d_.pool->submit([fsys = d_.fs, dir = path_, todo = std::move(todo), token = sizeCancel_.token(),
                     post = d_.post, weak, gen = sizeGen_] {
        using Clock = std::chrono::steady_clock;
        std::vector<std::pair<std::string, std::int64_t>> batch;
        auto lastPost = Clock::now();
        const auto send = [&](bool finished) {
            post([weak, gen, finished, b = std::move(batch)]() mutable {
                if (auto self = weak.lock()) {
                    self->apply_folder_sizes(gen, std::move(b), finished);
                }
            });
            batch = {};
            lastPost = Clock::now();
        };
        for (const auto& n : todo) {
            const auto bytes = folder_size(*fsys, dir / from_utf8(n), token);
            if (token.cancelled()) {
                break;
            }
            batch.emplace_back(n, static_cast<std::int64_t>(bytes));
            if (Clock::now() - lastPost > std::chrono::milliseconds(250)) {
                send(false);  // show progress on long runs without re-sorting after every folder
            }
        }
        send(true);
    });
}

void PaneModel::apply_folder_sizes(std::uint64_t gen, std::vector<std::pair<std::string, std::int64_t>>&& sizes,
                                   bool finished) {
    if (gen != sizeGen_) {
        return;  // measured for a folder we have left
    }
    for (auto& [n, bytes] : sizes) {
        dirSizes_[std::move(n)] = bytes;
    }
    if (!sizes.empty() && listing_) {
        stamp_measured_sizes();
    }
    if (finished && sizeTasks_ > 0 && --sizeTasks_ == 0) {
        notify([](PaneObserver& o) { o.on_sizing_changed(false); });
    }
}

// Writes the measured sizes into the current listing: in place when no background sort reads it
// (a worker holds a reference to the snapshot it sorts), else into a copy. Only a size sort needs
// a new order; any other view keeps its rows and just repaints.
void PaneModel::stamp_measured_sizes() {
    const long owners = 1 + (viewList_ == listing_) + (pending_ == listing_);
    const bool shared = listing_.use_count() > owners;
    if (shared) {
        listing_ = std::make_shared<DirListing>(*listing_);
    }
    stamp_sizes(*listing_);
    const bool refreshing = loading_ && mode_ == Mode::Refresh;
    if (!refreshing && (shared || options_.sort.key == SortKey::Size)) {
        rebuild_view();  // a copy must reach the view; a size sort needs the new order
        return;
    }
    if (viewList_ == listing_) {
        shownBytesValid_ = false;
        notify([](PaneObserver& o) { o.on_rows_reset(); });
    }
}

void PaneModel::stamp_sizes(DirListing& l) const {
    if (dirSizes_.empty()) {
        return;
    }
    for (std::size_t i = 0; i < l.size(); ++i) {
        if (l[i].is_dir()) {
            if (const auto it = dirSizes_.find(std::string(l.name(i))); it != dirSizes_.end()) {
                l.set_dir_size(i, it->second);
            }
        }
    }
}

}  // namespace qc
