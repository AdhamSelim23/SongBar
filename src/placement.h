#pragma once
// Decides where the widget goes. No Windows calls, so it can be tested on its own.
#include <algorithm>
#include <cstdlib>
#include <vector>

struct Span { int left, right; };  // pixels from the taskbar's left end

enum class Anchor { Left, Right, Exact };

struct Placement { bool fits; int x, width; };

// Free gaps in 0..right that are at least `minWidth` wide.
inline std::vector<Span> FreeGaps(std::vector<Span> taken, int right, int minWidth) {
    std::sort(taken.begin(), taken.end(), [](const Span& a, const Span& b) { return a.left < b.left; });
    std::vector<Span> gaps;
    int from = 0;
    auto add = [&](int to) { if (to - from >= minWidth) gaps.push_back({from, to}); };
    for (const Span& s : taken) {
        add(std::min(s.left, right));
        from = std::max(from, s.right);
    }
    add(right);
    return gaps;
}

// Uses the gap nearest the anchor that holds at least `minWidth`, and up to `fullWidth` of it.
inline Placement Place(const std::vector<Span>& taken, int right, Anchor anchor, int exactX, int minWidth, int fullWidth) {
    const std::vector<Span> gaps = FreeGaps(taken, right, minWidth);
    if (gaps.empty()) return {false, 0, minWidth};
    if (anchor == Anchor::Exact) {
        Placement best{false, 0, 0};
        for (const Span& g : gaps) {
            const int w = std::min(fullWidth, g.right - g.left), x = std::clamp(exactX, g.left, g.right - w);
            if (!best.fits || std::abs(x - exactX) < std::abs(best.x - exactX)) best = {true, x, w};
        }
        return best;
    }
    // Hug the taskbar's end rather than the icons, so the widget stays put as icons come and go.
    const Span g = anchor == Anchor::Left ? gaps.front() : gaps.back();
    const int w = std::min(fullWidth, g.right - g.left), middle = g.left + g.right;
    const bool hugRight = anchor == Anchor::Left ? middle > right : middle >= right;
    return {true, hugRight ? g.right - w : g.left, w};
}

// While dragging: closest x to `wanted` in 0..maxX where `width` touches nothing, or `fallback`.
inline int NearestFree(int wanted, int width, int maxX, const std::vector<Span>& taken, int fallback) {
    const Placement p = Place(taken, maxX + width, Anchor::Exact, wanted, width, width);
    return p.fits ? p.x : fallback;
}
