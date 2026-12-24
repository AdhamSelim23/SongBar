// Checks widget placement at several display scales and icon counts.
#include "../src/placement.h"
#include <cstdio>

static int g_failed;
static void Check(bool ok, const char* what, Placement p) {
    printf("%s  %s (x=%d width=%d)\n", ok ? "ok  " : "FAIL", what, p.x, p.width);
    if (!ok) g_failed++;
}
static bool Clear(const std::vector<Span>& taken, int right, Placement p) {
    for (const Span& s : taken)
        if (p.x < s.right && p.x + p.width > s.left) return false;
    return p.fits && p.x >= 0 && p.x + p.width <= right;
}

int main() {
    // 1920 px taskbar, 634-unit centred icon group, 257-unit tray, 257-unit widget that can shrink to 227.
    for (int scale : {100, 125, 150, 175, 200}) {
        auto px = [&](int v) { return v * scale / 100; };
        const int icons = px(634), right = 1920 - px(257), left = (1920 - icons) / 2;
        std::vector<Span> taken{{left, left + icons}, {right, 1920}};
        for (Anchor a : {Anchor::Left, Anchor::Right, Anchor::Exact}) {
            Placement p = Place(taken, right, a, right - px(257), px(227), px(257));
            if (!p.fits) p = Place(taken, right, a, right - px(147), px(147), px(147));
            char name[80];
            snprintf(name, sizeof name, "%d%% anchor %d", scale, static_cast<int>(a));
            const bool possible = left >= px(147) || right - left - icons >= px(147);
            Check(possible ? Clear(taken, right, p) : !p.fits, name, p);
        }
    }
    std::vector<Span> icons{{643, 1277}};
    Placement p = Place(icons, 1663, Anchor::Right, 0, 227, 257);
    Check(p.x == 1406 && p.width == 257, "beside the tray", p);
    p = Place({{643, 1423}}, 1663, Anchor::Right, 0, 227, 257);
    Check(p.x == 1423 && p.width == 240, "shrinks in a tight gap", p);
    p = Place({{563, 1357}}, 1599, Anchor::Right, 0, 284, 321);
    Check(p.x == 0 && p.width == 321, "moves to the left end when the tray gap is too small", p);
    p = Place({{643, 1277}, {1573, 1692}}, 1694, Anchor::Right, 0, 227, 257);
    Check(p.x == 1316, "keeps clear of another app's widget", p);
    p = Place(icons, 1663, Anchor::Exact, 1200, 257, 257);
    Check(p.x == 1277, "dragged onto icons", p);
    p = Place({{0, 1600}}, 1663, Anchor::Left, 0, 147, 147);
    Check(!p.fits, "full taskbar", p);
    printf("%d failed\n", g_failed);
    return g_failed != 0;
}
