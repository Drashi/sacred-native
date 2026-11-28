#pragma once
#include <cmath>
#include <cstdint>

namespace sacred {
// Turns SDL wheel events into whole notches, the unit WM_MOUSEWHEEL carries (120 each). Pure; the caller passes the
// event's precise delta (SDL_MouseWheelEvent::preciseY) and its timestamp in milliseconds.
//
// The game acts once per WM_MOUSEWHEEL, whatever its size: the world zoom starts a transition to the next of its
// three levels, the savegame list moves by one row. On Windows a wheel detent is one such message. macOS sends a
// classic wheel's detent as one event with a whole delta, but a trackpad, and a mouse with smooth scrolling, as a
// stream of fractional deltas over a quarter of a second or more (a detent comes out as about three lines spread
// over 25 events). SDL folds the stream into whole steps and also reports every event in between with y = 0, so
// the guest saw one detent as three wheel messages plus a crowd of zero-delta ones: the zoom went two levels at
// once and the list jumped and turned back.
//
// A stream (fractional deltas less than `gesture_gap_ms` apart, one direction) gives one notch as soon as it has
// moved `start_lines`, then one more for every further `lines_per_notch`; tiny moves the other way inside a
// stream are ignored until they add up to `start_lines`. Whole deltas outside a stream are a classic wheel's
// detents and pass through unchanged.
class WheelNotches {
public:
    static constexpr float start_lines = 0.3f;
    static constexpr float lines_per_notch = 4.5f;
    static constexpr uint32_t gesture_gap_ms = 200;

    int feed(float precise, uint32_t ms) {
        if (precise == 0.0f) {
            return 0;
        }

        const bool streaming = active_ && ms - last_ms_ <= gesture_gap_ms;
        if (!streaming && precise == std::trunc(precise)) {
            active_ = false;
            return int(precise);
        }

        last_ms_ = ms;
        if (!streaming) {
            start(precise);
            return settle();
        }

        if ((precise > 0) != (moved_ > 0)) {
            reverse_ += precise;
            if (std::fabs(reverse_) < start_lines) {
                return 0;
            }

            start(reverse_);
            return settle();
        }

        reverse_ = 0;
        moved_ += precise;
        return settle();
    }

private:
    void start(float precise) {
        active_ = true;
        moved_ = precise;
        reverse_ = 0;
        sent_ = 0;
    }

    // Notches owed for the distance moved so far in this stream, less the ones already sent.
    int settle() {
        const float distance = std::fabs(moved_);
        const int owed = distance < start_lines ? 0 : 1 + int((distance - start_lines) / lines_per_notch);
        const int notches = owed - sent_;
        sent_ = owed;
        return moved_ > 0 ? notches : -notches;
    }

    bool active_ = false;
    uint32_t last_ms_ = 0;
    float moved_ = 0;
    float reverse_ = 0;
    int sent_ = 0;
};
}
