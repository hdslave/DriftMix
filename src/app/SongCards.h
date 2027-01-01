#pragma once

#include "gui/widgets/SongCard.h"
#include "services/library/SongIndex.h"
#include "services/library/SampleLibrary.h"
#include "services/library/Workers.h"

#include <deque>
#include <filesystem>
#include <list>
#include <stop_token>

namespace app
{
// Message-thread cache shared by BROWSE, FILES and the player heads. A new set of visible
// requests displaces pending work. Only one artwork read can occupy a library worker.
class SongCards
{
public:
    explicit SongCards(std::shared_ptr<const services::library::AnalysisLoad> load = {})
        : index_(std::make_shared<services::library::SongIndex>(std::move(load))) {}
    gui::SongCardPtr find(const std::filesystem::path&, bool priority, std::function<void()> redraw);
    std::shared_ptr<services::library::SongIndex> index() const { return index_; }
    bool analysisHeld() const noexcept { return index_->held(); }
    // Priorities are off-screen sort, visible row, selected song. The UI owns the row and its sort key.
    enum class Priority { Sort, Visible, Focus };
    void measure(const std::filesystem::path&, const std::shared_ptr<base::SongTags>&, Priority,
                 std::function<void()> redraw);
    void frame(services::library::Workers&, double nowMs);
    void indexFolders(services::library::Workers&, const services::library::SampleLibrary&, double nowMs);
    void clear();
    bool loadingFrom(std::string_view root) const;

private:
    struct Request
    {
        std::filesystem::path file;
        std::function<void()> redraw;
    };
    struct Entry
    {
        std::filesystem::path file;
        gui::SongCardPtr card;
    };
    struct Measurement
    {
        std::filesystem::path file;
        std::weak_ptr<base::SongTags> tags;
        Priority priority = Priority::Sort;
        std::function<void()> redraw;
    };
    struct Folder
    {
        std::filesystem::path path;
        int depth = 0;
    };
    std::deque<Folder> folders_;
    std::uint64_t revision_ = 0;
    std::filesystem::path indexing_;
    double nextFolder_ = 0;
    Measurement next_;
    std::shared_ptr<services::library::SongIndex> index_;
    std::stop_source cancel_;
    std::list<Entry> recent_;
    std::vector<Request> pending_;
    std::filesystem::path reading_, first_;
    bool fresh_ = true, discard_ = false;
    double readyAt_ = 0;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};
} // namespace app
