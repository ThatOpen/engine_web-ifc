/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#include <cmath>
#include <vector>
#include "../web-ifc/geometry/operations/bim-geometry/utils.h"
#include "TinyCppTest.hpp"

TEST(ParabolicVerticalCurveWithinSagitta)
{
    // 400 m crest curve from +4 % to -4 % (K = 5000), as in a road profile
    const double L = 400, z0 = 112, g0 = 0.04, g1 = -0.04;
    auto exact = [&](double u) { return z0 + g0 * u + (g1 - g0) * u * u / (2 * L); };
    auto maxError = [&](const std::vector<glm::dvec2> &pts) {
        double worst = 0;
        for (size_t i = 0; i + 1 < pts.size(); i++)
            for (int k = 1; k < 20; k++)
            {
                const double t = k / 20.0;
                const glm::dvec2 p = pts[i] * (1 - t) + pts[i + 1] * t;
                worst = std::max(worst, std::abs(p.y - exact(p.x)));
            }
        return worst;
    };

    // Without a tolerance the fixed number of chords is kept
    const auto fixed = bimGeometry::SolveParabola(12, glm::dvec2(0), L, z0, g0, g1);
    ASSERT(fixed.size() == 13);
    ASSERT(maxError(fixed) > 0.02);

    const auto fine = bimGeometry::SolveParabola(12, glm::dvec2(0), L, z0, g0, g1, 0.001);
    ASSERT(fine.size() > 13);
    ASSERT(maxError(fine) <= 0.001);
    ASSERT(std::abs(fine.back().x - L) < 1e-9 && std::abs(fine.back().y - exact(L)) < 1e-9);

    // A gentle curve keeps at least the requested number of chords
    const auto gentle = bimGeometry::SolveParabola(12, glm::dvec2(0), 100, 0, 0.001, 0.0011, 0.001);
    ASSERT(gentle.size() == 13);
}
