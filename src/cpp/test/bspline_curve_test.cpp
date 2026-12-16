/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#include <cmath>
#include <vector>
#include "../web-ifc/geometry/operations/geometryutils.h"
#include "../web-ifc/geometry/operations/curve-utils.h"
#include "TinyCppTest.hpp"

TEST(BSplineCurveEndOfDomainRoundsInside)
{
    using namespace webifc::geometry;
    // With the domain [0.3, 0.9], t = 1 maps to 1 * (0.9 - 0.3) + 0.3 = 0.9000000000000001, just past its end.
    // The curve must still end at its last control point, not at the origin.
    const std::vector<double> knots = {0.3, 0.3, 0.9, 0.9};
    const std::vector<double> weights = {1, 1};
    const std::vector<glm::dvec3> points3D = {{1, 2, 3}, {4, 5, 6}};
    const glm::dvec3 end3D = InterpolateRationalBSplineCurveWithKnots(1.0, 1, points3D, knots, weights);
    ASSERT(glm::distance(end3D, points3D[1]) < 1e-12);
    const glm::dvec3 start3D = InterpolateRationalBSplineCurveWithKnots(0.0, 1, points3D, knots, weights);
    ASSERT(glm::distance(start3D, points3D[0]) < 1e-12);

    const std::vector<glm::dvec2> points2D = {{1, 2}, {4, 5}};
    const glm::dvec2 end2D = InterpolateRationalBSplineCurveWithKnots(1.0, 1, points2D, knots, weights);
    ASSERT(glm::distance(end2D, points2D[1]) < 1e-12);
}
