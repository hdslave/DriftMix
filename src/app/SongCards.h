#pragma once

#include "gui/widgets/SongCard.h"
#include "services/library/Workers.h"

#include <filesystem>
#include <list>

namespace app
{
// Message-thread cache shared by BROWSE, FILES and the player heads. A new set of visible
// requests displaces pending work. Only one artwork read can occupy a library worker.
class SongCards
{
public:
    gui::SongCardPtr find(const std::filesystem::path&, bool priority, std::function<void()> redraw);
    void frame(services::library::Workers&, double nowMs);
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
    std::list<Entry> recent_;
    std::vector<Request> pending_;
    std::filesystem::path reading_, first_;
    bool fresh_ = true, discard_ = false;
    double readyAt_ = 0;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};
} // namespace app
