#include <array>
#include <vector>
#include <algorithm>
#include <glm/glm.hpp>
#include "geometry.h"
#include "epsilons.h"
#include "curve.h"
#include <mapbox/earcut.hpp>

#pragma once

#define CONST_PI 3.141592653589793238462643383279502884L

namespace bimGeometry
{
	constexpr int VERTEX_FORMAT_SIZE_FLOATS = 6;

	inline double cross2d(const glm::dvec2 &point1, const glm::dvec2 &point2)
	{
		return point1.x * point2.y - point1.y * point2.x;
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
		glm::dvec3 ab = b - a;
		glm::dvec3 ac = c - a;

		glm::dvec3 norm = glm::cross(ab, ac);
		return glm::length(norm) / 2;
	}

	inline double areaOfTriangle2D(glm::dvec2 a, glm::dvec2 b, glm::dvec2 c)
	{
		glm::dvec2 ab = b - a;
		glm::dvec2 ac = c - a;

		double norm = cross2d(ab, ac) / 2;
		return std::fabs(norm);
	}

	inline bool computeSafeNormal(const glm::dvec3 v1, const glm::dvec3 v2, const glm::dvec3 v3, glm::dvec3 &normal, double eps = 0)
	{
		glm::dvec3 v12(v2 - v1);
		glm::dvec3 v13(v3 - v1);

		glm::dvec3 norm = glm::cross(v12, v13);

		double len = glm::length(norm);

		if (len <= eps)
		{
			return false;
		}

		normal = norm / len;

		return true;
	}

	inline double VectorToAngle(double x, double y)
	{
		double dd = sqrt(x * x + y * y);
		if (std::abs(dd) < EPS_MINISCULE)
		{
			return 0;
		}
		double xx = x / dd;
		double yy = y / dd;

		double angle = acos(xx);
		double cosv = cos(angle);
		double sinv = sin(angle);
		if (glm::abs(xx - cosv) > 1e-5 || glm::abs(yy - sinv) > 1e-5)
		{
			angle = asin(yy);
			sinv = sin(angle);
			cosv = cos(angle);
			if (glm::abs(xx - cosv) > 1e-5 || glm::abs(yy - sinv) > 1e-5)
			{
				angle = angle + (CONST_PI - angle) * 2;
				sinv = sin(angle);
				cosv = cos(angle);
				if (glm::abs(xx - cosv) > 1e-5 || glm::abs(yy - sinv) > 1e-5)
				{
					angle = angle + CONST_PI;
				}
			}
		}

		return (angle / (2 * CONST_PI)) * 360;
	}

	inline bool GetWindingOfTriangle(const glm::dvec3 &a, const glm::dvec3 &b, const glm::dvec3 &c)
	{
		glm::dvec3 v12(b - a);
		glm::dvec3 v13(c - a);

		glm::dvec3 norm = glm::normalize(glm::cross(v12, v13));
		return glm::dot(norm, glm::dvec3(0, 0, 1)) > 0.0;
	}

	inline Geometry Revolution(glm::dmat4 transform, double startDegrees, double endDegrees, std::vector<glm::dvec3> Profile, double numRots)
	{
		Geometry geometry;

		glm::dvec3 cent = transform[3];
		glm::dvec3 vecX = glm::normalize(transform[0]);
		glm::dvec3 vecY = glm::normalize(transform[1]);
		glm::dvec3 vecZ = glm::normalize(transform[2]);
		std::vector<std::vector<glm::dvec3>> newPoints;

		for (int r = 0; r < numRots; r++)
		{
			std::vector<glm::dvec3> newList;
			newPoints.push_back(newList);
		}

		// Then we use the start and end angles as bounding boxes of the boundary ...
		//  ... we will represent this bounding box.

		double startRad = startDegrees / 180 * CONST_PI;
		double endRad = endDegrees / 180 * CONST_PI;
		double radSpan = endRad - startRad;
		double radStep = radSpan / (numRots - 1);

		for (size_t i = 0; i < Profile.size(); i++)
		{
			double xx = Profile[i].x - cent.x;
			double yy = Profile[i].y - cent.y;
			double zz = Profile[i].z - cent.z;

			double dx = vecX.x * xx + vecX.y * yy + vecX.z * zz;
			double dy = vecY.x * xx + vecY.y * yy + vecY.z * zz;
			double dz = vecZ.x * xx + vecZ.y * yy + vecZ.z * zz;
			double dd = sqrt(dx * dx + dy * dy);
			for (int r = 0; r < numRots; r++)
			{
				double angle = startRad + r * radStep;
				double dtempX = sin(angle) * dd;
				double dtempY = cos(angle) * dd;
				double newPx = dtempX * vecX.x + dtempY * vecY.x + dz * vecZ.x + cent.x;
				double newPy = dtempX * vecX.y + dtempY * vecY.y + dz * vecZ.y + cent.y;
				double newPz = dtempX * vecX.z + dtempY * vecY.z + dz * vecZ.z + cent.z;
				glm::dvec3 newPt = glm::dvec3(
					newPx,
					newPy,
					newPz);
				newPoints[r].push_back(newPt);
			}
		}

		for (int r = 0; r < numRots - 1; r++)
		{
			int r1 = r + 1;
			if (static_cast<size_t>(r1) >= newPoints.size())
			{
				break;
			}
			const std::vector<glm::dvec3> &newPointsR = newPoints[r];
			const std::vector<glm::dvec3> &newPointsR1 = newPoints[r1];
			if (newPointsR.size() > 0)
			{
				for (size_t s = 0; s < newPointsR.size() - 1; s++)
				{
					if (s + 1 >= newPointsR.size())
					{
						break;
					}
					if (s + 1 >= newPointsR1.size())
					{
						break;
					}
					geometry.AddFace(newPointsR[s], newPointsR[s + 1], newPointsR1[s]);
					geometry.AddFace(newPointsR1[s], newPointsR[s + 1], newPointsR1[s + 1]);
				}
			}
		}

		return geometry;
	}

	inline Geometry RevolveCylinder(glm::dmat4 transform, double startDegrees, double endDegrees, double minZ, double maxZ, int numRots, double radius)
	{
		Geometry geometry;

		glm::dvec3 cent = transform[3];
		glm::dvec3 vecX = glm::normalize(transform[0]);
		glm::dvec3 vecY = glm::normalize(transform[1]);
		glm::dvec3 vecZ = glm::normalize(transform[2]);

		std::vector<std::vector<glm::dvec3>> newPoints;
		for (int r = 0; r < numRots; r++)
		{
			std::vector<glm::dvec3> newList;
			newPoints.push_back(newList);
		}

		double startRad = startDegrees / 180 * CONST_PI;
		double endRad = endDegrees / 180 * CONST_PI;
		double radSpan = endRad - startRad;
		double radStep = radSpan / (numRots - 1);

		for (int r = 0; r < numRots; r++)
		{
			double angle = startRad + r * radStep;
			double dtempX = sin(angle) * radius;
			double dtempY = cos(angle) * radius;
			double newPx = dtempX * vecX.x + dtempY * vecY.x + minZ * vecZ.x + cent.x;
			double newPy = dtempX * vecX.y + dtempY * vecY.y + minZ * vecZ.y + cent.y;
			double newPz = dtempX * vecX.z + dtempY * vecY.z + minZ * vecZ.z + cent.z;
			glm::dvec3 newPt = glm::dvec3(
				newPx,
				newPy,
				newPz);
			newPoints[r].push_back(newPt);
		}
		for (int r = 0; r < numRots; r++)
		{
			double angle = startRad + r * radStep;
			double dtempX = sin(angle) * radius;
			double dtempY = cos(angle) * radius;
			double newPx = dtempX * vecX.x + dtempY * vecY.x + maxZ * vecZ.x + cent.x;
			double newPy = dtempX * vecX.y + dtempY * vecY.y + maxZ * vecZ.y + cent.y;
			double newPz = dtempX * vecX.z + dtempY * vecY.z + maxZ * vecZ.z + cent.z;
			glm::dvec3 newPt = glm::dvec3(
				newPx,
				newPy,
				newPz);
			newPoints[r].push_back(newPt);
		}

		for (int r = 0; r < numRots - 1; r++)
		{
			int r1 = r + 1;
			for (size_t s = 0; s < newPoints[r].size() - 1; s++)
			{
				geometry.AddFace(newPoints[r][s], newPoints[r][s + 1], newPoints[r1][s]);
				geometry.AddFace(newPoints[r1][s], newPoints[r][s + 1], newPoints[r1][s + 1]);
			}
		}

		return geometry;
	}

	inline bool MatrixFlipsTriangles(const glm::dmat3 &mat)
	{
		return glm::determinant(mat) < 0;
	}

	inline bool MatrixFlipsTriangles(const glm::dmat4 &mat)
	{
		return glm::determinant(mat) < 0;
	}

	// Elevation of the vertical profile (x = distance along, y = elevation) at distance `station`,
	// interpolated linearly between its vertices and clamped to its first and last elevation.
	inline double VerticalElevationAt(const std::vector<glm::dvec3> &vertical, double station)
	{
		if (station <= vertical.front().x)
		{
			return vertical.front().y;
		}
		for (size_t i = 1; i < vertical.size(); ++i)
		{
			const auto &a = vertical[i - 1];
			const auto &b = vertical[i];
			if (b.x >= station)
			{
				double span = b.x - a.x;
				if (span <= EPS_TINY)
				{
					return b.y;
				}
				double ratio = (station - a.x) / span;
				return a.y * (1.0 - ratio) + b.y * ratio;
			}
		}
		return vertical.back().y;
	}

	// Builds the 3D alignment curve from the horizontal (plan) and vertical (profile) layers.
	// `horizontalStations` holds the distance along the alignment of each horizontal vertex; when it is
	// missing, the cumulative chord length of the horizontal polyline is used instead.
	// The result has a vertex at every horizontal vertex and at every vertical vertex, merged by distance
	// along, so that profile breakpoints between two plan vertices (for example a crest curve on a straight)
	// are kept.
	inline std::vector<glm::dvec3> Convert2DAlignmentsTo3D(
		const std::vector<glm::dvec3> &horizontal,
		const std::vector<glm::dvec3> &vertical,
		const std::vector<double> &horizontalStations = {})
	{

		std::vector<glm::dvec3> curve3D;

		if (horizontal.empty() || vertical.empty())
		{
			return curve3D; // Return empty if no valid alignment
		}

		std::vector<double> stations = horizontalStations;
		if (stations.size() != horizontal.size())
		{
			stations.assign(horizontal.size(), 0.0);
			for (size_t i = 1; i < horizontal.size(); ++i)
			{
				double dx = horizontal[i].x - horizontal[i - 1].x;
				double dy = horizontal[i].y - horizontal[i - 1].y;
				stations[i] = stations[i - 1] + std::sqrt(dx * dx + dy * dy);
			}
		}

		size_t v = 0;
		for (size_t i = 0; i < horizontal.size(); ++i)
		{
			if (i > 0)
			{
				// Vertical vertices strictly between the previous horizontal vertex and this one
				double s0 = stations[i - 1];
				double s1 = stations[i];
				while (v < vertical.size() && vertical[v].x <= s0 + EPS_TINY)
				{
					v++;
				}
				double lastInserted = s0;
				while (v < vertical.size() && vertical[v].x < s1 - EPS_TINY)
				{
					double s = vertical[v].x;
					if (s > lastInserted + EPS_TINY)
					{
						double ratio = (s - s0) / (s1 - s0);
						glm::dvec3 pt = horizontal[i - 1] * (1.0 - ratio) + horizontal[i] * ratio;
						curve3D.emplace_back(pt.x, VerticalElevationAt(vertical, s), -pt.y);
						lastInserted = s;
					}
					v++;
				}
			}

			const auto &ptH = horizontal[i];
			curve3D.emplace_back(ptH.x, VerticalElevationAt(vertical, stations[i]), -ptH.y);
		}

		return curve3D;
	}

	// Distance along the alignment of every vertex of the horizontal layer, given its segments as polylines.
	// Within each segment the vertices are spaced by their chords, scaled so that the segment adds up to its
	// nominal length (`segmentLengths[j]`, ignored when not positive). Gaps between segments add nothing.
	inline std::vector<double> GetAlignmentStations(
		const std::vector<std::vector<glm::dvec3>> &segments,
		const std::vector<double> &segmentLengths)
	{
		std::vector<double> stations;
		double station = 0.0;
		for (size_t j = 0; j < segments.size(); ++j)
		{
			const auto &pts = segments[j];
			double chords = 0.0;
			for (size_t k = 1; k < pts.size(); ++k)
			{
				chords += glm::distance(glm::dvec2(pts[k]), glm::dvec2(pts[k - 1]));
			}
			double scale = 1.0;
			if (j < segmentLengths.size() && segmentLengths[j] > 0 && chords > EPS_TINY)
			{
				scale = segmentLengths[j] / chords;
			}
			for (size_t k = 0; k < pts.size(); ++k)
			{
				if (k > 0)
				{
					station += glm::distance(glm::dvec2(pts[k]), glm::dvec2(pts[k - 1])) * scale;
				}
				stations.push_back(station);
			}
		}
		return stations;
	}

	inline Curve GetEllipseCurve(float radiusX, float radiusY, int numSegments, glm::dmat3 placement = glm::dmat3(1), double startRad = 0, double endRad = CONST_PI * 2, bool swap = true, bool normalToCenterEnding = false)
	{
		Curve c;
        const bool fullCircle = std::abs(std::abs(endRad - startRad) - 2 * static_cast<double>(CONST_PI)) < 1e-12;
        numSegments = std::max(3, numSegments);
        // A full circle has numSegments sides and repeats its first point at the end.
        const int numPoints = fullCircle ? numSegments + 1 : numSegments;
		if (normalToCenterEnding)
		{
			double sweep_angle = (endRad - startRad);

			double step = sweep_angle / (numPoints - 1);

			if (endRad > startRad)
			{
				startRad -= step / 2;
				endRad += step / 2;
			}
			if (endRad <= startRad)
			{
				startRad += step / 2;
				endRad -= step / 2;
			}

			for (int i = 0; i < numPoints; i++)
			{
				double ratio = static_cast<double>(i) / (numPoints - 1);
				double angle = startRad + ratio * (endRad - startRad);

				glm::dvec2 circleCoordinate;
				if (swap)
				{
					circleCoordinate = glm::dvec2(
						radiusX * std::cos(angle),
						radiusY * std::sin(angle));
				}
				else
				{
					circleCoordinate = glm::dvec2(
						radiusX * std::sin(angle),
						radiusY * std::cos(angle));
				}
				glm::dvec2 pos = placement * glm::dvec3(circleCoordinate, 1);
				c.points.push_back(glm::dvec3(pos, 0));
			}

			c.points[0] = (c.points[0] + c.points[1]) * 0.5;

			c.points[c.points.size() - 1] = (c.points[c.points.size() - 1] + c.points[c.points.size() - 2]) * 0.5;

			// check for a closed curve
			if (fullCircle)
			{
				c.points.back() = c.points.front();

				if (MatrixFlipsTriangles(placement))
				{
					c.Invert();
				}
			}
		}
		else
		{
			for (int i = 0; i < numPoints; i++)
			{
				double ratio = static_cast<double>(i) / (numPoints - 1);
				double angle = startRad + ratio * (endRad - startRad);

				glm::dvec2 circleCoordinate;
				if (swap)
				{
					circleCoordinate = glm::dvec2(
						radiusX * std::cos(angle),
						radiusY * std::sin(angle));
				}
				else
				{
					circleCoordinate = glm::dvec2(
						radiusX * std::sin(angle),
						radiusY * std::cos(angle));
				}
				glm::dvec2 pos = placement * glm::dvec3(circleCoordinate, 1);
				c.points.push_back(glm::dvec3(pos, 0));
			}

			// check for a closed curve
			if (fullCircle)
			{
				c.points.back() = c.points.front();

				if (MatrixFlipsTriangles(placement))
				{
					c.Invert();
				}
			}
		}
		return c;
	}

	// Points of a parabolic vertical curve, `segments` chords or more. With `maxSagitta` > 0, the chords are made short
	// enough that none deviates from the parabola by more than `maxSagitta`: the sagitta of a chord of horizontal
	// length h is |g1 - g0| * h^2 / (8 * L). The number of chords is capped at `maxSegments`.
	inline std::vector<glm::dvec2> SolveParabola(uint16_t segments, [[maybe_unused]] glm::dvec2 startPoint, double HorizontalLength, double StartHeight, double StartGradient, double EndGradient, double maxSagitta = 0, uint16_t maxSegments = 4096)
	{
		std::vector<glm::dvec2> points;

		double R = HorizontalLength / (EndGradient - StartGradient);

		const double curvature = HorizontalLength > 0 ? std::abs(EndGradient - StartGradient) / HorizontalLength : 0;
		if (maxSagitta > 0 && curvature > 0)
		{
			const double needed = std::ceil(HorizontalLength / std::sqrt(8 * maxSagitta / curvature));
			if (needed > segments)
			{
				segments = static_cast<uint16_t>(std::min<double>(needed, std::max(segments, maxSegments)));
			}
		}

		for (double i = 0; i <= segments; i++)
		{
			double pr = i / segments;
			double grad = ((HorizontalLength * pr) / R) + StartGradient;
			double alt = (HorizontalLength * pr * (grad + StartGradient) * 0.5) + StartHeight;
			points.push_back(glm::dvec2(HorizontalLength * pr, alt));
		}

		return points;
	}

	inline std::vector<glm::dvec2> SolveClothoid(uint16_t segments, glm::dvec2 startPoint, double ifcStartDirection, double StartRadiusOfCurvature, double EndRadiusOfCurvature, double SegmentLength)
	{
		std::vector<glm::dvec2> points;

		bool inverse = false;
		if (abs(StartRadiusOfCurvature) > abs(EndRadiusOfCurvature))
		{
			inverse = true;
		}
    
		double A = sqrt(abs(EndRadiusOfCurvature - StartRadiusOfCurvature) * SegmentLength);
		double Api = A * sqrt(CONST_PI);
		double uMax = SegmentLength / Api;


		double vSin = 0;
		double vCos = 0;

		glm::dvec2 DirectionX(
			glm::cos(ifcStartDirection),
			glm::sin(ifcStartDirection));
		glm::dvec2 DirectionY(
			-glm::sin(ifcStartDirection),
			glm::cos(ifcStartDirection));

		if (EndRadiusOfCurvature < 0 || StartRadiusOfCurvature < 0)
		{
			DirectionY.x = -DirectionY.x;
			DirectionY.y = -DirectionY.y;
		}

		if (inverse)
		{
			DirectionX.x = -DirectionX.x;
			DirectionX.y = -DirectionX.y;
		}

		double def = 2000;
		double dif = def / segments;
		double count = 0;
		double tram = uMax / (def - 1);
		glm::dvec2 end(0, 0);
		glm::dvec2 prev(0, 0);
		glm::dvec2 endDir;
		for (double c = 1; c < def + 1; c++)
		{
			prev = end;
			end = startPoint + Api * (DirectionX * vCos + DirectionY * vSin);
			if (c == def || c == 1 || count >= dif)
			{
				points.push_back(end);
				count = 0;
			}
			if (c == def)
			{
				endDir = prev - end;
			}
			double val = c * tram;
			vSin += sin(CONST_PI * ((A * val * val) / (2 * abs(A)))) * tram;
			vCos += cos(CONST_PI * ((A * val * val) / (2 * abs(A)))) * tram;
			count++;
		}

		if (inverse)
		{
			DirectionX.x = -DirectionX.x;
			DirectionX.y = -DirectionX.y;

			glm::dvec2 newDirectionX(
				endDir.x,
				endDir.y);
			glm::dvec2 newDirectionY(
				-endDir.y,
				endDir.x);

			if (EndRadiusOfCurvature < 0 || StartRadiusOfCurvature < 0)
			{
				newDirectionY.x = -newDirectionY.x;
				newDirectionY.y = -newDirectionY.y;
			}

			newDirectionX = glm::normalize(newDirectionX);
			newDirectionY = glm::normalize(newDirectionY);

			for (uint32_t i = 0; i < points.size(); i++)
			{
				double xx = points[i].x - end.x;
				double yy = points[i].y - end.y;
				double dx = xx * newDirectionX.x + yy * newDirectionX.y;
				double dy = xx * newDirectionY.x + yy * newDirectionY.y;
				double newDx = startPoint.x + DirectionX.x * dx + DirectionY.x * dy;
				double newDy = startPoint.y + DirectionX.y * dx + DirectionY.y * dy;
				points[i].x = newDx;
				points[i].y = newDy;
			}
		}

		return points;
	}

	inline bimGeometry::Geometry Extrude(std::vector<glm::dvec3> &points, glm::dvec3 &dir, double len)
	{
		bimGeometry::Geometry geom;

		for (size_t j = 0; j < points.size() - 1; j++)
		{
			int j2 = j + 1;

			double npx = points[j].x + dir.x * len;
			double npy = points[j].y + dir.y * len;
			double npz = points[j].z + dir.z * len;
			glm::dvec3 nptj1 = glm::dvec3(
				npx,
				npy,
				npz);
			npx = points[j2].x + dir.x * len;
			npy = points[j2].y + dir.y * len;
			npz = points[j2].z + dir.z * len;
			glm::dvec3 nptj2 = glm::dvec3(
				npx,
				npy,
				npz);
			geom.AddFace(
				glm::dvec3(points[j].x, points[j].y, points[j].z),
				glm::dvec3(points[j2].x, points[j2].y, points[j2].z),
				nptj1);
			geom.AddFace(
				glm::dvec3(points[j2].x, points[j2].y, points[j2].z),
				nptj2,
				nptj1);
		}
		return geom;
	}

	enum class Projection
	{
		XY,
		XZ,
		YZ
	};
	using Point = std::array<double, 3>;

	// Projecta el polígon a 2D segons la millor vista
	inline Projection bestProjection(const std::vector<Point> &poly)
	{
		auto area2D = [](const std::vector<Point> &p, int i1, int i2)
		{
			double area = 0.0;
			for (size_t i = 0; i < p.size(); ++i)
			{
				const auto &a = p[i];
				const auto &b = p[(i + 1) % p.size()];
				area += (a[i1] * b[i2]) - (b[i1] * a[i2]);
			}
			return std::abs(area * 0.5);
		};

		double areaXY = area2D(poly, 0, 1); // x, y
		double areaXZ = area2D(poly, 0, 2); // x, z
		double areaYZ = area2D(poly, 1, 2); // y, z

		if (areaXY >= areaXZ && areaXY >= areaYZ)
			return Projection::XY;
		if (areaXZ >= areaYZ)
			return Projection::XZ;
		return Projection::YZ;
	}

	// Funció per projectar punts 3D a 2D segons la projecció triada
	inline std::vector<std::vector<Point>> projectTo2D(
		const std::vector<std::vector<Point>> &poly3D,
		Projection proj)
	{

		std::vector<std::vector<Point>> poly2D(poly3D.size());

		for (size_t i = 0; i < poly3D.size(); ++i)
		{
			for (const auto &pt : poly3D[i])
			{
				switch (proj)
				{
				case Projection::XY:
					poly2D[i].push_back({pt[0], pt[1], pt[2]});
					break;
				case Projection::XZ:
					poly2D[i].push_back({pt[0], pt[2], pt[1]});
					break;
				case Projection::YZ:
					poly2D[i].push_back({pt[1], pt[2], pt[0]});
					break;
				}
			}
		}

		return poly2D;
	}

	inline bimGeometry::Geometry Extrude(std::vector<std::vector<glm::dvec3>> profile, glm::dvec3 dir, double distance, glm::dvec3 cuttingPlaneNormal = glm::dvec3(0), glm::dvec3 cuttingPlanePos = glm::dvec3(0))
	{
		bimGeometry::Geometry geom;
		std::vector<bool> holesIndicesHash;

		// check if first point is equal to last point, otherwise the outer loop of the shape is not closed
		glm::dvec3 lastToFirstPoint = profile[0].front() - profile[0].back();
		if (glm::length(lastToFirstPoint) > 1e-8)
		{
			profile[0].push_back(profile[0].front());
		}

		// build the caps
		{
			int polygonCount = profile.size(); // Main profile + holes
			std::vector<std::vector<Point>> polygon(polygonCount);

			glm::dvec3 capNormal(0);
			for (size_t i = 0, n = profile[0].size(); i < n; i++)
			{
				capNormal += glm::cross(profile[0][i], profile[0][(i + 1) % n]);
			}
			double capNormalLength = glm::length(capNormal);
			capNormal = capNormalLength > 0 ? capNormal / capNormalLength : glm::normalize(dir);
			if (glm::dot(capNormal, dir) < 0)
			{
				capNormal = -capNormal;
			}

			glm::dvec3 normal = capNormal;

			for (size_t i = 0; i < profile[0].size(); i++)
			{
				glm::dvec3 pt = profile[0][i];
				glm::dvec4 et = glm::dvec4(glm::dvec3(pt) + dir * distance, 1);

				geom.AddPoint(et, normal);
				polygon[0].push_back(Point{pt.x, pt.y, pt.z});
			}

			for (size_t i = 0; i < profile[0].size(); i++)
			{
				holesIndicesHash.push_back(false);
			}

			for (size_t i = 1; i < profile.size(); i++)
			{
				std::vector<glm::dvec3> hole = profile[i];
				int pointCount = hole.size();

				for (int j = 0; j < pointCount; j++)
				{
					holesIndicesHash.push_back(j == 0);

					glm::dvec3 pt = hole[j];
					glm::dvec4 et = glm::dvec4(pt + dir * distance, 1);

					profile[0].push_back(pt);
					geom.AddPoint(et, normal);
					polygon[i].push_back({pt.x, pt.y, pt.z}); // Index 0 is main profile; see earcut reference
				}
			}

			Projection proj = bestProjection(polygon[0]);
			auto polygon2D = projectTo2D(polygon, proj);
			std::vector<uint32_t> indices = mapbox::earcut<uint32_t>(polygon2D);

			uint32_t offset = 0;
			bool flipWinding = false;

			if (indices.size() >= 3)
			{
				bool winding = GetWindingOfTriangle(geom.GetPoint(offset + indices[0]), geom.GetPoint(offset + indices[1]), geom.GetPoint(offset + indices[2]));
				bool flipWinding = !winding;

				for (size_t i = 0; i < indices.size(); i += 3)
				{
					if (flipWinding)
					{
						geom.AddFace(offset + indices[i + 0], offset + indices[i + 2], offset + indices[i + 1], -1);
					}
					else
					{
						geom.AddFace(offset + indices[i + 0], offset + indices[i + 1], offset + indices[i + 2], -1);
					}
				}
			}

			offset += geom.numPoints;

			normal = -capNormal;
			if (cuttingPlaneNormal != glm::dvec3(0))
			{
				normal = glm::normalize(cuttingPlaneNormal);
				if (glm::dot(normal, dir) > 0)
				{
					normal = -normal;
				}
			}

			for (size_t i = 0; i < profile[0].size(); i++)
			{
				glm::dvec3 pt = profile[0][i];
				glm::dvec4 et = glm::dvec4(glm::dvec3(pt), 1);

				if (cuttingPlaneNormal != glm::dvec3(0))
				{
					et = glm::dvec4(glm::dvec3(pt), 1);
					glm::dvec3 transDir = glm::dvec4(dir, 0);

					// project {et} onto the plane, following the extrusion normal
					double ldotn = glm::dot(transDir, cuttingPlaneNormal);
					if (ldotn == 0)
					{
					}
					else
					{
						glm::dvec3 dpos = cuttingPlanePos - glm::dvec3(et);
						double dist = glm::dot(dpos, cuttingPlaneNormal) / ldotn;
						// we want to apply dist, even when negative
						et = et + glm::dvec4(dist * transDir, 1);
					}
				}

				geom.AddPoint(et, normal);
			}

			for (size_t i = 0; i < indices.size(); i += 3)
			{
				if (flipWinding)
				{
					geom.AddFace(offset + indices[i + 0], offset + indices[i + 1], offset + indices[i + 2], -1);
				}
				else
				{
					geom.AddFace(offset + indices[i + 0], offset + indices[i + 2], offset + indices[i + 1], -1);
				}
			}
		}

		uint32_t capSize = profile[0].size();
		for (size_t i = 1; i < capSize; i++)
		{
			// https://github.com/tomvandig/web-ifc/issues/5
			if (holesIndicesHash[i])
			{
				continue;
			}

			uint32_t bl = i - 1;
			uint32_t br = i - 0;

			uint32_t tl = capSize + i - 1;
			uint32_t tr = capSize + i - 0;

			// this winding should be correct
			geom.AddFace(geom.GetPoint(tl),
						 geom.GetPoint(br),
						 geom.GetPoint(bl));

			geom.AddFace(geom.GetPoint(tl),
						 geom.GetPoint(tr),
						 geom.GetPoint(br));
		}

		return geom;
	}

	inline glm::dvec3 projectOntoPlane(const glm::dvec3 &origin, const glm::dvec3 &normal, const glm::dvec3 &point, const glm::dvec3 &dir)
	{
		// project {et} onto the plane, following the extrusion normal
		double ldotn = glm::dot(dir, normal);
		if (ldotn == 0)
		{
			return glm::dvec3(0);
		}
		else
		{
			glm::dvec3 dpos = origin - glm::dvec3(point);
			double dist = glm::dot(dpos, normal) / ldotn;
			return point + dist * dir;
		}
	}

	// Initial profile frame of a sweep from the tangent of its first directrix segment and the initial normal.
	// With a usable normal, Axis1 is the normal projected onto the section plane and Axis2 = tangent x Axis1.
	// Without one, an arbitrary orthogonal frame is derived from the tangent (the basis vectors guarantee a non-degenerate cross product).
	inline void InitialSectionFrame(const glm::dvec3 &tangent, const glm::dvec3 &initialNormal, glm::dvec3 &left, glm::dvec3 &right)
	{
		const glm::dvec3 axis1 = initialNormal - tangent * glm::dot(initialNormal, tangent);
		if (glm::length(axis1) > EPS_MINISCULE)
		{
			right = -glm::normalize(axis1);
		}
		else
		{
			const glm::dvec3 candidates[] = {
				glm::dvec3(tangent.y, tangent.x, tangent.z),
				glm::dvec3(tangent.x, tangent.z, tangent.y),
				glm::dvec3(tangent.z, tangent.y, tangent.x),
				glm::dvec3(1, 0, 0),
				glm::dvec3(0, 1, 0),
				glm::dvec3(0, 0, 1)};
			glm::dvec3 seed(0);
			for (const auto &candidate : candidates)
			{
				seed = glm::cross(tangent, candidate);
				if (seed != glm::dvec3(0))
				{
					break;
				}
			}
			right = glm::normalize(glm::cross(tangent, seed));
		}
		left = glm::normalize(glm::cross(tangent, right));
	}

	//! This implementation generates much more vertices than needed, and does not have smoothed normals
	// rotate90 selects the profile mapping of the initial frame (see InitialSectionFrame): true maps profile x to Axis1
	// (the initial normal) and y to Axis2. IFCSURFACECURVESWEPTAREASOLID passes true with the reference surface normal.
	// Other callers choose the value themselves; it is not inferred from IFC.
	//! profile[0] is the outer contour, profile[1..] are holes (e.g. from IfcCircleHollowProfileDef)
	inline Geometry SweepFunction(const double scaling, const bool closed, const std::vector<std::vector<glm::dvec3>> &profile, const std::vector<glm::dvec3> &directrix, const glm::dvec3 &initialDirectrixNormal = glm::dvec3(0), const bool rotate90 = false, const bool optimize = true)
	{
		Geometry geom;

		std::vector<glm::vec<3, glm::f64>> dpts;

		// Remove repeated points
		for (size_t i = 0; i < directrix.size(); i++)
		{
			if (i < directrix.size() - 1)
			{
				if (glm::distance(directrix[i], directrix[i + 1]) > EPS_BIG2 / scaling || !optimize)
				{
					dpts.push_back(directrix[i]);
				}
			}
			else
			{
				dpts.push_back(directrix[i]);
			}
		}

		if (dpts.size() < 2) return geom;
		if (closed)
		{
			glm::vec<3, glm::f64> dirStart = dpts[dpts.size() - 2] - dpts[dpts.size() - 1];
			glm::vec<3, glm::f64> dirEnd = dpts[1] - dpts[0];
			std::vector<glm::vec<3, glm::f64>> newDpts;
			newDpts.push_back(dpts[0] + dirStart);
			for (size_t i = 0; i < dpts.size(); i++)
			{
				newDpts.push_back(dpts[i]);
			}
			newDpts.push_back(dpts[dpts.size() - 1] + dirEnd);
			dpts = newDpts;
		}

		if (dpts.size() <= 1)
		{
			// nothing to sweep
			return geom;
		}

		// cap normals for open sweeps (dpts is unmodified when not closed)
		glm::dvec3 startNormal(0);
		glm::dvec3 endNormal(0);
		if (!closed)
		{
			startNormal = -glm::normalize(dpts[1] - dpts[0]);
			endNormal = glm::normalize(dpts[dpts.size() - 1] - dpts[dpts.size() - 2]);
		}

		// compute the swept curve of each profile ring for each part of the directrix
		std::vector<std::vector<Curve>> curves; // curves[i][r]: ring r at directrix point i

		for (size_t i = 0; i < dpts.size(); i++)
		{
			glm::dvec3 planeNormal;
			glm::dvec3 directrixSegmentNormal;
			glm::dvec3 planeOrigin;

			if (i == 0) // start
			{
				planeNormal = glm::normalize(dpts[1] - dpts[0]);
				directrixSegmentNormal = planeNormal;
				planeOrigin = dpts[0];
			}
			else if (i == dpts.size() - 1) // end
			{
				planeNormal = glm::normalize(dpts[i] - dpts[i - 1]);
				directrixSegmentNormal = planeNormal;
				planeOrigin = dpts[i];
			}
			else // middle
			{
				const glm::dvec3 n1 = glm::normalize(dpts[i] - dpts[i - 1]);
				const glm::dvec3 n2 = glm::normalize(dpts[i + 1] - dpts[i]);
				// A reversal has no finite miter plane. Collinear forward segments do.
				if (glm::dot(n1, n2) < -COPLANAR_MIN_COS) return geom;
				planeNormal = glm::normalize(n1 + n2);
				directrixSegmentNormal = n1;

				planeOrigin = dpts[i];
			}

			std::vector<Curve> curvesAtPoint(profile.size());

			if (curves.empty())
			{
				// construct initial curve
				glm::dvec3 left;
				glm::dvec3 right;
				InitialSectionFrame(directrixSegmentNormal, initialDirectrixNormal, left, right);

				// project the profile rings onto planeNormal, place on planeOrigin
				for (size_t r = 0; r < profile.size(); r++)
				{
					auto &ppts = profile[r];
					for (auto &pt2D : ppts)
					{
						glm::dvec3 pt = -pt2D.x * left + -pt2D.y * right + planeOrigin;
						if (rotate90)
						{
							pt = -pt2D.x * right - pt2D.y * left + planeOrigin;
						}
						glm::dvec3 proj = bimGeometry::projectOntoPlane(planeOrigin, planeNormal, pt, directrixSegmentNormal);

						curvesAtPoint[r].Add(proj);
					}
				}
			}
			else
			{
				// project previous curves onto the normal
				const std::vector<Curve> &prevCurves = curves.back();

				for (size_t r = 0; r < prevCurves.size(); r++)
				{
					auto &ppts = prevCurves[r].points;
					for (auto &pt : ppts)
					{
						glm::dvec3 proj = bimGeometry::projectOntoPlane(planeOrigin, planeNormal, pt, directrixSegmentNormal);

						curvesAtPoint[r].Add(proj);
					}
				}
			}

			if (!closed || (i != 0 && i != dpts.size() - 1))
			{
				curves.push_back(curvesAtPoint);
			}
		}

		if (closed)
		{
			dpts.pop_back();
			dpts.erase(dpts.begin());
		}

		// connect the curves
		for (size_t i = 1; i < dpts.size(); i++)
		{

			const auto &c1 = curves[i - 1];
			const auto &c2 = curves[i];

			for (size_t r = 0; r < c1.size(); r++)
			{
				const auto &ring1 = c1[r].points;
				const auto &ring2 = c2[r].points;

				uint32_t capSize = ring1.size();
				for (size_t j = 1; j < capSize; j++)
				{
					glm::dvec3 bl = ring1[j - 1];
					glm::dvec3 br = ring1[j - 0];

					glm::dvec3 tl = ring2[j - 1];
					glm::dvec3 tr = ring2[j - 0];

					geom.AddFace(tl, br, bl);
					geom.AddFace(tl, tr, br);
				}
			}
		}

		// add caps to open sweeps
		if (!closed)
		{
			// triangulate a cap (outer ring + holes) with earcut
			auto AddCap = [&](const std::vector<Curve> &rings, const glm::dvec3 &normal)
			{
				uint32_t offset = geom.numPoints;
				std::vector<std::vector<Point>> polygon(rings.size());

				for (size_t r = 0; r < rings.size(); r++)
				{
					const auto &ring = rings[r].points;
					for (const auto &pt : ring)
					{
						geom.AddPoint(pt, normal);
						polygon[r].push_back(Point{pt.x, pt.y, pt.z});
					}
				}

				Projection proj = bestProjection(polygon[0]);
				auto polygon2D = projectTo2D(polygon, proj);
				std::vector<uint32_t> indices = mapbox::earcut<uint32_t>(polygon2D);

				bool flipWinding = false;
				if (indices.size() >= 3)
				{
					glm::dvec3 a = geom.GetPoint(offset + indices[0]);
					glm::dvec3 b = geom.GetPoint(offset + indices[1]);
					glm::dvec3 c = geom.GetPoint(offset + indices[2]);
					glm::dvec3 triNormal = glm::cross(b - a, c - a);
					if (glm::dot(triNormal, normal) < 0)
					{
						flipWinding = true;
					}
				}

				for (size_t i = 0; i < indices.size(); i += 3)
				{
					if (flipWinding)
					{
						geom.AddFace(offset + indices[i + 0], offset + indices[i + 2], offset + indices[i + 1], -1);
					}
					else
					{
						geom.AddFace(offset + indices[i + 0], offset + indices[i + 1], offset + indices[i + 2], -1);
					}
				}
			};

			AddCap(curves[0], startNormal);
			AddCap(curves[curves.size() - 1], endNormal);
		}

		return geom;
	}

	inline Geometry SweepCircular(const double scaling, const bool closed, const std::vector<glm::dvec3> &profile, const double radius, const std::vector<glm::dvec3> &directrix, const glm::dvec3 &initialDirectrixNormal = glm::dvec3(0), const bool rotate90 = false, const double innerRadius = 0)
	{
		Geometry geom;
		if (radius <= 0 || innerRadius < 0 || innerRadius >= radius) return geom;

		std::vector<glm::vec<3, glm::f64>> dpts;

		// Remove repeated points
		for (size_t i = 0; i < directrix.size(); i++)
		{
			if (i < directrix.size() - 1)
			{
				if (glm::distance(directrix[i], directrix[i + 1]) > EPS_BIG2 / scaling)
				{
					dpts.push_back(directrix[i]);
				}
			}
			else
			{
				dpts.push_back(directrix[i]);
			}
		}

		if (dpts.size() < 2) return geom;
		if (closed)
		{
			glm::vec<3, glm::f64> dirStart = dpts[dpts.size() - 2] - dpts[dpts.size() - 1];
			glm::vec<3, glm::f64> dirEnd = dpts[1] - dpts[0];
			std::vector<glm::vec<3, glm::f64>> newDpts;
			newDpts.push_back(dpts[0] + dirStart);
			for (size_t i = 0; i < dpts.size(); i++)
			{
				newDpts.push_back(dpts[i]);
			}
			newDpts.push_back(dpts[dpts.size() - 1] + dirEnd);
			dpts = newDpts;
		}

		if (dpts.size() <= 1)
		{
			// nothing to sweep
			return geom;
		}

		// compute curve for each part of the directrix
		std::vector<std::vector<glm::dvec3>> curves;

		for (size_t i = 0; i < dpts.size(); i++)
		{
			std::vector<glm::dvec3> segmentForCurve;

			glm::dvec3 planeNormal;
			glm::dvec3 directrixSegmentNormal;
			glm::dvec3 planeOrigin;

			if (i == 0) // start
			{
				planeNormal = glm::normalize(dpts[1] - dpts[0]);
				directrixSegmentNormal = planeNormal;
				planeOrigin = dpts[0];
			}
			else if (i == dpts.size() - 1) // end
			{
				planeNormal = glm::normalize(dpts[i] - dpts[i - 1]);
				directrixSegmentNormal = planeNormal;
				planeOrigin = dpts[i];
			}
			else // middle
			{
                const glm::dvec3 n1 = glm::normalize(dpts[i] - dpts[i - 1]);
                const glm::dvec3 n2 = glm::normalize(dpts[i + 1] - dpts[i]);
                // A reversal has no finite miter plane. Collinear forward segments do.
                if (glm::dot(n1, n2) < -COPLANAR_MIN_COS) return geom;
                planeNormal = glm::normalize(n1 + n2);
                directrixSegmentNormal = n1;

				planeOrigin = dpts[i];
			}

			if (curves.empty())
			{
				// construct initial curve
				glm::dvec3 left;
				glm::dvec3 right;
				InitialSectionFrame(directrixSegmentNormal, initialDirectrixNormal, left, right);

				// project profile onto planeNormal, place on planeOrigin
				// TODO: look at holes
				auto &ppts = profile;
				for (auto &pt2D : ppts)
				{
					glm::dvec3 pt = -pt2D.x * left + -pt2D.y * right + planeOrigin;
					if (rotate90)
					{
						pt = -pt2D.x * right - pt2D.y * left + planeOrigin;
					}
					glm::dvec3 proj = bimGeometry::projectOntoPlane(planeOrigin, planeNormal, pt, directrixSegmentNormal);

					segmentForCurve.push_back(proj);
				}
			}
			else
			{
				// project previous curve onto the normal
				const std::vector<glm::dvec3> &prevCurve = curves.back();

				auto &ppts = prevCurve;
				for (auto &pt : ppts)
				{
					glm::dvec3 proj = bimGeometry::projectOntoPlane(planeOrigin, planeNormal, pt, directrixSegmentNormal);

					segmentForCurve.push_back(proj);
				}
			}

			if (!closed || (i != 0 && i != dpts.size() - 1))
			{
				curves.push_back(segmentForCurve);
			}
		}

		if (closed)
		{
			dpts.pop_back();
			dpts.erase(dpts.begin());
		}

        // Close each circular contour explicitly; the curve sampler need not repeat
        // its first point. Build inward-facing inner walls and annular end faces.
        if (curves.size() < 2) return geom;
        for (auto& ring : curves)
            if (ring.size() > 1 && glm::distance(ring.front(), ring.back()) < EPS_SMALL)
                ring.pop_back();
        const size_t count = curves.front().size();
        if (count < 3) return geom;
        for (const auto& ring : curves) if (ring.size() != count) return geom;
        if (closed && glm::distance(dpts.front(), dpts.back()) < EPS_SMALL)
            curves.back() = curves.front();
        auto inner = [&](size_t i, size_t j) {
            return dpts[i] + (curves[i][j] - dpts[i]) * (innerRadius / radius);
        };
        auto face = [&](glm::dvec3 a, glm::dvec3 b, glm::dvec3 c, glm::dvec3 outward) {
            if (glm::dot(glm::cross(b - a, c - a), outward) < 0) std::swap(b, c);
            geom.AddFace(a, b, c);
        };
        for (size_t i = 1; i < curves.size(); ++i)
        {
            for (size_t j = 0; j < count; ++j)
            {
                const size_t k = (j + 1) % count;
                const glm::dvec3 radial = (curves[i - 1][j] + curves[i - 1][k]) * 0.5 - dpts[i - 1];
                face(curves[i - 1][j], curves[i - 1][k], curves[i][k], radial);
                face(curves[i - 1][j], curves[i][k], curves[i][j], radial);
                if (innerRadius > 0)
                {
                    face(inner(i - 1, j), inner(i - 1, k), inner(i, k), -radial);
                    face(inner(i - 1, j), inner(i, k), inner(i, j), -radial);
                }
            }
        }
        if (!closed)
        {
            for (size_t i : {size_t(0), curves.size() - 1})
            {
                const glm::dvec3 normal = i == 0 ? dpts[0] - dpts[1] : dpts[i] - dpts[i - 1];
                for (size_t j = 0; j < count; ++j)
                {
                    const size_t k = (j + 1) % count;
                    if (innerRadius > 0)
                    {
                        face(curves[i][j], curves[i][k], inner(i, k), normal);
                        face(curves[i][j], inner(i, k), inner(i, j), normal);
                    }
                    else face(dpts[i], curves[i][j], curves[i][k], normal);
                }
            }
        }
        return geom;
    }

    // Each section contains an outer ring followed by its void boundaries.
    inline Geometry SectionedSurfaceRings(std::vector<std::vector<std::vector<glm::dvec3>>> sections, bool buildCaps, double eps = 0.0)
    {
        Geometry geom;
        if (sections.size() < 2 || sections.front().empty()) return geom;
        const double tolerance = std::max(eps, 1e-12);
        const size_t ringCount = sections.front().size();
        std::vector<bool> closed(ringCount);
        for (size_t r = 0; r < ringCount; ++r)
        {
            const auto& ring = sections.front()[r];
            if (ring.size() < 2) return geom;
            closed[r] = buildCaps || glm::distance(ring.front(), ring.back()) < tolerance;
        }
        for (auto& section : sections)
        {
            if (section.size() != ringCount) return geom;
            for (auto& ring : section)
            {
                if (ring.size() > 2 && glm::distance(ring.front(), ring.back()) < tolerance) ring.pop_back();
                if (ring.size() < (buildCaps ? 3 : 2)) return geom;
            }
        }
        for (const auto& section : sections)
            for (size_t r = 0; r < ringCount; ++r)
                if (section[r].size() != sections.front()[r].size()) return geom;
        auto normal = [](const std::vector<glm::dvec3>& ring) {
            glm::dvec3 n(0);
            for (size_t j = 0; j < ring.size(); ++j)
                n += glm::cross(ring[j] - ring.front(), ring[(j + 1) % ring.size()] - ring.front());
            return n;
        };
        glm::dvec3 advance(0);
        for (size_t j = 0; j < sections[0][0].size(); ++j) advance += sections[1][0][j] - sections[0][0][j];
        if (buildCaps)
        {
            // Inner walls have the opposite orientation to the outer shell.
            for (auto& section : sections)
                for (size_t r = 0; r < ringCount; ++r)
                    if (glm::dot(normal(section[r]), advance) * (r == 0 ? 1.0 : -1.0) < 0)
                        std::reverse(section[r].begin(), section[r].end());
        }
        for (size_t i = 1; i < sections.size(); ++i)
            for (size_t r = 0; r < ringCount; ++r)
            {
                const auto& a = sections[i - 1][r];
                const auto& b = sections[i][r];
                const size_t edges = closed[r] ? a.size() : a.size() - 1;
                for (size_t j = 0; j < edges; ++j)
                {
                    const size_t k = (j + 1) % a.size();
                    geom.AddFace(a[j], a[k], b[k]);
                    geom.AddFace(a[j], b[k], b[j]);
                }
            }
        if (buildCaps)
            for (size_t cap : {size_t(0), sections.size() - 1})
            {
                std::vector<std::vector<Point>> polygon;
                std::vector<glm::dvec3> vertices;
                for (const auto& ring : sections[cap])
                {
                    polygon.emplace_back();
                    for (const auto& p : ring)
                    {
                        polygon.back().push_back({p.x, p.y, p.z});
                        vertices.push_back(p);
                    }
                }
                const auto projected = projectTo2D(polygon, bestProjection(polygon.front()));
                const auto indices = mapbox::earcut<uint32_t>(projected);
                std::vector<std::array<uint32_t, 3>> capFaces;
                for (size_t j = 0; j + 2 < indices.size(); j += 3)
                    capFaces.push_back({indices[j], indices[j + 1], indices[j + 2]});
                // Earcut can omit collinear vertices along a hole bridge. Split those
                // edges so cap boundaries still match the independently built walls.
                for (size_t i = 0; i < capFaces.size(); ++i)
                {
                    bool split = true;
                    while (split)
                    {
                        split = false;
                        for (uint32_t v = 0; v < vertices.size() && !split; ++v)
                            for (size_t e = 0; e < 3 && !split; ++e)
                            {
                                const auto triangle = capFaces[i];
                                if (v == triangle[0] || v == triangle[1] || v == triangle[2]) continue;
                                const auto a = triangle[e], b = triangle[(e + 1) % 3], c = triangle[(e + 2) % 3];
                                const auto edge = vertices[b] - vertices[a], offset = vertices[v] - vertices[a];
                                const double length2 = glm::dot(edge, edge);
                                if (length2 == 0) continue;
                                const double t = glm::dot(offset, edge) / length2;
                                if (t <= 1e-12 || t >= 1 - 1e-12 || glm::length(offset - t * edge) > 1e-12) continue;
                                capFaces[i] = {a, v, c};
                                capFaces.push_back({v, b, c});
                                split = true;
                            }
                    }
                }
                const glm::dvec3 outward = normal(sections[cap][0]) * (cap == 0 ? -1.0 : 1.0);
                for (const auto& triangle : capFaces)
                {
                    auto a = vertices[triangle[0]], b = vertices[triangle[1]], c = vertices[triangle[2]];
                    if (glm::dot(glm::cross(b - a, c - a), outward) < 0) std::swap(b, c);
                    geom.AddFace(a, b, c);
                }
            }
        return geom;
    }

    inline Geometry SectionedSurface(std::vector<std::vector<glm::dvec3>> profiles, bool buildCaps, double eps = 0.0)
    {
        std::vector<std::vector<std::vector<glm::dvec3>>> sections;
        for (auto& profile : profiles) sections.push_back({std::move(profile)});
        return SectionedSurfaceRings(std::move(sections), buildCaps, eps);
    }

	inline Curve GetRectangleCurve(double xdim, double ydim, glm::dmat4 placement = glm::dmat4(1), int numSegments = 12, double radius = 0)
	{
		if (radius == 0)
		{
			double halfX = xdim / 2;
			double halfY = ydim / 2;

			// can't use glm::dvec3 - a sample model fails
			glm::dvec2 bl = glm::dvec2(-halfX, -halfY);
			glm::dvec2 br = glm::dvec2(halfX, -halfY);

			glm::dvec2 tl = glm::dvec2(-halfX, halfY);
			glm::dvec2 tr = glm::dvec2(halfX, halfY);

			Curve c;
			c.Add(glm::dvec3(placement * glm::dvec4(bl, 0, 1)));
			c.Add(glm::dvec3(placement * glm::dvec4(br, 0, 1)));
			c.Add(glm::dvec3(placement * glm::dvec4(tr, 0, 1)));
			c.Add(glm::dvec3(placement * glm::dvec4(tl, 0, 1)));
			c.Add(glm::dvec3(placement * glm::dvec4(bl, 0, 1)));

			if (MatrixFlipsTriangles(placement))
			{
				c.Invert();
			}

			return c;
		}
		else
		{
			double halfX = xdim / 2;
			double halfY = ydim / 2;

			// can't use glm::dvec3 - a sample model fails
			glm::dvec2 bl = glm::dvec2(-halfX + radius, -halfY + radius);
			glm::dvec2 br = glm::dvec2(halfX - radius, -halfY + radius);
			glm::dvec2 tl = glm::dvec2(-halfX + radius, halfY - radius);
			glm::dvec2 tr = glm::dvec2(halfX - radius, halfY - radius);

			// Create placement matrices for each corner
			glm::dmat3 placement1 = glm::dmat3(1);
			placement1[2][0] = bl.x;
			placement1[2][1] = bl.y;

			glm::dmat3 placement2 = glm::dmat3(1);
			placement2[2][0] = br.x;
			placement2[2][1] = br.y;

			glm::dmat3 placement3 = glm::dmat3(1);
			placement3[2][0] = tl.x;
			placement3[2][1] = tl.y;

			glm::dmat3 placement4 = glm::dmat3(1);
			placement4[2][0] = tr.x;
			placement4[2][1] = tr.y;

			// Generate the rounded corners with appropriate angles for each quadrant
			std::vector<glm::dvec3> round1 = (bimGeometry::GetEllipseCurve(radius, radius, numSegments, placement1, CONST_PI, 3 * CONST_PI / 2)).points;	 // BL: 180° to 270°
			std::vector<glm::dvec3> round2 = (bimGeometry::GetEllipseCurve(radius, radius, numSegments, placement2, 3 * CONST_PI / 2, 2 * CONST_PI)).points; // BR: 270° to 360°
			std::vector<glm::dvec3> round3 = (bimGeometry::GetEllipseCurve(radius, radius, numSegments, placement3, CONST_PI / 2, CONST_PI)).points;		 // TL: 90° to 180°
			std::vector<glm::dvec3> round4 = (bimGeometry::GetEllipseCurve(radius, radius, numSegments, placement4, 0, CONST_PI / 2)).points;

			Curve c;
			for (size_t i = 0; i < round1.size(); i++)
			{
				c.Add(glm::dvec3(placement * glm::dvec4(round1[i], 1)));
			}
			for (size_t i = 0; i < round2.size(); i++)
			{
				c.Add(glm::dvec3(placement * glm::dvec4(round2[i], 1)));
			}
			for (size_t i = 0; i < round4.size(); i++)
			{
				c.Add(glm::dvec3(placement * glm::dvec4(round4[i], 1)));
			}
			for (size_t i = 0; i < round3.size(); i++)
			{
				c.Add(glm::dvec3(placement * glm::dvec4(round3[i], 1)));
			}
			if (round1.size() > 0)
			{
				c.Add(glm::dvec3(placement * glm::dvec4(round1[0], 1)));
			}

			if (MatrixFlipsTriangles(placement))
			{
				c.Invert();
			}

			return c;
		}
	}

	inline Curve GetIShapedCurve(double width, double depth, double webThickness, double flangeThickness, bool hasFillet, double filletRadius, glm::dmat4 placement = glm::dmat4(1))
	{
		Curve c;

		double hw = width / 2;
		double hd = depth / 2;
		double hweb = webThickness / 2;

		c.points.push_back(placement * glm::dvec4(-hw, +hd, 0, 1));					  // TL
		c.points.push_back(placement * glm::dvec4(+hw, +hd, 0, 1));					  // TR
		c.points.push_back(placement * glm::dvec4(+hw, +hd - flangeThickness, 0, 1)); // TR knee

		if (hasFillet)
		{
			// TODO: interpolate
			c.points.push_back(placement * glm::dvec4(+hweb + filletRadius, +hd - flangeThickness, 0, 1)); // TR elbow start
			c.points.push_back(placement * glm::dvec4(+hweb, +hd - flangeThickness - filletRadius, 0, 1)); // TR elbow end

			c.points.push_back(placement * glm::dvec4(+hweb, -hd + flangeThickness + filletRadius, 0, 1)); // BR elbow start
			c.points.push_back(placement * glm::dvec4(+hweb + filletRadius, -hd + flangeThickness, 0, 1)); // BR elbow end
		}
		else
		{
			c.points.push_back(placement * glm::dvec4(+hweb, +hd - flangeThickness, 0, 1)); // TR elbow
			c.points.push_back(placement * glm::dvec4(+hweb, -hd + flangeThickness, 0, 1)); // BR elbow
		}

		c.points.push_back(placement * glm::dvec4(+hw, -hd + flangeThickness, 0, 1)); // BR knee
		c.points.push_back(placement * glm::dvec4(+hw, -hd, 0, 1));					  // BR

		c.points.push_back(placement * glm::dvec4(-hw, -hd, 0, 1));					  // BL
		c.points.push_back(placement * glm::dvec4(-hw, -hd + flangeThickness, 0, 1)); // BL knee

		if (hasFillet)
		{
			// TODO: interpolate
			c.points.push_back(placement * glm::dvec4(-hweb - filletRadius, -hd + flangeThickness, 0, 1)); // BL elbow start
			c.points.push_back(placement * glm::dvec4(-hweb, -hd + flangeThickness + filletRadius, 0, 1)); // BL elbow end

			c.points.push_back(placement * glm::dvec4(-hweb, +hd - flangeThickness - filletRadius, 0, 1)); // TL elbow start
			c.points.push_back(placement * glm::dvec4(-hweb - filletRadius, +hd - flangeThickness, 0, 1)); // TL elbow end
		}
		else
		{
			c.points.push_back(placement * glm::dvec4(-hweb, -hd + flangeThickness, 0, 1)); // BL elbow
			c.points.push_back(placement * glm::dvec4(-hweb, +hd - flangeThickness, 0, 1)); // TL elbow
		}

		c.points.push_back(placement * glm::dvec4(-hw, +hd - flangeThickness, 0, 1)); // TL knee
		c.points.push_back(placement * glm::dvec4(-hw, +hd, 0, 1));					  // TL

		if (MatrixFlipsTriangles(placement))
		{
			c.Invert();
		}

		return c;
	}

	inline Curve GetUShapedCurve(double depth, double flangeWidth, double webThickness, double flangeThickness, [[maybe_unused]] double filletRadius, [[maybe_unused]] double edgeRadius, double flangeSlope, glm::dmat4 placement = glm::dmat4(1))
	{
		Curve c;

		double hd = depth / 2;
		double hw = flangeWidth / 2;
		//		double hweb = webThickness / 2;
		double slopeOffsetRight = flangeSlope * hw;
		double slopeOffsetLeft = flangeSlope * (hw - webThickness);
		// double flangeReferencePointY = hd - flangeThickness;

		// TODO: implement the radius

		c.points.push_back(placement * glm::dvec4(-hw, +hd, 0, 1));
		c.points.push_back(placement * glm::dvec4(+hw, +hd, 0, 1));

		c.points.push_back(placement * glm::dvec4(+hw, +hd - flangeThickness + slopeOffsetRight, 0, 1));

		c.points.push_back(placement * glm::dvec4(-hw + webThickness, +hd - flangeThickness, 0 - slopeOffsetLeft, 1));
		c.points.push_back(placement * glm::dvec4(-hw + webThickness, -hd + flangeThickness, 0 + slopeOffsetLeft, 1));

		c.points.push_back(placement * glm::dvec4(+hw, -hd + flangeThickness - slopeOffsetRight, 0, 1));

		c.points.push_back(placement * glm::dvec4(+hw, -hd, 0, 1));
		c.points.push_back(placement * glm::dvec4(-hw, -hd, 0, 1));

		c.points.push_back(placement * glm::dvec4(-hw, +hd, 0, 1));

		if (MatrixFlipsTriangles(placement))
		{
			c.Invert();
		}

		return c;
	}

	inline Curve GetLShapedCurve(double width, double depth, double thickness, bool hasFillet, [[maybe_unused]] double filletRadius, [[maybe_unused]] double edgeRadius, [[maybe_unused]] double legSlope, int numSegments = 12, glm::dmat4 placement = glm::dmat4(1))
	{
		Curve c;

		double hw = width / 2;
		double hd = depth / 2;

		c.points.push_back(placement * glm::dvec4(-hw, +hd, 0, 1));
		c.points.push_back(placement * glm::dvec4(-hw, -hd, 0, 1));
		c.points.push_back(placement * glm::dvec4(+hw, -hd, 0, 1));

		if (hasFillet)
		{
			double secondFilletRadius = filletRadius;
			if (thickness < filletRadius)
			{
				secondFilletRadius = thickness;
			}
			// TODO: Create interpolation and sloped lines
			glm::dvec4 cen1 = glm::dvec4(+hw - filletRadius, -hd + thickness - secondFilletRadius, 0, 1);
			glm::dmat3 placement1 = glm::dmat3(1);
			placement1[2][0] = cen1.x;
			placement1[2][1] = cen1.y;
			std::vector<glm::dvec3> round1 = (bimGeometry::GetEllipseCurve(filletRadius, secondFilletRadius, numSegments, placement1, 0, CONST_PI / 2)).points;
			for (size_t i = 0; i < round1.size(); i++)
			{
				c.Add(glm::dvec3(placement * glm::dvec4(round1[i], 1)));
			}

			glm::dvec4 cen2 = glm::dvec4(-hw + thickness + filletRadius, -hd + thickness + filletRadius, 0, 1);
			glm::dmat3 placement2 = glm::dmat3(1);
			placement2[2][0] = cen2.x;
			placement2[2][1] = cen2.y;
			std::vector<glm::dvec3> round2 = (bimGeometry::GetEllipseCurve(filletRadius, filletRadius, numSegments, placement2, 3 * CONST_PI / 2, CONST_PI)).points;
			for (size_t i = 0; i < round2.size(); i++)
			{
				c.Add(glm::dvec3(placement * glm::dvec4(round2[i], 1)));
			}

			glm::dvec4 cen3 = glm::dvec4(-hw + thickness - secondFilletRadius, hd - filletRadius, 0, 1);
			glm::dmat3 placement3 = glm::dmat3(1);
			placement3[2][0] = cen3.x;
			placement3[2][1] = cen3.y;
			std::vector<glm::dvec3> round3 = (bimGeometry::GetEllipseCurve(secondFilletRadius, filletRadius, numSegments, placement3, 0, CONST_PI / 2)).points;
			for (size_t i = 0; i < round3.size(); i++)
			{
				c.Add(glm::dvec3(placement * glm::dvec4(round3[i], 1)));
			}
		}
		else
		{
			c.points.push_back(placement * glm::dvec4(+hw, -hd + thickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hw + thickness, -hd + thickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hw + thickness, +hd, 0, 1));
		}

		c.points.push_back(placement * glm::dvec4(-hw, +hd, 0, 1));

		if (MatrixFlipsTriangles(placement))
		{
			c.Invert();
		}

		return c;
	}

	inline Curve GetTShapedCurve(double width, double depth, double webThickness, double flangeThickness, bool hasFillet, [[maybe_unused]] double filletRadius, [[maybe_unused]] double edgeRadius, [[maybe_unused]] double legSlope, glm::dmat4 placement = glm::dmat4(1))
	{
		Curve c;

		double hw = width / 2;
		double hd = depth / 2;
		double hweb = webThickness / 2;

		c.points.push_back(placement * glm::dvec4(hw, hd, 0, 1));

		if (hasFillet)
		{
			// TODO: Create interpolation and sloped lines
			c.points.push_back(placement * glm::dvec4(hw, hd - flangeThickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(hweb, hd - flangeThickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(hweb, -hd, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hweb, -hd, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hweb, hd - flangeThickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hw, hd - flangeThickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hw, hd, 0, 1));
		}
		else
		{
			c.points.push_back(placement * glm::dvec4(hw, hd - flangeThickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(hweb, hd - flangeThickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(hweb, -hd, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hweb, -hd, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hweb, hd - flangeThickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hw, hd - flangeThickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hw, hd, 0, 1));
		}

		c.points.push_back(placement * glm::dvec4(hw, hd, 0, 1));

		if (MatrixFlipsTriangles(placement))
		{
			c.Invert();
		}

		return c;
	}

	inline Curve GetCShapedCurve(double width, double depth, double girth, double thickness, bool hasFillet, [[maybe_unused]] double filletRadius, glm::dmat4 placement = glm::dmat4(1))
	{
		Curve c;

		double hw = width / 2;
		double hd = depth / 2;
		// double hweb = thickness / 2;

		c.points.push_back(placement * glm::dvec4(-hw, hd, 0, 1));
		c.points.push_back(placement * glm::dvec4(hw, hd, 0, 1));

		if (hasFillet)
		{
			// TODO: Create interpolation and sloped lines
		}
		else
		{
			c.points.push_back(placement * glm::dvec4(hw, hd - girth, 0, 1));
			c.points.push_back(placement * glm::dvec4(hw - thickness, hd - girth, 0, 1));
			c.points.push_back(placement * glm::dvec4(hw - thickness, hd - thickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hw + thickness, hd - thickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hw + thickness, -hd + thickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(hw - thickness, -hd + thickness, 0, 1));
			c.points.push_back(placement * glm::dvec4(hw - thickness, -hd + girth, 0, 1));
			c.points.push_back(placement * glm::dvec4(hw, -hd + girth, 0, 1));
			c.points.push_back(placement * glm::dvec4(hw, -hd, 0, 1));
			c.points.push_back(placement * glm::dvec4(-hw, -hd, 0, 1));
		}

		c.points.push_back(placement * glm::dvec4(-hw, hd, 0, 1));

		if (MatrixFlipsTriangles(placement))
		{
			c.Invert();
		}

		return c;
	}

	inline Curve GetZShapedCurve(double depth, double flangeWidth, double webThickness, double flangeThickness, [[maybe_unused]] double filletRadius, [[maybe_unused]] double edgeRadius, glm::dmat4 placement = glm::dmat4(1))
	{
		Curve c;
		double hw = flangeWidth / 2;
		double hd = depth / 2;
		double hweb = webThickness / 2;
		// double hfla = flangeThickness / 2;

		c.points.push_back(placement * glm::dvec4(-hw, hd, 0, 1));
		c.points.push_back(placement * glm::dvec4(hweb, hd, 0, 1));
		c.points.push_back(placement * glm::dvec4(hweb, -hd + flangeThickness, 0, 1));
		c.points.push_back(placement * glm::dvec4(hw, -hd + flangeThickness, 0, 1));
		c.points.push_back(placement * glm::dvec4(hw, -hd, 0, 1));
		c.points.push_back(placement * glm::dvec4(-hweb, -hd, 0, 1));
		c.points.push_back(placement * glm::dvec4(-hweb, hd - flangeThickness, 0, 1));
		c.points.push_back(placement * glm::dvec4(-hw, hd - flangeThickness, 0, 1));
		c.points.push_back(placement * glm::dvec4(-hw, hd, 0, 1));

		if (MatrixFlipsTriangles(placement))
		{
			c.Invert();
		}

		return c;
	}

	inline Curve GetTrapeziumCurve(double bottomXDim, double topXDim, double yDim, double topXOffset, glm::dmat4 placement = glm::dmat4(1))
	{
		double halfX = bottomXDim / 2;
		double halfY = yDim / 2;
		// can't use glm::dvec3 - a sample model fails
		glm::dvec2 bl = placement * glm::dvec4(-halfX, -halfY, 0, 1);
		glm::dvec2 br = placement * glm::dvec4(halfX, -halfY, 0, 1);

		glm::dvec2 tl = placement * glm::dvec4(-halfX + topXOffset, halfY, 0, 1);
		glm::dvec2 tr = placement * glm::dvec4(-halfX + topXOffset + topXDim, halfY, 0, 1);

		Curve c;
		c.Add(bl);
		c.Add(br);
		c.Add(tr);
		c.Add(tl);
		c.Add(bl);

		if (MatrixFlipsTriangles(placement))
		{
			c.Invert();
		}

		return c;
	}

	inline void SetEpsilons(double TOLERANCE_SCALAR_EQUALITY, double PLANE_REFIT_ITERATIONS, double BOOLEAN_UNION_THRESHOLD)
	{
		_TOLERANCE_SCALAR_EQUALITY = TOLERANCE_SCALAR_EQUALITY;
		if (PLANE_REFIT_ITERATIONS < 1)
		{
			PLANE_REFIT_ITERATIONS = 1;
		}
		_PLANE_REFIT_ITERATIONS = PLANE_REFIT_ITERATIONS;
		if (BOOLEAN_UNION_THRESHOLD < 1)
		{
			BOOLEAN_UNION_THRESHOLD = 1;
		}
		_BOOLEAN_UNION_THRESHOLD = BOOLEAN_UNION_THRESHOLD;
	}
}