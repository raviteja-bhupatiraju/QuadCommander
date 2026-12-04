// Observable state of one browsing tab: path, history, streamed listing, sorted/filtered view,
// selection (by name, so it survives re-sorts and refreshes). UI-thread object: every method
// must be called on the thread that supplied `post`; workers only touch immutable snapshots.
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "qc/cancel.hpp"
#include "qc/entry.hpp"
#include "qc/filesystem.hpp"
#include "qc/filter.hpp"
#include "qc/history.hpp"
#include "qc/thread_pool.hpp"
#include "qc/view.hpp"

namespace qc {

struct PaneObserver {
    virtual ~PaneObserver() = default;
    virtual void on_path_changed() {}
    virtual void on_loading_changed(bool /*loading*/) {}
    virtual void on_rows_reset() {}                       // order or content changed wholesale
    virtual void on_rows_appended(std::size_t /*n*/) {}   // streaming inserts at the end
    virtual void on_selection_changed() {}
    virtual void on_sizing_changed(bool /*busy*/) {}       // folder-size measurement started/finished
    // `notice` is a short human-readable message (permission denied, folder vanished, ...).
    virtual void on_error(const std::filesystem::path& /*where*/, std::error_code /*ec*/,
                          const std::string& /*notice*/) {}
};

class PaneModel : public std::enable_shared_from_this<PaneModel> {
public:
    using Post = std::function<void(std::function<void()>)>;
    struct Deps {
        std::shared_ptr<IFileSystem> fs;
        ThreadPool* pool = nullptr;
        Post post;
        bool caseSensitive = false;
    };

    static std::shared_ptr<PaneModel> create(Deps deps);
    ~PaneModel();

    void add_observer(PaneObserver* o);
    void remove_observer(PaneObserver* o);

    // ---- navigation
    void navigate(const std::filesystem::path& p, bool recordHistory = true);
    void up();
    void back();
    void forward();
    void refresh();  // reloads in the background and swaps in place; selection is kept
    const std::filesystem::path& path() const noexcept { return path_; }
    const History& history() const noexcept { return history_; }
    History& history() noexcept { return history_; }
    bool loading() const noexcept { return loading_; }
    bool can_up() const;

    // ---- rows (view order)
    std::size_t row_count() const noexcept { return view_.size(); }
    std::size_t total_items() const noexcept { return viewList_ ? viewList_->size() : 0; }
    const Entry& entry(std::size_t row) const { return (*viewList_)[view_[row]]; }
    std::string_view name(std::size_t row) const { return viewList_->name(view_[row]); }
    std::string_view ext(std::size_t row) const { return viewList_->ext(entry(row)); }
    std::filesystem::path path_of(std::size_t row) const;
    std::optional<std::size_t> row_of(std::string_view name) const;

    // ---- view options
    const ViewOptions& options() const noexcept { return options_; }
    const Filter& filter() const noexcept { return filter_; }
    void set_sort(const SortSpec& s);
    void toggle_sort(SortKey key);  // same key flips direction
    void set_show_hidden(bool v, bool showSystem);
    void set_filter(Filter f);

    // ---- selection (identity = file name within this folder)
    bool is_selected(std::size_t row) const;
    void select_only(std::size_t row);
    void toggle(std::size_t row);
    void select_range(std::size_t from, std::size_t to, bool additive);
    void select_all();
    void select_none();
    void invert_selection();
    void select_matching(const Filter& f, bool select);
    void select_same_extension(std::size_t row);
    void select_names(const std::vector<std::string>& names);
    std::size_t selected_count() const noexcept { return selected_.size(); }
    std::int64_t selected_bytes() const;
    std::int64_t shown_bytes() const;  // files (and folders with a measured size) in the view
    std::vector<std::string> selected_names() const;  // in view order
    std::vector<std::filesystem::path> selected_paths() const;
    void set_focus_name(std::string name) { focus_ = std::move(name); }
    const std::string& focus_name() const noexcept { return focus_; }

    // Type-ahead: first row at/after `from` whose name starts with `prefix` (case-insensitive).
    std::optional<std::size_t> find_prefix(std::string_view prefix, std::size_t from) const;

    // ---- folder sizes: measured on demand, shown in the size column, kept across refreshes of
    // the same folder and dropped on navigation.
    // Measures the named folders, or every folder in view when `names` is empty.
    void calculate_folder_sizes(std::vector<std::string> names = {});
    bool calculating_sizes() const noexcept { return sizeTasks_ > 0; }

private:
    explicit PaneModel(Deps d);
    enum class Mode { Navigate, Refresh };
    void start_load(Mode mode);
    void on_batch(std::uint64_t gen, EntryBatch&& b);
    void on_done(std::uint64_t gen, std::error_code ec);
    void rebuild_view();
    void apply_view(View&& v, std::shared_ptr<DirListing> over);
    void prune_selection();
    void notify(const std::function<void(PaneObserver&)>& f);
    void handle_load_error(std::error_code ec);
    void apply_folder_sizes(std::uint64_t gen, std::vector<std::pair<std::string, std::int64_t>>&& sizes,
                            bool finished);
    void stamp_measured_sizes();
    void stamp_sizes(DirListing& l) const;

    Deps d_;
    std::filesystem::path path_, prevPath_;
    History history_;
    std::shared_ptr<StringInterner> interner_;
    std::shared_ptr<DirListing> listing_;  // what the view indexes
    std::shared_ptr<DirListing> pending_;  // being filled (== listing_ while navigating)
    std::shared_ptr<DirListing> viewList_;  // the listing `view_` indexes (lags listing_ during a refresh)
    View view_;
    ViewOptions options_;
    Filter filter_;
    // Looked up by string_view (a row's name is one): no string is built per row per check.
    struct NameHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
    };
    using NameSet = std::unordered_set<std::string, NameHash, std::equal_to<>>;
    NameSet selected_;
    mutable bool shownBytesValid_ = false;  // cleared whenever view_ or the rows it shows change
    mutable std::int64_t shownBytesCache_ = 0;
    std::string focus_;
    std::uint64_t gen_ = 0;      // listing generation
    std::uint64_t viewGen_ = 0;  // view-build generation
    CancelSource loadCancel_, viewCancel_;
    Mode mode_ = Mode::Navigate;
    bool loading_ = false;
    bool autoFallback_ = false;  // already went back once after a failed navigation: do not bounce between two bad folders
    bool recordHistory_ = true;
    std::unordered_map<std::string, std::int64_t> dirSizes_;  // measured folder sizes by name
    CancelSource sizeCancel_;
    std::uint64_t sizeGen_ = 0;  // bumped on navigation; older results are dropped
    int sizeTasks_ = 0;
    std::vector<PaneObserver*> observers_;
};

}  // namespace qc
