// Wheel shaping unit test: SDL wheel deltas as macOS sends them (classic detents, smooth-scroll streams, trackpad
// swipes) against the notches the guest gets as WM_MOUSEWHEEL messages.
#include "../../platform/wheel_notches.h"
#include <cmath>
#include <cstdio>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const char* what, int got) {
    if (!ok) {
        std::printf("FAIL: %s (got %d)\n", what, got);
        ++failures;
    }
}

// A stream of `count` events `step_ms` apart starting at `ms`, `lines` in all, shaped like a smooth-scroll detent
// (rises, then decays). Returns the notches, and when the first one came (event index) in `first`.
int stream(sacred::WheelNotches& wheel, uint32_t ms, int count, uint32_t step_ms, float lines, int* first = nullptr,
           std::vector<int>* each = nullptr) {
    std::vector<float> weights;
    float total = 0;
    for (int i = 0; i < count; ++i) {
        weights.push_back(std::sin(3.14159f * (i + 0.5f) / count) * (count - i));
        total += weights.back();
    }

    int notches = 0;
    for (int i = 0; i < count; ++i) {
        const int got = wheel.feed(lines * weights[size_t(i)] / total, ms + uint32_t(i) * step_ms);
        if (got && first && *first < 0) {
            *first = i;
        }

        if (each) {
            each->push_back(got);
        }

        notches += got;
    }

    return notches;
}
}

int main() {
    {
        sacred::WheelNotches wheel;
        int got = wheel.feed(0.0f, 0);
        check(got == 0, "a zero delta gives no notch", got);
        got = wheel.feed(1.0f, 10);
        check(got == 1, "classic detent away from the user", got);
        got = wheel.feed(1.0f, 40);
        check(got == 1, "classic detents in quick succession each count", got);
        got = wheel.feed(-1.0f, 70);
        check(got == -1, "classic detent towards the user", got);
        got = wheel.feed(3.0f, 500);
        check(got == 3, "an accelerated classic delta passes through", got);
    }

    {
        // One smooth-scroll detent: about three and a half lines over 25 events 9 ms apart, as recorded on macOS.
        sacred::WheelNotches wheel;
        int first = -1;
        std::vector<int> each;
        int got = stream(wheel, 1000, 25, 9, -3.6f, &first, &each);
        check(got == -1, "a smooth-scroll detent is one notch", got);
        check(first >= 0 && first <= 6, "the notch comes early in the stream", first);
        int messages = 0;
        for (int value : each) {
            messages += value != 0;
        }

        check(messages == 1, "a smooth-scroll detent is one message, no zero-delta ones", messages);
        got = stream(wheel, 1500, 25, 9, -3.6f);
        check(got == -1, "the next detent after a pause is one more notch", got);
        got = stream(wheel, 2000, 25, 9, 3.9f);
        check(got == 1, "a detent the other way is one notch that way", got);
    }

    {
        // A long trackpad swipe: 30 lines over 60 events.
        sacred::WheelNotches wheel;
        int got = stream(wheel, 0, 60, 8, 30.0f);
        check(got == 7, "a long swipe scrolls by its length", got);
    }

    {
        // Small moves the other way at the end of a stream (fingers leaving the trackpad) do not scroll back.
        sacred::WheelNotches wheel;
        int got = stream(wheel, 0, 20, 8, 3.0f);
        check(got == 1, "swipe before the wobble", got);
        got = wheel.feed(-0.05f, 170) + wheel.feed(-0.08f, 178) + wheel.feed(0.1f, 186) + wheel.feed(0.1f, 194);
        check(got == 0, "a wobble inside a stream gives nothing", got);
        // A real turn inside a stream gives a notch the other way at once.
        got = wheel.feed(-0.2f, 202) + wheel.feed(-0.2f, 210);
        check(got == -1, "a real turn inside a stream", got);
    }

    {
        // A whole delta inside a stream is part of the stream, not a classic detent.
        sacred::WheelNotches wheel;
        int got = wheel.feed(0.4f, 0);
        check(got == 1, "stream start", got);
        got = wheel.feed(1.0f, 8) + wheel.feed(1.0f, 16);
        check(got == 0, "whole deltas inside a stream follow the stream's rate", got);
        got = wheel.feed(1.0f, 900);
        check(got == 1, "a whole delta long after the stream is a classic detent", got);
    }

    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }

    std::printf("wheel_tests ok\n");
    return 0;
}
