#pragma once
#include <atomic>
#include <future>
#include <memory>
#include <vector>

// Owned by the synth thread. Only the start gate and the stop flag are shared with the disk worker.
class FontPreloads {
    struct Job {
        unsigned font;
        std::shared_ptr<std::atomic<bool>> claimed, stop;
        std::future<void> done;
    };
    std::vector<Job> jobs;
public:
    // load(stop): reads the font; it looks at stop between its parts and returns early once set
    template<class Submit, class Load>
    void add(unsigned font, Submit submit, Load load) {
        auto gate = std::make_shared<std::atomic<bool>>(false);
        auto stop = std::make_shared<std::atomic<bool>>(false);
        auto done = submit([gate, stop, load]() {
            if (!gate->exchange(true)) load(*stop);
        });
        jobs.push_back({font, gate, stop, std::move(done)});
    }

    void cancel(unsigned font = 0) {
        // Claim all waiting jobs and stop the running one before waiting for it. Cancelled
        // closures own only their flags and values, never the synth or a live handle.
        // (Closing while a 450 MB font was read waited 10-15 s for it, 2026-12-12.)
        for (auto &j : jobs)
            if (!font || j.font == font) {
                j.stop->store(true);
                if (!j.claimed->exchange(true))
                    j.done = {};
            }
        for (auto i = jobs.begin(); i != jobs.end();) {
            if (font && i->font != font) { ++i; continue; }
            if (i->done.valid()) i->done.wait();
            i = jobs.erase(i);
        }
    }
};
