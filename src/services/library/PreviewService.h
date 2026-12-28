// DriftMix BROWSE and FILES call transport() explicitly. Play starts the preview or resumes its
// current buffer. Pause holds the reader, and stop() discards the position. The legacy debounced
// focus API remains available to library clients. DriftMix only passes it an empty path to clear focus.
//
// References: onPlay's receiver takes its own reference (as EngineBridge::installSample does) and returns false when
// it could not take the buffer. Preview buffers that are not pooled belong to this service, which frees one once its
// count is back to 0 (tick(), never on the audio thread). Budget: ≤ 80 ms after the debounce for a file ≤ 5 s
// (bench_decode `decode_preview_5s`). Message thread only; the owner calls tick() once per frame.
#pragma once

#include "base/Result.h"
#include "dsp/SampleBuffer.h"
#include "services/library/AnalysisLoad.h"
#include "services/library/SamplePool.h"
#include "services/library/Decoder.h"
#include "services/library/Workers.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace services::library
{
struct PreviewSeek;
class PreviewService
{
public:
    static constexpr double kDebounceMs = 120;
    static constexpr double kMaxSeconds = 30;
    static constexpr std::int64_t kLimitBytes = 256ll << 20; // a preview never takes more than this
    using Clock = std::function<double()>;                   // milliseconds, monotonic (default: base::os)

    PreviewService(SamplePool&, Workers&, double engineRate, Clock clock = {});
    ~PreviewService();
    PreviewService(const PreviewService&) = delete;
    PreviewService& operator= (const PreviewService&) = delete;

    void setPlaybackLoad(std::shared_ptr<const AnalysisLoad> load) { load_ = std::move(load); }
    void setEngineRate(double rate) noexcept { rate_ = rate; }
    void focus(const std::filesystem::path& file, bool memoryOnly = false); // the browser's focus moved to this file (a folder / none: {})
    // A deliberate action in DriftMix. Selection alone never calls this or arms the focus debounce.
    // The worker's token keeps preview disabled until even a cancelled scan has stopped.
    bool suspendForAnalysis(const std::shared_ptr<const std::filesystem::path>& file);
    bool suspended() const noexcept { return ! offline_.expired(); }
    bool playFile(const std::filesystem::path&, bool memoryOnly = false, int position = -1);
    bool previewing(const std::filesystem::path&) const;
    bool paused(const std::filesystem::path&) const;
    bool transport(const std::filesystem::path&, bool play, bool memoryOnly = false);
    // Coalesce knob turns on an active preview. Never start one on a selection.
    bool seekPlaying(const std::filesystem::path&, int position);
    // Explicit LINK SEND seek in thousandths of the focused song. No deck is opened or modified.
    bool section(int position);
    void setEnabled(bool); // controls the legacy focus API only
    bool enabled() const noexcept { return enabled_; }
    void playClip(const std::filesystem::path&, SampleBufferPtr); // explicit audition of an edited file region
    // Frames [from, to) of a sample in memory, once or looped; restart = false moves the edges of the one sounding now.
    // No copy: `onAudition`'s receiver holds the buffer. False: it could not be taken.
    bool audition(const std::filesystem::path&, const dsp::SampleBuffer*, std::int64_t from, std::int64_t to, bool loop,
                  bool restart = true);
    bool stop(); // silence now (leaving BROWSE, loading the file)
    void tick(); // frame loop: debounce, frees spent buffers

    const std::filesystem::path& focused() const noexcept { return focused_; }
    const std::filesystem::path& playing() const noexcept { return playing_; } // last file handed to onPlay
    std::size_t ownedBuffers() const noexcept { return owned_.size(); }
    bool loading() const noexcept { return ! reads_.empty() || pending_ || pendingSection_ >= 0; }
    bool loadingFrom(std::string_view root) const noexcept;

    std::function<bool(bool)> onPause; // true holds the existing reader, false resumes it
    std::function<bool()> onActive;    // includes a held preview and an install awaiting its first block
    std::function<bool(const dsp::SampleBuffer*)> onPlay; // nullptr = stop the preview
    std::function<bool(const dsp::SampleBuffer*, std::int64_t from, std::int64_t to, bool loop, bool restart)> onAudition;
    std::function<void(const base::Error&)> onError;      // a file that cannot be previewed

private:
    void start(const std::filesystem::path&, int position = -1);
    void publish(const std::filesystem::path&, const dsp::SampleBuffer*);
    double now() const;
    void supersede() noexcept;

    SamplePool& pool_;
    Workers& workers_;
    double rate_;
    Clock clock_;
    bool enabled_ = true, memoryOnly_ = false;
    std::weak_ptr<const std::filesystem::path> offline_;
    std::shared_ptr<const AnalysisLoad> load_;
    std::filesystem::path focused_, playing_;
    double focusAt_ = 0, playingUntil_ = 0;
    bool pending_ = false, paused_ = false;
    int pendingSection_ = -1; // thousandths, set only by seekPlaying
    std::shared_ptr<const PreviewSeek> lastSeek_;
    struct Read;
    std::vector<std::shared_ptr<Read>> reads_; // cancelled reads stay busy until the worker returns
    std::vector<const dsp::SampleBuffer*> owned_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};
} // namespace services::library
