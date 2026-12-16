#pragma once

#include <algorithm>
#include <limits>

#include "geometry.h"
#include "shared-position.h"
#include "clip-mesh.h"

namespace fuzzybools
{
	inline void SetEpsilons(double TOLERANCE_PLANE_INTERSECTION, double TOLERANCE_PLANE_DEVIATION, double TOLERANCE_BACK_DEVIATION_DISTANCE, double TOLERANCE_INSIDE_OUTSIDE_PERIMETER, double TOLERANCE_BOUNDING_BOX, double BOOLSTATUS)
	{
		_TOLERANCE_PLANE_INTERSECTION = TOLERANCE_PLANE_INTERSECTION;
		_TOLERANCE_PLANE_DEVIATION = TOLERANCE_PLANE_DEVIATION;
		_TOLERANCE_BACK_DEVIATION_DISTANCE = TOLERANCE_BACK_DEVIATION_DISTANCE;
		_TOLERANCE_INSIDE_OUTSIDE_PERIMETER = TOLERANCE_INSIDE_OUTSIDE_PERIMETER;
		_TOLERANCE_BOUNDING_BOX = TOLERANCE_BOUNDING_BOX;
		_BOOLSTATUS = BOOLSTATUS;
	}

	// The plane intersection tolerance is a distance in model units. A setting that is large compared with the
	// operands makes almost every plane-plane intersection line cross almost every segment, which multiplies the
	// shared points and the time without improving the result. For one boolean it is therefore limited to
	// PLANE_INTERSECTION_MAX_RELATIVE of the smallest non-zero bounding-box dimension of its operands, but never
	// below the library default (or the setting, if that is smaller), so default and finer settings are unchanged.
	constexpr double PLANE_INTERSECTION_MAX_RELATIVE = 1.0E-03;
	constexpr double PLANE_INTERSECTION_LIBRARY_DEFAULT = 1.0E-04;

	struct ScopedPlaneIntersectionTolerance
	{
		double saved;
		ScopedPlaneIntersectionTolerance(const Geometry &A, const Geometry &B) : saved(_TOLERANCE_PLANE_INTERSECTION)
		{
			double smallest = std::numeric_limits<double>::max();
			for (const Geometry *g : {&A, &B})
			{
				if (g->numPoints == 0) continue;
				const AABB box = g->GetAABB();
				for (int k = 0; k < 3; k++)
				{
					const double size = box.max[k] - box.min[k];
					if (size > 0) smallest = std::min(smallest, size);
				}
			}
			if (smallest == std::numeric_limits<double>::max()) return;
			const double floor = std::min(saved, PLANE_INTERSECTION_LIBRARY_DEFAULT);
			_TOLERANCE_PLANE_INTERSECTION = std::max(floor, std::min(saved, PLANE_INTERSECTION_MAX_RELATIVE * smallest));
		}
		~ScopedPlaneIntersectionTolerance() { _TOLERANCE_PLANE_INTERSECTION = saved; }
	};

	inline Geometry Subtract(const Geometry &A, const Geometry &B)
	{
		ScopedPlaneIntersectionTolerance tolerance(A, B);
		fuzzybools::SharedPosition sp;
		sp.Construct(A, B, false);

		auto bvh1 = fuzzybools::MakeBVH(A);
		auto bvh2 = fuzzybools::MakeBVH(B);

		auto geom = Normalize(A, B, sp, false);

#ifdef CSG_DEBUG_OUTPUT
//	DumpGeometry(geom, L"Post-normalize.obj");
#endif

		return fuzzybools::clipSubtract(geom, bvh1, bvh2);
	}

	inline Geometry Union(const Geometry &A, const Geometry &B)
	{
		ScopedPlaneIntersectionTolerance tolerance(A, B);
		fuzzybools::SharedPosition sp;
		sp.Construct(A, B, true);

		auto bvh1 = fuzzybools::MakeBVH(A);
		auto bvh2 = fuzzybools::MakeBVH(B);

		auto geom = Normalize(A, B, sp, true);

		return fuzzybools::clipJoin(geom, bvh1, bvh2);
	}
}