#include "PeakCache.h"

#include <algorithm>

void PeakCache::build(const AudioBuffer &b)
{
    m_levels.clear();
    const int ch = b.channels();
    const int64_t n = b.frames();
    if (ch == 0 || n == 0)
        return;
    Level base;
    base.block = 64;
    const int64_t blocks = (n + base.block - 1) / base.block;
    base.mins.assign(size_t(ch), std::vector<float>(size_t(blocks)));
    base.maxs.assign(size_t(ch), std::vector<float>(size_t(blocks)));
    for (int c = 0; c < ch; ++c) {
        const float *x = b.channel(c);
        for (int64_t k = 0; k < blocks; ++k) {
            const int64_t s = k * base.block, e = std::min(n, s + base.block);
            float mn = x[s], mx = x[s];
            for (int64_t i = s + 1; i < e; ++i) {
                mn = std::min(mn, x[i]);
                mx = std::max(mx, x[i]);
            }
            base.mins[size_t(c)][size_t(k)] = mn;
            base.maxs[size_t(c)][size_t(k)] = mx;
        }
    }
    m_levels.push_back(std::move(base));
    while (m_levels.back().mins[0].size() > 64) {
        const Level &prev = m_levels.back();
        Level next;
        next.block = prev.block * 4;
        const size_t pb = prev.mins[0].size();
        const size_t nb = (pb + 3) / 4;
        next.mins.assign(size_t(ch), std::vector<float>(nb));
        next.maxs.assign(size_t(ch), std::vector<float>(nb));
        for (int c = 0; c < ch; ++c)
            for (size_t k = 0; k < nb; ++k) {
                float mn = prev.mins[size_t(c)][k * 4], mx = prev.maxs[size_t(c)][k * 4];
                for (size_t j = k * 4 + 1; j < std::min(pb, k * 4 + 4); ++j) {
                    mn = std::min(mn, prev.mins[size_t(c)][j]);
                    mx = std::max(mx, prev.maxs[size_t(c)][j]);
                }
                next.mins[size_t(c)][k] = mn;
                next.maxs[size_t(c)][k] = mx;
            }
        m_levels.push_back(std::move(next));
    }
}

void PeakCache::range(const AudioBuffer &b, int c, int64_t f0, int64_t f1, float &mn, float &mx) const
{
    const int64_t n = b.frames();
    f0 = std::clamp<int64_t>(f0, 0, n);
    f1 = std::clamp<int64_t>(f1, 0, n);
    if (f1 <= f0) {
        mn = mx = (f0 < n) ? b.channel(c)[f0] : 0.0f;
        return;
    }
    const int64_t span = f1 - f0;
    // Pick the coarsest level whose blocks are still several times smaller than the span.
    const Level *lvl = nullptr;
    for (const Level &l : m_levels)
        if (l.block * 4 <= span)
            lvl = &l;
    if (!lvl) {
        const float *x = b.channel(c);
        mn = mx = x[f0];
        for (int64_t i = f0 + 1; i < f1; ++i) {
            mn = std::min(mn, x[i]);
            mx = std::max(mx, x[i]);
        }
        return;
    }
    const int64_t k0 = f0 / lvl->block;
    const int64_t k1 = std::max(k0 + 1, (f1 + lvl->block - 1) / lvl->block);
    const auto &mins = lvl->mins[size_t(c)];
    const auto &maxs = lvl->maxs[size_t(c)];
    const int64_t last = int64_t(mins.size());
    mn = mins[size_t(std::min(k0, last - 1))];
    mx = maxs[size_t(std::min(k0, last - 1))];
    for (int64_t k = k0 + 1; k < std::min(k1, last); ++k) {
        mn = std::min(mn, mins[size_t(k)]);
        mx = std::max(mx, maxs[size_t(k)]);
    }
}
