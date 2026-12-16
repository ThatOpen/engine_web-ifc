/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.  */

#pragma once

#if defined(DEBUG_DUMP_SVG) || defined(DUMP_CSG_MESHES)
#include "boolean-utils/svg.h"
#endif

#include "boolean-utils/eps.h"

#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <spdlog/spdlog.h>
#include <glm/gtc/matrix_transform.hpp>
#include "../representation/geometry.h"
#include "../representation/IfcGeometry.h"
#include <mapbox/earcut.hpp>
#include "bim-geometry/utils.h"

namespace mapbox::util {
	template <>
	struct nth<0, glm::dvec2> {
		inline static auto get(const glm::dvec2& t) { return t.x; };
	};

	template <>
	struct nth<1, glm::dvec2> {
		inline static auto get(const glm::dvec2& t) { return t.y; };
	};
}

namespace webifc::geometry
{

	inline void SetEpsilons(double TOLERANCE_SCALAR_EQUALITY, double PLANE_REFIT_ITERATIONS, double BOOLEAN_UNION_THRESHOLD)
	{
		bimGeometry::SetEpsilons(TOLERANCE_SCALAR_EQUALITY, PLANE_REFIT_ITERATIONS, BOOLEAN_UNION_THRESHOLD);
	}

	inline double angleConversion(double angle, std::string angleUnits)
	{
		if (angleUnits == "RADIAN")
		{
			return angle;
		}
		else
		{
			angle = (angle / 360) * 2 * CONST_PI;
		}
		return angle;
	}

	inline IfcGeometry ToIfcGeometry(bimGeometry::Geometry geom)
	{
		IfcGeometry ifcGeom;
		ifcGeom.fvertexData = geom.fvertexData;
		ifcGeom.vertexData = geom.vertexData;
		ifcGeom.indexData = geom.indexData;
		ifcGeom.numPoints = geom.numPoints;
		ifcGeom.numFaces = geom.numFaces;
		if (ifcGeom.planeData.size() != ifcGeom.numFaces)
		{
			for (size_t i = 0; i < ifcGeom.numFaces; i++)
			{
				if (i >= ifcGeom.planeData.size())
				{
					ifcGeom.planeData.push_back(UINT32_MAX);
				}
			}
		}
		return ifcGeom;
	}

	inline IfcGeometry Sweep(const double scaling, const bool closed, const IfcProfile &profile, const IfcCurve &directrix, const glm::dvec3 &initialDirectrixNormal = glm::dvec3(0), const bool rotate90 = false, const bool optimize = true)
	{
		std::vector<std::vector<glm::dvec3>> rings;
		rings.push_back(profile.curve.points);
		for (auto &hole : profile.holes)
		{
			rings.push_back(hole.points);
		}
		IfcGeometry geom = ToIfcGeometry(bimGeometry::SweepFunction(scaling, closed, rings, directrix.points, initialDirectrixNormal, rotate90, optimize));
		return geom;
	}

	inline IfcGeometry SweepCircular(const double scaling, const bool closed, const IfcProfile &profile, const double radius, const IfcCurve &directrix, const glm::dvec3 &initialDirectrixNormal = glm::dvec3(0), const bool rotate90 = false, const double innerRadius = 0)
	{
		spdlog::debug("[SweepCircular({})]");

		std::vector<glm::dvec3> profile_vector;
		std::vector<glm::dvec3> directrix_vector;
		// Remove repeated points
		for (size_t i = 0; i < directrix.points.size(); i++)
		{
			if (i < directrix.points.size() - 1)
			{
				if (glm::distance(directrix.points[i], directrix.points[i + 1]) > EPS_BIG2 / scaling)
				{
					directrix_vector.push_back(directrix.points[i]);
				}
			}
			else
			{
				directrix_vector.push_back(directrix.points[i]);
			}
		}

		auto &ppts = profile.curve.points;
		for (auto &pt2D : ppts)
		{
			profile_vector.push_back(pt2D);
		}

		return ToIfcGeometry(bimGeometry::SweepCircular(scaling, closed, profile_vector, radius, directrix_vector, initialDirectrixNormal, rotate90, innerRadius));
	}

	inline bool computeSafeNormal(const glm::dvec3 v1, const glm::dvec3 v2, const glm::dvec3 v3, glm::dvec3 &normal, double eps = 0)
	{
		return bimGeometry::computeSafeNormal(v1, v2, v3, normal, eps);
	}

	inline bool GetBasisFromCoplanarPoints(std::vector<glm::dvec3> &points, glm::dvec3 &v1, glm::dvec3 &v2, glm::dvec3 &v3)
	{
		v1 = points[0];

		for (auto &p : points)
		{
			if (v1 != p)
			{
				v2 = p;
				break;
			}
		}

		glm::dvec3 normal;
		// multiple tries to find the best match
		for (double i = 0; i < 4; i++)
		{
			double EPS = EPS_SMALL;
			if (i == 0)
			{
				EPS = 100;
			}
			if (i == 1)
			{
				EPS = 1;
			}
			if (i == 2)
			{
				EPS = 0.01;
			}
			if (i == 3)
			{
				EPS = 1e-03;
			}
			for (auto &p : points)
			{
				if (computeSafeNormal(v1, v2, p, normal, EPS))
				{
					v3 = p;
					return true;
				}
			}
		}

		double d1 = 0;

		for (auto &p : points)
		{
			double d2 = glm::distance(v1, p);
			if (d1 < d2)
			{
				d1 = d2;
				v2 = p;
			}
		}

		d1 = 0;
		for (auto &p : points)
		{
			double d2 = glm::distance(v1, p);
			double d3 = glm::distance(v2, p);
			if (d1 < d2 + d3)
			{
				d1 = d2 + d3;
				v3 = p;
			}
		}

		// multiple tries to find the best match
		return computeSafeNormal(v1, v2, v3, normal, 1e-08);
	}

	// Out-of-plane spread (relative to the face extent) above plain floating point noise.
	constexpr double FACE_NOISE_MIN_RELATIVE = 1.0E-10;
	// Largest spread still treated as noise: the boolean kernel's plane tolerance. A face warped
	// beyond it cannot become a single boolean plane, so it keeps its triangle normals.
	constexpr double FACE_NOISE_MAX = 1.0E-04;

	// Ear clipping can skip a boundary vertex that touches the interior of another
	// edge, filling the gap between two lobes of the same ring. Check the signed
	// contour area first, then split such contacts into simple rings. Reuse the
	// original vertex indices so adjacent 3D faces retain their shared boundary.
	inline std::vector<uint32_t> TriangulateBounds2D(const std::vector<std::vector<glm::dvec2>>& polygon, double sourceMagnitude = 0)
	{
		auto original = mapbox::earcut<uint32_t>(polygon);
		if (polygon.size() != 1 || polygon[0].size() < 4) return original;
		const auto& points = polygon[0];
		const auto cross = [](const glm::dvec2& a, const glm::dvec2& b) { return a.x*b.y-a.y*b.x; };
		double contourArea = 0, extent = 0;
		for (size_t i = 0; i < points.size(); ++i)
		{
			contourArea += cross(points[i]-points[0], points[(i+1)%points.size()]-points[0]);
			extent = std::max(extent, glm::length(points[i]-points[0]));
		}
		contourArea = std::abs(contourArea);
		const double distanceTolerance = 128*std::numeric_limits<double>::epsilon()*std::max({1.0, extent, sourceMagnitude});
		const double areaTolerance = 2*distanceTolerance*extent*points.size();
		const auto area = [&](const std::vector<uint32_t>& indices)
		{
			double sum = 0;
			for (size_t i = 0; i < indices.size(); i += 3)
				sum += std::abs(cross(points[indices[i+1]]-points[indices[i]], points[indices[i+2]]-points[indices[i]]));
			return sum;
		};
		if (std::abs(area(original)-contourArea) <= areaTolerance) return original;

		std::vector<std::vector<uint32_t>> pending(1);
		for (uint32_t i = 0; i < points.size(); ++i) pending[0].push_back(i);
		std::vector<uint32_t> repaired;
		while (!pending.empty())
		{
			auto ring = std::move(pending.back());
			pending.pop_back();
			bool split = false;
			for (size_t i = 0; i < ring.size() && !split; ++i)
			for (size_t j = 0; j < ring.size() && !split; ++j)
			{
				const size_t next = (j+1)%ring.size();
				if (i == j || i == next) continue;
				const auto edge = points[ring[next]]-points[ring[j]];
				const auto relative = points[ring[i]]-points[ring[j]];
				const double length = glm::length(edge);
				if (length <= distanceTolerance) continue;
				const double along = glm::dot(relative, edge)/length;
				if (along <= distanceTolerance || along >= length-distanceTolerance ||
					std::abs(cross(edge,relative))/length > distanceTolerance) continue;
				std::vector<uint32_t> a{ring[i]}, b{ring[i]};
				for (size_t k = (i+1)%ring.size(); k != next; k = (k+1)%ring.size()) a.push_back(ring[k]);
				for (size_t k = next; k != i; k = (k+1)%ring.size()) b.push_back(ring[k]);
				if (a.size() < 3 || b.size() < 3) continue;
				pending.push_back(std::move(a)); pending.push_back(std::move(b));
				split = true;
			}
			if (split) continue;
			std::vector<std::vector<glm::dvec2>> part(1);
			for (auto id : ring) part[0].push_back(points[id]);
			for (auto id : mapbox::earcut<uint32_t>(part)) repaired.push_back(ring[id]);
		}
		return std::abs(area(repaired)-contourArea) <= areaTolerance ? repaired : original;
	}

	// Distance (relative to the outer bound's extent) within which an inner-bound vertex counts as lying on
	// the outer boundary. It covers the rounding of exported coordinates, well below any modelling tolerance.
	constexpr double TOUCHING_BOUND_RELATIVE = 1.0E-08;

	// Joins every inner bound that touches the outer bound (polygon[0]) at a vertex into the outer bound.
	// Such a loop is not a hole but part of the outline: the face is the outline with a keyhole of zero width
	// at the touching vertex. Left as a hole, a touching vertex rounded to just outside the outline fails the
	// containment test and drops the face, and the triangulation can lose the hole even when the test passes.
	// `bounds` and `polygon` (their 2D projection) are kept in step.
	inline void MergeTouchingInnerBounds(std::vector<IfcBound3D>& bounds, std::vector<std::vector<glm::dvec2>>& polygon,
		const std::function<bool(const std::vector<glm::dvec2>&, const glm::dvec2&)>& pointInPolygon)
	{
		if (polygon.size() < 2 || polygon[0].size() < 3)
		{
			return;
		}

		auto signedArea = [](const std::vector<glm::dvec2>& poly) {
			double area = 0;
			for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
			{
				area += (poly[j].x - poly[i].x) * (poly[j].y + poly[i].y);
			}
			return area / 2;
		};
		auto distanceToSegment = [](const glm::dvec2& p, const glm::dvec2& a, const glm::dvec2& b) {
			const glm::dvec2 ab = b - a;
			const double length2 = glm::dot(ab, ab);
			const double t = length2 > 0 ? glm::clamp(glm::dot(p - a, ab) / length2, 0.0, 1.0) : 0.0;
			return glm::length(p - (a + ab * t));
		};

		glm::dvec2 boxMin(std::numeric_limits<double>::max());
		glm::dvec2 boxMax(std::numeric_limits<double>::lowest());
		for (const auto& pt : polygon[0])
		{
			boxMin = glm::min(boxMin, pt);
			boxMax = glm::max(boxMax, pt);
		}
		const double tolerance = TOUCHING_BOUND_RELATIVE * glm::distance(boxMin, boxMax);

		for (size_t k = 1; k < polygon.size();)
		{
			const auto& outer = polygon[0];
			const auto& inner = polygon[k];
			const size_t n = outer.size();

			// First inner vertex on the outer boundary, and the outer edge it lies on
			size_t touchInner = inner.size();
			size_t touchEdge = n;
			bool contained = inner.size() >= 3;
			for (size_t v = 0; v < inner.size() && contained; v++)
			{
				size_t edge = n;
				for (size_t e = 0; e < n; e++)
				{
					if (distanceToSegment(inner[v], outer[e], outer[(e + 1) % n]) <= tolerance)
					{
						edge = e;
						break;
					}
				}
				if (edge != n)
				{
					if (touchInner == inner.size())
					{
						touchInner = v;
						touchEdge = edge;
					}
				}
				else if (!pointInPolygon(outer, inner[v]))
				{
					// Only a loop that otherwise lies inside the outer bound is a touching hole
					contained = false;
				}
			}
			if (!contained || touchInner == inner.size())
			{
				k++;
				continue;
			}

			// The hole is walked against the outline's direction, from the touching vertex back to it
			const bool reverse = (signedArea(outer) > 0) == (signedArea(inner) > 0);
			const size_t m = inner.size();
			std::vector<glm::dvec2> merged2D;
			std::vector<glm::dvec3> merged3D;
			merged2D.reserve(n + m + 1);
			merged3D.reserve(n + m + 1);
			const auto& outer3D = bounds[0].curve.points;
			const auto& inner3D = bounds[k].curve.points;
			for (size_t i = 0; i <= touchEdge; i++)
			{
				merged2D.push_back(outer[i]);
				merged3D.push_back(outer3D[i]);
			}
			for (size_t s = 0; s <= m; s++)
			{
				const size_t v = reverse ? (touchInner + m - (s % m)) % m : (touchInner + s) % m;
				merged2D.push_back(inner[v]);
				merged3D.push_back(inner3D[v]);
			}
			for (size_t i = touchEdge + 1; i < n; i++)
			{
				merged2D.push_back(outer[i]);
				merged3D.push_back(outer3D[i]);
			}

			polygon[0] = std::move(merged2D);
			bounds[0].curve.points = std::move(merged3D);
			polygon.erase(polygon.begin() + k);
			bounds.erase(bounds.begin() + k);
		}
	}

	inline void TriangulateBounds(IfcGeometry& geometry, std::vector<IfcBound3D>& bounds, uint32_t expressID)
	{
		spdlog::debug("[TriangulateBounds({})]");
		if (bounds.size() == 1 && bounds[0].curve.points.size() == 3)
		{
			auto c = bounds[0].curve;
			// size_t offset = geometry.numPoints;
			geometry.AddFace(c.points[0], c.points[1], c.points[2]);
		}
		else if (bounds.size() > 0 && bounds[0].curve.points.size() >= 3)
		{
			// bound greater than 4 vertices or with holes, triangulate
			uint32_t offset = geometry.numPoints;
			// if more than one bound
			if (bounds.size() > 1)
			{
				// locate the outer bound index
				int outerIndex = -1;
				for (size_t i = 0; i < bounds.size(); i++)
				{
					if (bounds[i].type == IfcBoundType::OUTERBOUND)
					{
						outerIndex = i;
						break;
					}
				}
				if (outerIndex == -1)
				{
					spdlog::error("[TriangulateBounds()] Expected outer bound! {}", expressID);
				}
				else
				{
					// swap the outer bound to the first position
					std::swap(bounds[0], bounds[outerIndex]);
				}
			}
			// if the first bound is not an outer bound now, this is unexpected
			if (bounds[0].type != IfcBoundType::OUTERBOUND)
			{
				spdlog::error("[TriangulateBounds() Expected outer bound first! {}", expressID);
			}
			glm::dvec3 v1, v2, v3;
			if (!GetBasisFromCoplanarPoints(bounds[0].curve.points, v1, v2, v3))
			{
				// these points are on a line
				spdlog::error("[TriangulateBounds()] No basis found for brep! {}", expressID);
				return;
			}
			glm::dvec3 v12(glm::normalize(v3 - v2));
			glm::dvec3 v13(glm::normalize(v1 - v2));
			glm::dvec3 n = glm::normalize(glm::cross(v12, v13));
			v12 = glm::cross(v13, n);
			// check winding of outer bound
			IfcCurve test;
			test.points.reserve(bounds[0].curve.points.size());
			for (size_t i = 0; i < bounds[0].curve.points.size(); i++)
			{
				glm::dvec3 pt = bounds[0].curve.points[i];
				glm::dvec3 pt2 = pt - v1;
				glm::dvec2 proj(
					glm::dot(pt2, v12),
					glm::dot(pt2, v13));
				test.Add(proj);
			}
			// if the outer bound is clockwise under the current projection (v12,v13,n), we invert the projection
			if (!test.IsCCW())
			{
				n *= -1;
				std::swap(v12, v13);
			}
			std::vector<std::vector<glm::dvec2>> polygon(bounds.size());
			for (size_t i = 0; i < bounds.size(); i++)
			{
				const auto& curvePoints = bounds[i].curve.points;
				auto& points = polygon[i];
				points.reserve(curvePoints.size());
				for (const glm::dvec3& pt : curvePoints)
				{
					// Do not add to geometry yet
					const glm::dvec3 pt2 = pt - v1;
					const glm::dvec2 proj(glm::dot(pt2, v12), glm::dot(pt2, v13));
					points.push_back(proj);
				}
			}

			// Function to check if a point is inside a polygon (ray casting algorithm)
			auto PointInPolygon = [](const std::vector<glm::dvec2>& poly, const glm::dvec2& p) -> bool {
				bool inside = false;
				size_t n = poly.size();
				for (size_t i = 0, j = n - 1; i < n; j = i++) {
					// Projection can put a touching inner-bound vertex a few ulps to either
					// side of the outer edge. Boundary points belong to the containing loop;
					// rejecting them drops the entire face and leaves the BRep cutter open.
					const glm::dvec2 edge = poly[j] - poly[i];
					const glm::dvec2 delta = p - poly[i];
					const double length = glm::length(edge);
					const double tolerance = 32 * std::numeric_limits<double>::epsilon() *
						std::max({1.0, std::abs(poly[i].x), std::abs(poly[i].y),
							std::abs(poly[j].x), std::abs(poly[j].y), std::abs(p.x), std::abs(p.y)});
					const double along = glm::dot(delta, edge);
					if ((length == 0 && glm::length(delta) <= tolerance) ||
						(length > 0 && along >= -tolerance * length &&
							along <= length * length + tolerance * length &&
							std::abs(edge.x * delta.y - edge.y * delta.x) <= tolerance * length)) {
						return true;
					}
					if ((poly[i].y > p.y) != (poly[j].y > p.y) &&
						(p.x < poly[i].x + (poly[j].x - poly[i].x) * (p.y - poly[i].y) / (poly[j].y - poly[i].y))) {
						inside = !inside;
					}
				}
				return inside;
				};

			MergeTouchingInnerBounds(bounds, polygon, PointInPolygon);

			// Check if the supposed outer (polygon[0]) contains all others
			bool isValidOuter = true;
			for (size_t i = 1; i < polygon.size(); i++) {
				if (!polygon[i].empty()) {
					glm::dvec2 pt = polygon[i][0];
					if (!PointInPolygon(polygon[0], pt)) {
						isValidOuter = false;
						break;
					}
				}
			}

			if (!isValidOuter) {
				spdlog::warn("[TriangulateBounds()] Labeled outer bound does not contain all inners! {}", expressID);
				// Find the true outer bound that contains all others
				int trueOuterIndex = -1;
				for (size_t j = 0; j < polygon.size(); j++) {
					bool containsAll = true;
					for (size_t k = 0; k < polygon.size(); k++) {
						if (k == j) continue;
						if (!polygon[k].empty() && !PointInPolygon(polygon[j], polygon[k][0])) {
							containsAll = false;
							break;
						}
					}
					if (containsAll) {
						trueOuterIndex = static_cast<int>(j);
						break;
					}
				}
				if (trueOuterIndex == -1) {
					spdlog::error("[TriangulateBounds()] No bound found that contains all others! {}", expressID);
					return;
				}
				else if (trueOuterIndex != 0) {
					// Swap to make it the outer
					std::swap(bounds[0], bounds[trueOuterIndex]);
					std::swap(polygon[0], polygon[trueOuterIndex]);
					// Re-compute basis from the true outer
					if (!GetBasisFromCoplanarPoints(bounds[0].curve.points, v1, v2, v3)) {
						spdlog::error("[TriangulateBounds()] No basis found for true outer bound! {}", expressID);
						return;
					}
					v12 = glm::normalize(v3 - v2);
					v13 = glm::normalize(v1 - v2);
					n = glm::normalize(glm::cross(v12, v13));
					v12 = glm::cross(v13, n);
					// Re-check winding for the true outer
					IfcCurve test;
					test.points.reserve(bounds[0].curve.points.size());
					for (size_t i = 0; i < bounds[0].curve.points.size(); i++) {
						glm::dvec3 pt = bounds[0].curve.points[i];
						glm::dvec3 pt2 = pt - v1;
						glm::dvec2 proj(glm::dot(pt2, v12), glm::dot(pt2, v13));
						test.Add(proj);
					}
					if (!test.IsCCW()) {
						n *= -1;
						std::swap(v12, v13);
					}
					// Re-project all polygons with the updated basis/projection
					for (size_t i = 0; i < bounds.size(); i++) {
						const auto& curvePoints = bounds[i].curve.points;
						auto& points = polygon[i];
						points.clear();
						points.reserve(curvePoints.size());
						for (const glm::dvec3& pt : curvePoints) {
							const glm::dvec3 pt2 = pt - v1;
							const glm::dvec2 proj(glm::dot(pt2, v12), glm::dot(pt2, v13));
							points.push_back(proj);
						}
					}
				}
			}

			// Give every vertex of the face the face's best-fit (Newell) normal. The three-point basis
			// normal above is sensitive to rounding noise in the coordinates; buildPlanes reuses this
			// shared normal so all triangles of one face land on a single boolean plane.
			glm::dvec3 faceNormal(0);
			const auto& outerPoints = bounds[0].curve.points;
			for (size_t i = 0; i < outerPoints.size(); i++)
			{
				const glm::dvec3& a = outerPoints[i];
				const glm::dvec3& b = outerPoints[(i + 1) % outerPoints.size()];
				faceNormal += glm::dvec3((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y));
			}
			if (glm::length(faceNormal) > 0)
			{
				faceNormal = glm::normalize(faceNormal);
				if (glm::dot(faceNormal, n) < 0) faceNormal = -faceNormal;

				// Only faces with measurable out-of-plane noise need the shared normal; exactly
				// planar faces keep the basis normal so their boolean results stay unchanged.
				glm::dvec3 boxMin(std::numeric_limits<double>::max());
				glm::dvec3 boxMax(std::numeric_limits<double>::lowest());
				double minOffset = std::numeric_limits<double>::max();
				double maxOffset = std::numeric_limits<double>::lowest();
				for (const auto& bound : bounds)
				{
					for (const glm::dvec3& pt : bound.curve.points)
					{
						boxMin = glm::min(boxMin, pt);
						boxMax = glm::max(boxMax, pt);
						const double offset = glm::dot(pt, faceNormal);
						minOffset = std::min(minOffset, offset);
						maxOffset = std::max(maxOffset, offset);
					}
				}
				const double extent = glm::distance(boxMin, boxMax);
				const double spread = maxOffset - minOffset;
				if (glm::dot(faceNormal, n) > 0.99 && spread > FACE_NOISE_MIN_RELATIVE * extent && spread <= FACE_NOISE_MAX)
				{
					n = faceNormal;
				}
			}

			// Now add points to geometry
			for (size_t i = 0; i < bounds.size(); i++)
			{
				const auto& curvePoints = bounds[i].curve.points;
				for (const glm::dvec3& pt : curvePoints)
				{
					geometry.AddPoint(pt, n);
				}
			}

#ifdef CSG_DEBUG_OUTPUT
			// std::vector<std::vector<glm::dvec2>> polygonEdgesPrinted;
			// std::vector<std::vector<glm::dvec2>> edgesPrinted;

			// for (size_t i = 0; i < polygon[0].size() - 1; i++)
			// {
			// 	auto& a = polygon[0][i];       // Access the current point
			// 	auto& b = polygon[0][i + 1];   // Access the next point
			// 	polygonEdgesPrinted.push_back({glm::dvec2(a[0], a[1]), glm::dvec2(b[0], b[1])});
			// }
			// auto& a = polygon[0][polygon[0].size() - 1];       // Access the current point
			// auto& b = polygon[0][0];   // Access the next point
			// polygonEdgesPrinted.push_back({glm::dvec2(a[0], a[1]), glm::dvec2(b[0], b[1])});

			// fuzzybools::DumpSVGLines(polygonEdgesPrinted, L"Polygon.html");

			// // Volcar dades a fitxer
			// {
			// 	std::ofstream logFile("C:/Users/" + std::string(getenv("USERNAME")) + "/Desktop/log/log.txt");
			// 	logFile << "=== POLYGON EDGES PRINTED ===" << std::endl;
			// 	logFile << "Total edges: " << polygonEdgesPrinted.size() << std::endl << std::endl;
				
			// 	for (size_t i = 0; i < polygonEdgesPrinted.size(); i++) {
			// 		logFile << "Edge [" << i << "]:" << std::endl;
			// 		for (size_t j = 0; j < polygonEdgesPrinted[i].size(); j++) {
			// 			logFile << "  Point [" << j << "]: x=" << polygonEdgesPrinted[i][j].x 
			// 			        << ", y=" << polygonEdgesPrinted[i][j].y << std::endl;
			// 		}
			// 	}
			// 	logFile.close();
			// }
#endif
			std::vector<uint32_t> indices = TriangulateBounds2D(polygon, glm::length(v1));
			for (size_t i = 0; i < indices.size(); i += 3)
			{
#ifdef CSG_DEBUG_OUTPUT
				// auto a = geometry.GetPoint(offset + indices[i + 0]);
				// auto b = geometry.GetPoint(offset + indices[i + 1]);
				// auto c = geometry.GetPoint(offset + indices[i + 2]);
				// edgesPrinted.push_back({glm::dvec2(a.z + a.x / 2, a.y + a.x / 2), glm::dvec2(b.z + b.x / 2, b.y + b.x / 2)});
				// edgesPrinted.push_back({glm::dvec2(a.z + a.x / 2, a.y + a.x / 2), glm::dvec2(c.z + c.x / 2, c.y + c.x / 2)});
				// edgesPrinted.push_back({glm::dvec2(b.z + b.x / 2, b.y + b.x / 2), glm::dvec2(c.z + c.x / 2, c.y + c.x / 2)});
				// fuzzybools::DumpSVGLines(edgesPrinted, L"triangulateBounds_tri.html");
#endif
				geometry.AddFace(offset + indices[i + 0], offset + indices[i + 1], offset + indices[i + 2], -1);
			}
#ifdef CSG_DEBUG_OUTPUT
			// fuzzybools::DumpSVGLines(edgesPrinted, L"triangulateBounds_tri.html");
#endif
		}
		else
		{
			spdlog::error("[TriangulateBounds()] bad bound {}", expressID);
		}
	}

	using Point = std::array<double, 3>;

    inline IfcGeometry SectionedSurface(const IfcCrossSections& profiles, bool buildCaps)
    {
        std::vector<std::vector<std::vector<glm::dvec3>>> sections;
        for (size_t i = 0; i < profiles.curves.size(); ++i)
        {
            sections.push_back({profiles.curves[i].points});
            if (i < profiles.holes.size())
                for (const auto& hole : profiles.holes[i]) sections.back().push_back(hole.points);
        }
        return ToIfcGeometry(bimGeometry::SectionedSurfaceRings(std::move(sections), buildCaps, EPS_SMALL));
    }

	inline IfcGeometry Extrude(IfcProfile profile, glm::dvec3 dir, double distance, glm::dvec3 cuttingPlaneNormal = glm::dvec3(0), glm::dvec3 cuttingPlanePos = glm::dvec3(0))
	{
		spdlog::debug("[Extrude({})]");

		std::vector<bool> holesIndicesHash;

		// check if first point is equal to last point, otherwise the outer loop of the shape is not closed
		glm::dvec3 lastToFirstPoint = profile.curve.points.front() - profile.curve.points.back();
		if (glm::length(lastToFirstPoint) > 1e-8)
		{
			profile.curve.points.push_back(profile.curve.points.front());
		}

		std::vector<std::vector<glm::dvec3>> profile_vector;
		std::vector<glm::dvec3> profile_contour;
		for (size_t i = 0; i < profile.curve.points.size(); i++)
		{
			profile_contour.push_back(profile.curve.points[i]);
		}
		profile_vector.push_back(profile_contour);
		for (size_t i = 0; i < profile.holes.size(); i++)
		{
			std::vector<glm::dvec3> hole_contour;
			IfcCurve hole = profile.holes[i];
			int pointCount = hole.points.size();
			for (int j = 0; j < pointCount; j++)
			{
				hole_contour.push_back(hole.points[j]);
			}
			profile_vector.push_back(hole_contour);
		}

		return ToIfcGeometry(bimGeometry::Extrude(profile_vector, dir, distance, cuttingPlaneNormal, cuttingPlanePos));
	}

	inline IfcGeometry RevolveProfile(const IfcProfile& profile, glm::dvec3 axis, const glm::dvec3& origin, double angle, uint16_t circleSegments)
	{
		IfcGeometry geometry;
		if (profile.isComposite)
		{
			for (const auto& child : profile.profiles)
				geometry.AddGeometry(RevolveProfile(child, axis, origin, angle, circleSegments));
			return geometry;
		}
		if (glm::length(axis) == 0 || !std::isfinite(angle) || angle == 0 || profile.curve.points.size() < 3) return geometry;
        // Some exporters use signed plane-angle measures. Preserve their direction
        // instead of silently dropping the solid; standard positive angles are unchanged.
        if (angle < 0) { axis = -axis; angle = -angle; }
        if (angle > 2 * glm::pi<double>() + 1e-8) return geometry;
		axis = glm::normalize(axis);
		std::vector<std::vector<glm::dvec2>> rings;
		for (size_t r = 0; r <= profile.holes.size(); ++r)
		{
			auto points = r == 0 ? profile.curve.points : profile.holes[r - 1].points;
			if (points.size() > 1 && glm::length(points.front() - points.back()) < 1e-8) points.pop_back();
			if (points.size() < 3) return IfcGeometry();
			double area = 0;
			for (size_t i = 0; i < points.size(); ++i)
				area += points[i].x * points[(i + 1) % points.size()].y - points[(i + 1) % points.size()].x * points[i].y;
			if ((area > 0) != (r == 0)) std::reverse(points.begin(), points.end());
			rings.emplace_back();
			for (const auto& point : points) rings.back().emplace_back(point.x, point.y);
		}
		const double fullAngle = 2 * glm::pi<double>();
		const bool closed = std::abs(angle - fullAngle) < 1e-8;
		const size_t segments = std::max<size_t>(3, std::ceil(std::max<uint16_t>(circleSegments, 12) * angle / fullAngle));
		glm::dvec3 centre(0);
		for (const auto& point : rings[0]) centre += glm::dvec3(point, 0);
		centre /= static_cast<double>(rings[0].size());
		const bool reverse = glm::cross(axis, centre - origin).z < 0;
		auto pointAt = [&](const glm::dvec2& point, size_t step)
		{
			const double theta = closed && step == segments ? 0 : angle * step / segments;
			return origin + glm::dvec3(glm::rotate(glm::dmat4(1), theta, axis) * glm::dvec4(glm::dvec3(point, 0) - origin, 0));
		};
		auto face = [&](glm::dvec3 a, glm::dvec3 b, glm::dvec3 c)
		{
			if (reverse) std::swap(b, c);
			if (glm::length(glm::cross(b - a, c - a)) > 1e-14) geometry.AddFace(a, b, c);
		};
		for (const auto& ring : rings)
			for (size_t step = 0; step < segments; ++step)
				for (size_t i = 0; i < ring.size(); ++i)
				{
					const size_t j = (i + 1) % ring.size();
					const auto a = pointAt(ring[i], step), b = pointAt(ring[j], step);
					const auto c = pointAt(ring[j], step + 1), d = pointAt(ring[i], step + 1);
					face(a, b, c); face(a, c, d);
				}
		if (!closed)
		{
			const auto indices = mapbox::earcut<uint32_t>(rings);
			std::vector<glm::dvec2> points;
			for (const auto& ring : rings) points.insert(points.end(), ring.begin(), ring.end());
			for (size_t i = 0; i < indices.size(); i += 3)
			{
				auto a = points[indices[i]], b = points[indices[i + 1]], c = points[indices[i + 2]];
				if ((b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x) < 0) std::swap(b, c);
				face(pointAt(a, 0), pointAt(c, 0), pointAt(b, 0));
				face(pointAt(a, segments), pointAt(b, segments), pointAt(c, segments));
			}
		}
		return geometry;
	}

	// Connect corresponding sampled edges of the start and end profiles.
	// End profile placement is already applied by GetProfile; translate only by the spine.
	inline IfcGeometry ExtrudeTapered(const IfcProfile& start, const IfcProfile& end, glm::dvec3 dir, double depth)
	{
		IfcGeometry geom;
		if (start.isComposite || end.isComposite)
		{
			if (!start.isComposite || !end.isComposite || start.profiles.size() != end.profiles.size())
			{
				spdlog::error("[ExtrudeTapered()] Incompatible composite profiles");
				return geom;
			}
			for (size_t i = 0; i < start.profiles.size(); ++i)
				geom.AddGeometry(ExtrudeTapered(start.profiles[i], end.profiles[i], dir, depth));
			return geom;
		}
		if (start.holes.size() != end.holes.size() || glm::length(dir) == 0 || dir.z == 0)
		{
			spdlog::error("[ExtrudeTapered()] Incompatible boundaries or extrusion direction");
			return geom;
		}
		const glm::dvec3 offset = glm::normalize(dir) * depth;
		std::vector<std::vector<glm::dvec2>> lower, upper;
		for (size_t ring = 0; ring <= start.holes.size(); ++ring)
		{
			auto a = ring == 0 ? start.curve.points : start.holes[ring - 1].points;
			auto b = ring == 0 ? end.curve.points : end.holes[ring - 1].points;
			if (a.size() > 1 && glm::length(a.front() - a.back()) < 1e-8) a.pop_back();
			if (b.size() > 1 && glm::length(b.front() - b.back()) < 1e-8) b.pop_back();
			if (a.size() < 3 || a.size() != b.size())
			{
				spdlog::error("[ExtrudeTapered()] Profiles need matching sampled boundary vertices");
				return IfcGeometry();
			}
			// Reverse both boundaries together to preserve vertex correspondence.
			double area = 0;
			for (size_t i = 0; i < a.size(); ++i)
				area += a[i].x * a[(i + 1) % a.size()].y - a[(i + 1) % a.size()].x * a[i].y;
			if ((area > 0) != (ring == 0))
			{
				std::reverse(a.begin(), a.end());
				std::reverse(b.begin(), b.end());
			}
			lower.emplace_back(); upper.emplace_back();
			for (size_t i = 0; i < a.size(); ++i)
			{
				lower.back().emplace_back(a[i].x, a[i].y);
				upper.back().emplace_back(b[i].x, b[i].y);
			}
		}
		auto face = [&](glm::dvec3 a, glm::dvec3 b, glm::dvec3 c)
		{
			if (offset.z < 0) std::swap(b, c);
			geom.AddFace(a, b, c);
		};
		for (size_t ring = 0; ring < lower.size(); ++ring)
		{
			for (size_t i = 0; i < lower[ring].size(); ++i)
			{
				const size_t j = (i + 1) % lower[ring].size();
				const glm::dvec3 a(lower[ring][i], 0), b(lower[ring][j], 0);
				const glm::dvec3 c = glm::dvec3(upper[ring][j], 0) + offset;
				const glm::dvec3 d = glm::dvec3(upper[ring][i], 0) + offset;
				face(a, b, c); face(a, c, d);
			}
		}
		for (int cap = 0; cap < 2; ++cap)
		{
			const auto& rings = cap == 0 ? lower : upper;
			const auto indices = mapbox::earcut<uint32_t>(rings);
			std::vector<glm::dvec3> points;
			for (const auto& ring : rings)
				for (const auto& point : ring)
					points.push_back(glm::dvec3(point, 0) + (cap == 0 ? glm::dvec3(0) : offset));
			for (size_t i = 0; i < indices.size(); i += 3)
			{
				auto a = points[indices[i]], b = points[indices[i + 1]], c = points[indices[i + 2]];
				if ((glm::cross(b - a, c - a).z > 0) != (cap == 1)) std::swap(b, c);
				face(a, b, c);
			}
		}
		return geom;
	}

	inline IfcGeometry SweepFixedReference(double linearScalingFactor, bool closed, const IfcProfile& profile, const IfcCurve& directrix, const glm::dvec3& fixedReference)
	{
        if (profile.isComposite)
        {
            IfcGeometry geom;
            for (const auto& child : profile.profiles)
                geom.AddGeometry(SweepFixedReference(linearScalingFactor, closed, child, directrix, fixedReference));
            return geom;
        }
        const double tolerance = EPS_SMALL / linearScalingFactor;
        const double referenceLength = glm::length(fixedReference);
        if (referenceLength == 0 || !std::isfinite(referenceLength)) return IfcGeometry();
        const glm::dvec3 reference = fixedReference / referenceLength;
        std::vector<glm::dvec3> path;
        for (const auto& point : directrix.points)
            if (path.empty() || glm::distance(path.back(), point) > tolerance) path.push_back(point);
        if (path.size() < 2) return IfcGeometry();
        if (closed && glm::distance(path.front(), path.back()) < tolerance) path.pop_back();
        if (closed && path.size() < 3) return IfcGeometry();

        std::vector<std::vector<glm::dvec3>> rings{profile.curve.points};
        for (const auto& hole : profile.holes) rings.push_back(hole.points);
        for (size_t r = 0; r < rings.size(); ++r)
        {
            auto& ring = rings[r];
            if (ring.size() > 2 && glm::distance(ring.front(), ring.back()) < tolerance) ring.pop_back();
            if (ring.size() < 3) return IfcGeometry();
            double area = 0;
            for (size_t i = 0; i < ring.size(); ++i)
                area += ring[i].x * ring[(i + 1) % ring.size()].y - ring[(i + 1) % ring.size()].x * ring[i].y;
            if ((area > 0) != (r == 0)) std::reverse(ring.begin(), ring.end());
        }

        std::vector<std::vector<std::vector<glm::dvec3>>> sections;
        for (size_t i = 0; i < path.size(); ++i)
        {
            glm::dvec3 tangent;
            if (!closed && i == 0) tangent = path[1] - path[0];
            else if (!closed && i + 1 == path.size()) tangent = path[i] - path[i - 1];
            else tangent = glm::normalize(path[i] - path[(i + path.size() - 1) % path.size()]) +
                           glm::normalize(path[(i + 1) % path.size()] - path[i]);
            if (glm::length(tangent) < EPS_SMALL) return IfcGeometry();
            tangent = glm::normalize(tangent);
            // IFC defines local X as FixedReference projected onto the plane normal to the tangent.
            glm::dvec3 xAxis = reference - glm::dot(reference, tangent) * tangent;
            if (glm::length(xAxis) < EPS_SMALL)
            {
                spdlog::warn("[SweepFixedReference()] FixedReference is parallel to the directrix tangent");
                return IfcGeometry();
            }
            xAxis = glm::normalize(xAxis);
            const glm::dvec3 yAxis = glm::cross(tangent, xAxis);
            sections.emplace_back();
            for (const auto& ring : rings)
            {
                sections.back().emplace_back();
                for (const auto& point : ring)
                    sections.back().back().push_back(path[i] + point.x * xAxis + point.y * yAxis);
                // Mark rings closed for the shared wall builder; it removes the repeated vertex.
                sections.back().back().push_back(sections.back().back().front());
            }
        }
        if (closed) sections.push_back(sections.front());
        IfcGeometry geom = ToIfcGeometry(bimGeometry::SectionedSurfaceRings(sections, false, tolerance));
        if (!closed)
        {
            std::vector<std::vector<glm::dvec2>> polygon;
            std::vector<glm::dvec2> points;
            for (const auto& ring : rings)
            {
                polygon.emplace_back();
                for (const auto& point : ring)
                {
                    polygon.back().emplace_back(point.x, point.y);
                    points.emplace_back(point.x, point.y);
                }
            }
            const auto indices = mapbox::earcut<uint32_t>(polygon);
            for (size_t cap : {size_t(0), sections.size() - 1})
            {
                std::vector<glm::dvec3> vertices;
                for (const auto& ring : sections[cap]) vertices.insert(vertices.end(), ring.begin(), ring.end() - 1);
                for (size_t i = 0; i + 2 < indices.size(); i += 3)
                {
                    auto a = indices[i], b = indices[i + 1], c = indices[i + 2];
                    const auto u = points[b] - points[a], v = points[c] - points[a];
                    if ((u.x * v.y - u.y * v.x > 0) != (cap != 0)) std::swap(b, c);
                    geom.AddFace(vertices[a], vertices[b], vertices[c]);
                }
            }
        }
        return geom;
	}

	// TODO: Send to bimGeometry
	inline double VectorToAngle2D(double x, double y)
	{
		return bimGeometry::VectorToAngle(x, y);
	}

	inline bool MatrixFlipsTriangles(const glm::dmat4 &mat)
	{
		return glm::determinant(mat) < 0;
	}

	inline bool equals(glm::dvec3 A, glm::dvec3 B, double eps = 0)
	{
		return std::fabs(A.x - B.x) <= eps && std::fabs(A.y - B.y) <= eps && std::fabs(A.z - B.z) <= eps;
	}

	inline bool equals(double A, double B, double eps = 0)
	{
		return std::fabs(A - B) <= eps;
	}

	inline double areaOfTriangle(glm::dvec3 a, glm::dvec3 b, glm::dvec3 c)
	{
		return bimGeometry::areaOfTriangle(a, b, c);
	}

	inline double areaOfTriangle(glm::dvec2 a, glm::dvec2 b, glm::dvec2 c)
	{
		return bimGeometry::areaOfTriangle2D(a, b, c);
	}

	inline double RandomDouble(double lo, double hi)
	{
		return lo + static_cast<double>(rand()) / (static_cast<double>(RAND_MAX / (hi - lo)));
	}

	inline std::optional<glm::dvec3> GetOriginRec(IfcComposedMesh &mesh, std::unordered_map<uint32_t, IfcGeometry> &geometryMap, glm::dmat4 mat)
	{
		glm::dmat4 newMat = mat * mesh.transformation;

		auto geomIt = geometryMap.find(mesh.expressID);

		if (geomIt != geometryMap.end())
		{
			auto meshGeom = geomIt->second;

			if (meshGeom.numFaces)
			{
				for (uint32_t i = 0; i < meshGeom.numFaces; i++)
				{
					bimGeometry::Face f = meshGeom.GetFace(i);
					glm::dvec3 a = newMat * glm::dvec4(meshGeom.GetPoint(f.i0), 1);

					return a;
				}
			}
		}

		for (auto &c : mesh.children)
		{
			auto v = GetOriginRec(c, geometryMap, newMat);
			if (v.has_value())
			{
				return v;
			}
		}

		return std::nullopt;
	}

	inline glm::dvec3 GetOrigin(IfcComposedMesh &mesh, std::unordered_map<uint32_t, IfcGeometry> &geometryMap)
	{
		auto v = GetOriginRec(mesh, geometryMap, glm::dmat4(1));

		if (v.has_value())
		{
			return *v;
		}
		else
		{
			return glm::dvec3(0);
		}
	}
	/**
	 * Transforms an IfcGeometry by applying a transformation matrix to faces points.
	 *
	 * @param sourceGeom            The source IfcGeometry to transform
	 * @param matrix                The transformation matrix to apply
	 * @param transformationBreaksWinding  Whether the transformation breaks winding order
	 *
	 * @return A vector of transformed IfcGeometry objects
	 */
	// Adds a transformed triangle. A face normal shared by all three source vertices (see
	// TriangulateBounds) is carried over, since buildPlanes relies on it to group coplanar triangles.
	inline void AddTransformedFace(IfcGeometry &target, const IfcGeometry &source, const bimGeometry::Face &f, const glm::dvec3 &a, const glm::dvec3 &b, const glm::dvec3 &c, const glm::dmat3 &normalMatrix, bool transformationBreaksWinding)
	{
		const uint32_t facesBefore = target.numFaces;
		if (transformationBreaksWinding)
		{
			target.AddFace(b, a, c);
		}
		else
		{
			target.AddFace(a, b, c);
		}
		const glm::dvec3 sharedNormal = source.GetVertexNormal(f.i0);
		if (target.numFaces == facesBefore || sharedNormal != source.GetVertexNormal(f.i1) || sharedNormal != source.GetVertexNormal(f.i2))
		{
			return;
		}
		const glm::dvec3 normal = glm::normalize(normalMatrix * sharedNormal);
		for (uint32_t i = target.numPoints - 3; i < target.numPoints; i++)
		{
			target.vertexData[i * VERTEX_FORMAT_SIZE_FLOATS + 3] = normal.x;
			target.vertexData[i * VERTEX_FORMAT_SIZE_FLOATS + 4] = normal.y;
			target.vertexData[i * VERTEX_FORMAT_SIZE_FLOATS + 5] = normal.z;
		}
	}

	inline std::vector<IfcGeometry> transformIfcGeometry(const IfcGeometry &sourceGeom, glm::dmat4 matrix, bool transformationBreaksWinding)
	{
		const glm::dmat3 normalMatrix = glm::transpose(glm::inverse(glm::dmat3(matrix)));
		std::vector<IfcGeometry> geomsTransformed;
		if (sourceGeom.part.size() > 0)
		{
			for (uint32_t i = 0; i < sourceGeom.part.size(); i++)
			{

				IfcGeometry newMeshGeom = sourceGeom.part[i];
				if (newMeshGeom.numFaces)
				{
					IfcGeometry newGeom;
					newGeom.halfSpace = newMeshGeom.halfSpace;
					if (newGeom.halfSpace)
					{
						newGeom.halfSpaceOrigin = matrix * glm::dvec4(newMeshGeom.halfSpaceOrigin, 1);
						newGeom.halfSpaceX = matrix * glm::dvec4(newMeshGeom.halfSpaceX, 1);
						newGeom.halfSpaceY = matrix * glm::dvec4(newMeshGeom.halfSpaceY, 1);
						newGeom.halfSpaceZ = matrix * glm::dvec4(newMeshGeom.halfSpaceZ, 1);
					}

					for (uint32_t i = 0; i < newMeshGeom.numFaces; i++)
					{
						bimGeometry::Face f = newMeshGeom.GetFace(i);
						glm::dvec3 a = matrix * glm::dvec4(newMeshGeom.GetPoint(f.i0), 1);
						glm::dvec3 b = matrix * glm::dvec4(newMeshGeom.GetPoint(f.i1), 1);
						glm::dvec3 c = matrix * glm::dvec4(newMeshGeom.GetPoint(f.i2), 1);

						AddTransformedFace(newGeom, newMeshGeom, f, a, b, c, normalMatrix, transformationBreaksWinding);
					}

					geomsTransformed.push_back(newGeom);
				}
			}
		}
		else
		{
			if (sourceGeom.numFaces)
			{
				IfcGeometry newGeom;
				newGeom.halfSpace = sourceGeom.halfSpace;
				if (newGeom.halfSpace)
				{
					newGeom.halfSpaceOrigin = matrix * glm::dvec4(sourceGeom.halfSpaceOrigin, 1);
					newGeom.halfSpaceX = matrix * glm::dvec4(sourceGeom.halfSpaceX, 1);
					newGeom.halfSpaceY = matrix * glm::dvec4(sourceGeom.halfSpaceY, 1);
					newGeom.halfSpaceZ = matrix * glm::dvec4(sourceGeom.halfSpaceZ, 1);
				}

				for (uint32_t i = 0; i < sourceGeom.numFaces; i++)
				{
					bimGeometry::Face f = sourceGeom.GetFace(i);
					glm::dvec3 a = matrix * glm::dvec4(sourceGeom.GetPoint(f.i0), 1);
					glm::dvec3 b = matrix * glm::dvec4(sourceGeom.GetPoint(f.i1), 1);
					glm::dvec3 c = matrix * glm::dvec4(sourceGeom.GetPoint(f.i2), 1);

					AddTransformedFace(newGeom, sourceGeom, f, a, b, c, normalMatrix, transformationBreaksWinding);
				}

				geomsTransformed.push_back(newGeom);
			}
		}

		return geomsTransformed;
	}

	inline void flattenRecursive(IfcComposedMesh &mesh, std::unordered_map<uint32_t, IfcGeometry> &geometryMap, std::vector<IfcGeometry> &geoms, glm::dmat4 mat)
	{
		glm::dmat4 newMat = mat * mesh.transformation;

		bool transformationBreaksWinding = MatrixFlipsTriangles(newMat);

		auto geomIt = geometryMap.find(mesh.expressID);

		if (geomIt != geometryMap.end())
		{
			auto meshGeom = geomIt->second;

			std::vector<IfcGeometry> transformedGeoms = transformIfcGeometry(meshGeom, newMat, transformationBreaksWinding);
			geoms.insert(geoms.end(), transformedGeoms.begin(), transformedGeoms.end());
		}

		for (auto &c : mesh.children)
		{
			flattenRecursive(c, geometryMap, geoms, newMat);
		}
	}

	/**
	 * Recursively flattens an IfcComposedMesh hierarchy into a list of geometries
	 * expressed in world coordinates.
	 *
	 * @param mesh         Root IfcComposedMesh to flatten
	 * @param geometryMap  Map of expressID -> local-space IfcGeometry
	 * @param geoms        Output vector collecting world-space geometries
	 * @param mat          Accumulated parent transform (world matrix)
	 *
	 * @note This function intentionally converts geometry from local space to
	 *       world space. The returned geometries must NOT be re-transformed.
	 */
	inline std::vector<IfcGeometry> flatten(IfcComposedMesh &mesh, std::unordered_map<uint32_t, IfcGeometry> &geometryMap, glm::dmat4 mat = glm::dmat4(1))
	{
		std::vector<IfcGeometry> geoms;
		flattenRecursive(mesh, geometryMap, geoms, mat);
		return geoms;
	}
	inline std::vector<IfcGeometry> flattenSolids(std::vector<IfcGeometry> geoms)
	{
		std::vector<IfcGeometry> newGeoms;
		IfcGeometry newGeom;
		for (uint32_t g = 0; g < geoms.size(); g++)
		{
			if (!geoms[g].halfSpace)
			{
				if (geoms[g].numFaces)
				{
					for (uint32_t i = 0; i < geoms[g].numFaces; i++)
					{
						bimGeometry::Face f = geoms[g].GetFace(i);
						glm::dvec3 a = geoms[g].GetPoint(f.i0);
						glm::dvec3 b = geoms[g].GetPoint(f.i1);
						glm::dvec3 c = geoms[g].GetPoint(f.i2);
						newGeom.AddFace(a, b, c);
					}
				}
			}
		}
		newGeoms.push_back(newGeom);
		for (uint32_t g = 0; g < geoms.size(); g++)
		{
			if (geoms[g].halfSpace)
			{
				newGeoms.push_back(geoms[g]);
			}
		}
		return newGeoms;
	}

	inline std::array<double, 16> FlattenTransformation(const glm::dmat4 &transformation)
	{
		std::array<double, 16> flatTransformation;

		for (int i = 0; i < 4; i++)
		{
			for (int j = 0; j < 4; j++)
			{
				flatTransformation[i * 4 + j] = transformation[i][j];
			}
		}

		return flatTransformation;
	}

	inline bool notPresent(glm::dvec3 pt, std::vector<glm::dvec3> points)
	{
		for (auto &pt2 : points)
		{
			if (pt.x == pt2.x && pt.y == pt2.y && pt.z == pt2.z)
			{
				return false;
			}
		}
		return true;
	}
}
