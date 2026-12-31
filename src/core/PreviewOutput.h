#pragma once
#include "core/Transport.h"

namespace sav {
// The show and an editor audition share the one open device (also on single-client ASIO).
// Only the GUI owns players. The callback never increments a reference count or waits for it.
class PreviewOutput {
public:
    // GUI thread. Keep an old player alive through the callback that was using it, if any.
    void set(std::shared_ptr<Transport> player) {
        requested_.store(player.get());
        if (current_ && reading_.load() == current_.get()) retiring_ = std::move(current_);
        current_ = std::move(player);
        collect();
    }
    void collect() {
        if (retiring_ && reading_.load() != retiring_.get()) retiring_.reset();
    }
    // Single audio callback. Publish the reader before checking that the GUI still owns
    // this player. Both pointers use sequential consistency for the hand-off above.
    void render(const Transport& program, float* output, unsigned frames, unsigned channels) noexcept {
        auto* player = requested_.load();
        if (!player) return;
        reading_.store(player);
        if (requested_.load() == player && program.state() != State::Playing &&
            program.state() != State::Held && !program.asyncVoices())
            player->render(output, frames, channels);
        reading_.store(nullptr);
    }
private:
    static_assert(std::atomic<Transport*>::is_always_lock_free);
    std::atomic<Transport*> requested_{nullptr}, reading_{nullptr};
    std::shared_ptr<Transport> current_, retiring_;
};
}
