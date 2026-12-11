#include <spdlog/spdlog.h>
#include "representation/IfcGeometry.h"
#include "representation/geometry.h"
#include "nurbs.h"
#include "operations/geometryutils.h"
#include <tinynurbs/tinynurbs.h>
#include <CDT.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <functional>
#include <numeric>
#include <unordered_map>
#include <string>

namespace webifc::geometry{

	void Nurbs::fill_geometry(){
		if (!_initialized) {
			return;
		}
		auto uv_points {this->get_uv_points()};
		auto indices {get_triangulation_uv_points(uv_points)};

		// Subdivide the UV triangles where the surface bends away from them. An edge is split at its UV midpoint
		// while the surface point there is more than `tolerance` from the edge's 3D midpoint, at most
		// NURBS_MAX_SUBDIVISION times. The decision depends on the edge alone (its end points and how often it
		// was split), so two triangles sharing an edge always split it alike and the mesh has no cracks.
		// The previous fixed subdivision split every edge 3 times; flat or small faces now keep fewer triangles.
		const double tolerance = NURBS_CHORD_TOLERANCE / this->scaling;

		std::unordered_map<uint64_t, std::unordered_map<uint64_t, glm::dvec3>> cache;
		auto bits = [](double d) { uint64_t b; std::memcpy(&b, &d, sizeof(b)); return b; };
		auto evaluate = [&](uv_point_t const& p) -> glm::dvec3 const& {
			auto& row = cache[bits(p.x)];
			auto it = row.find(bits(p.y));
			if (it == row.end()) it = row.emplace(bits(p.y), tinynurbs::surfacePoint(*this->nurbs, p.x, p.y)).first;
			return it->second;
		};
		auto emit = [&](uv_point_t const& p0, uv_point_t const& p1, uv_point_t const& p2) {
			glm::dvec3 pt00 = evaluate(p0), pt01 = evaluate(p1), pt10 = evaluate(p2);
			// Positive UV winding follows dS/du x dS/dv, regardless of bound order.
			const auto u = p1 - p0, v = p2 - p0;
			if (u.x * v.y - u.y * v.x < 0) std::swap(pt01, pt10);
			geometry.AddFace(pt00, pt01, pt10);
		};
		auto needsSplit = [&](uv_point_t const& a, uv_point_t const& b, int level) {
			if (level >= NURBS_MAX_SUBDIVISION) return false;
			const glm::dvec3 mid = evaluate((a + b) * 0.5);
			return glm::distance(mid, (evaluate(a) + evaluate(b)) * 0.5) > tolerance;
		};
		// Triangle a, b, c with the subdivision levels of its edges ab, bc, ca
		std::function<void(uv_point_t, uv_point_t, uv_point_t, int, int, int)> subdivide =
			[&](uv_point_t a, uv_point_t b, uv_point_t c, int lab, int lbc, int lca) {
			bool sab = needsSplit(a, b, lab), sbc = needsSplit(b, c, lbc), sca = needsSplit(c, a, lca);
			const int count = sab + sbc + sca;
			if (count == 0)
			{
				emit(a, b, c);
				return;
			}
			// Rotate (a, b, c) -> (b, c, a) until ab is split and, with two split edges, bc is the other one
			for (int r = 0; r < 2 && !(sab && (count != 2 || sbc)); r++)
			{
				std::swap(a, b); std::swap(b, c);
				std::swap(lab, lbc); std::swap(lbc, lca);
				std::swap(sab, sbc); std::swap(sbc, sca);
			}
			const int inner = std::max({lab, lbc, lca}) + 1;
			const uv_point_t mab = (a + b) * 0.5;
			if (count == 1)
			{
				subdivide(a, mab, c, lab + 1, inner, lca);
				subdivide(mab, b, c, lab + 1, lbc, inner);
			}
			else if (count == 2)
			{
				const uv_point_t mbc = (b + c) * 0.5;
				subdivide(mab, b, mbc, lab + 1, lbc + 1, inner);
				subdivide(a, mab, mbc, lab + 1, inner, inner);
				subdivide(a, mbc, c, inner, lbc + 1, lca);
			}
			else
			{
				const uv_point_t mbc = (b + c) * 0.5, mca = (c + a) * 0.5;
				subdivide(a, mab, mca, lab + 1, inner, lca + 1);
				subdivide(mab, b, mbc, lab + 1, lbc + 1, inner);
				subdivide(mca, mbc, c, inner, lbc + 1, lca + 1);
				subdivide(mab, mbc, mca, inner, inner, inner);
			}
		};

		for (size_t i = 0; i < indices.size(); i += 3)
		{
			subdivide(uv_points[indices[i + 0]], uv_points[indices[i + 1]], uv_points[indices[i + 2]], 0, 0, 0);
		}
	}

	Nurbs::Nurbs(IfcGeometry& geometry, std::vector<IfcBound3D>const & bounds, IfcSurface const& surface, double const scaling)
		: geometry{geometry}, 
			bounds{bounds}, 
			bspline_surface{surface.BSplineSurface},
			num_u{this->bspline_surface.ControlPoints.size()},
			num_v{this->bspline_surface.ControlPoints.front().size()},
			scaling{scaling} {
			this->init();
	}
	
	void Nurbs::init() {
		// Check that the control point grid has sufficient dimensions.
		// We need at least (degree + 1) control points in each direction.
		if (this->num_u < static_cast<size_t>(this->bspline_surface.UDegree) + 1) {
			spdlog::error("Insufficient control point rows: num_u = {} but UDegree = {} requires at least {} rows",
				this->num_u, this->bspline_surface.UDegree, this->bspline_surface.UDegree + 1);
			return; // Or throw an exception.
		}
		if (this->num_v < static_cast<size_t>(this->bspline_surface.VDegree) + 1) {
			spdlog::error("Insufficient control point columns: num_v = {} but VDegree = {} requires at least {} columns",
				this->num_v, this->bspline_surface.VDegree, this->bspline_surface.VDegree + 1);
			return; // Or throw an exception.
		}

		// Validate degrees.
		if (this->bspline_surface.UDegree < 0 || this->bspline_surface.VDegree < 0) {
			spdlog::error("Invalid degree values: UDegree={}, VDegree={}",
				this->bspline_surface.UDegree, this->bspline_surface.VDegree);
			return;
		}

		// Validate control points count.
		size_t expectedCount = this->num_u * this->num_v;
		auto controlPoints = this->get_control_points();
		if (controlPoints.size() != expectedCount) {
			spdlog::error("Control points count mismatch: expected {}, got {}", expectedCount, controlPoints.size());
			return;
		}
		auto weights = this->get_weights();
		if (weights.size() != expectedCount) {
			spdlog::error("Weights count mismatch: expected {}, got {}", expectedCount, weights.size());
			return;
		}

		// Create the NURBS surface.
		this->nurbs = std::make_shared<tinynurbs::RationalSurface3d>(
			static_cast<int>(this->bspline_surface.UDegree),
			static_cast<int>(this->bspline_surface.VDegree),
			this->get_knots(this->bspline_surface.UKnots, this->bspline_surface.UMultiplicity),
			this->get_knots(this->bspline_surface.VKnots, this->bspline_surface.VMultiplicity),
			tinynurbs::array2<glm::dvec3>{this->num_u, this->num_v, controlPoints},
			tinynurbs::array2<double>{this->num_u, this->num_v, weights}
		);

		// Check that the knot vectors are large enough.
		if (this->nurbs->knots_u.size() < static_cast<size_t>(this->nurbs->degree_u + 1)) {
			spdlog::error("Invalid knots_u: size {} is less than degree_u+1 ({})",
				this->nurbs->knots_u.size(), this->nurbs->degree_u + 1);
			return;
		}
		if (this->nurbs->knots_v.size() < static_cast<size_t>(this->nurbs->degree_v + 1)) {
			spdlog::error("Invalid knots_v: size {} is less than degree_v+1 ({})",
				this->nurbs->knots_v.size(), this->nurbs->degree_v + 1);
			return;
		}

		// Helper lambda to check if a knot vector is monotonic increasing.
		auto check_monotonic = [](const std::vector<double>& knots, const std::string& name) -> bool {
			for (size_t i = 1; i < knots.size(); i++) {
				if (knots[i] < knots[i - 1]) {
					spdlog::error("{} is not monotonic increasing at index {} ({} < {})", name, i, knots[i], knots[i - 1]);
					return false;
				}
			}
			return true;
			};

		if (!check_monotonic(this->nurbs->knots_u, "knots_u")) return;
		if (!check_monotonic(this->nurbs->knots_v, "knots_v")) return;

		// Ensure that we have enough knots to set the range.
		if (this->nurbs->knots_u.size() <= this->nurbs->degree_u ||
			this->nurbs->knots_u.size() <= this->nurbs->degree_u + 1) {
			spdlog::error("Not enough knots in knots_u to determine range, size={}, degree_u={}",
				this->nurbs->knots_u.size(), this->nurbs->degree_u);
			return;
		}
		if (this->nurbs->knots_v.size() <= this->nurbs->degree_v ||
			this->nurbs->knots_v.size() <= this->nurbs->degree_v + 1) {
			spdlog::error("Not enough knots in knots_v to determine range, size={}, degree_v={}",
				this->nurbs->knots_v.size(), this->nurbs->degree_v);
			return;
		}
		this->range_knots_u = {
			this->nurbs->knots_u[this->nurbs->degree_u],
			this->nurbs->knots_u[this->nurbs->knots_u.size() - this->nurbs->degree_u - 1]
		};
		this->range_knots_v = {
			this->nurbs->knots_v[this->nurbs->degree_v],
			this->nurbs->knots_v[this->nurbs->knots_v.size() - this->nurbs->degree_v - 1]
		};

		// Compute sample surface points.
		this->ptc = tinynurbs::surfacePoint(*this->nurbs, EPS_TINY, EPS_TINY);
		this->pth = tinynurbs::surfacePoint(*this->nurbs, 1.0, EPS_TINY);
		this->ptv = tinynurbs::surfacePoint(*this->nurbs, EPS_TINY, 1.0);

		// Compute distances for further use.
		this->dh = glm::distance(ptc, pth);
		this->dv = glm::distance(ptc, ptv);
		this->pr = (dh + 1) / (dv + 1);
		if (std::isnan(this->pr) || std::isinf(this->pr)) {
			this->pr = 1.0;
		}

		// Scale error tolerances.
		this->minError /= this->scaling;
		this->maxError /= this->scaling;
		_initialized = true;
	}
	std::vector<double> Nurbs::get_weights() const{
		std::vector<double> result(this->num_u * this->num_v);
		std::fill(result.begin(), result.end(), 1.0);
		// The weights of a rational surface are read into WeightPoints, one row per row of control points
		// (ControlPoints[u][v]); the control points are flattened row by row, so weight [u][v] goes to u * num_v + v.
		auto const& rows {this->bspline_surface.WeightPoints.empty() ? this->bspline_surface.Weights : this->bspline_surface.WeightPoints};
		for (size_t u{0}; u < rows.size() && u < this->num_u; ++u)
			for (size_t v{0}; v < rows[u].size() && v < this->num_v; ++v)
			{
				result[u * this->num_v + v] = rows[u][v];
			}
		return result;
	}
	std::vector<double> Nurbs::get_knots(std::vector<double>const & bs_knots, std::vector<uint32_t> const & bs_mults) const{
		std::vector<double> result;
		auto knots_no_expanded {this->check_knots(bs_knots)}; 
		auto const num_srf_knots {std::accumulate(bs_mults.begin(), bs_mults.end(), 0.0)};
		result.reserve(num_srf_knots);
		for(size_t knot_i{0}; knot_i < bs_knots.size(); ++knot_i){
			auto const knot {knots_no_expanded[knot_i]};
			auto const knot_mult {bs_mults[knot_i]};
			for(size_t i{0}; i < knot_mult; ++i) result.push_back(knot);
		}
		return result;
	}
	std::vector<glm::dvec3> Nurbs::get_control_points() const{
		std::vector<glm::dvec3> result;
		size_t num_points{0};
		for(auto const& row : this->bspline_surface.ControlPoints) num_points += row.size();
		result.reserve(num_points);
		for(auto const& row : this->bspline_surface.ControlPoints)  std::copy(row.begin(), row.end(), std::back_inserter(result));
		return result;
	}
	Nurbs::uv_points_t Nurbs::get_uv_points() const{
		Nurbs::uv_points_t points;
		auto const& bound_points {this->bounds.front().curve.points};
		size_t num_points{bound_points.size()};
		points.resize(num_points);
		auto count{0};
		std::transform(bound_points.begin(), bound_points.end(), points.begin(), [&](auto const& point){
			++count;
			auto uv {this->inverse_evaluation(point)};
			return Nurbs::uv_point_t{uv.x, uv.y};				
		});
		std::sort(points.begin(), points.end(),[](auto const& left, auto const& right){
			  if (left[0] != right[0]) return left[0] < right[0];
        return left[1] < right[1];
		});
		auto last_it2 = std::unique(points.begin(), points.end(), [](auto const& a, auto const& b){
				double EPS{1E-5};
				return std::abs(a[0] - b[0]) < EPS && std::abs(a[1] - b[1]) < EPS;
		});
		points.erase(last_it2, points.end());
		std::sort(points.begin(), points.end(),[](auto const& left, auto const& right){
		  return left[1] < right[1];
		});
		return points;
	}
	auto Nurbs::get_approximation(glm::dvec3 const& pt, uv_point_t const& range_u, uv_point_t const& range_v) const{
		double fU{0.0};
		double fV{0.0};
    int const grid_size {10};
    auto min_distance = std::numeric_limits<double>::max();
		auto const portion_u {std::abs((range_u.y - range_u.x) / grid_size)};
		auto const portion_v {std::abs((range_v.y - range_v.x) / grid_size)};
		auto new_range_u {range_u};
		auto new_range_v {range_v};
		for (int i = 0; i < grid_size; ++i) {
				auto const step_u {portion_u * i};
				auto const u {range_u.x + step_u != 0.0 ? step_u : step_u + std::numeric_limits<double>::epsilon()};
        for (int j = 0; j < grid_size; ++j) {
					auto const step_v {portion_v * i};
					auto const v {range_v.x + step_v != 0.0 ? step_v : step_v + std::numeric_limits<double>::epsilon() };
					auto const pt_grid {tinynurbs::surfacePoint(*this->nurbs, u, v)};
					auto const dist {glm::distance(pt_grid, pt)};
					if (dist < min_distance) {
							min_distance = dist;
							fU = u;
							fV = v;
							new_range_u = {range_u.x + portion_u * i, range_u.x + portion_u * (i + 1) };
							new_range_v = {range_v.x + portion_v * i, range_v.x + portion_v * (i + 1) };
					}
        }
    }
		return std::tuple {min_distance, fU, fV, new_range_u, new_range_v};
	}	
	Nurbs::uv_point_t Nurbs::inverse_evaluation(glm::dvec3 const& pt) const
	{
		spdlog::debug("[BSplineInverseEvaluation({})]");
		uv_point_t uv;
		if (inverse_newton(pt, uv)) return uv;
		return inverse_method(pt);
	}
	// Parameters of the surface point closest to `pt`: the best point of a coarse grid over the knot range, refined
	// with Newton's method on |S(u, v) - pt|^2. Returns false (and the caller falls back to inverse_method) unless
	// the point found is within minError of `pt`.
	bool Nurbs::inverse_newton(glm::dvec3 const& pt, uv_point_t& uv) const
	{
		constexpr int grid {8};
		constexpr int maxIterations {30};
		const double spanU = range_knots_u.y - range_knots_u.x;
		const double spanV = range_knots_v.y - range_knots_v.x;
		if (!(spanU > 0) || !(spanV > 0)) return false;

		double u = range_knots_u.x, v = range_knots_v.x;
		double best = std::numeric_limits<double>::max();
		for (int i = 0; i <= grid; ++i)
		{
			for (int j = 0; j <= grid; ++j)
			{
				const double gu = range_knots_u.x + spanU * i / grid;
				const double gv = range_knots_v.x + spanV * j / grid;
				const double d = glm::distance(glm::dvec3(tinynurbs::surfacePoint(*this->nurbs, gu, gv)), pt);
				if (d < best)
				{
					best = d;
					u = gu;
					v = gv;
				}
			}
		}

		for (int it = 0; it < maxIterations; ++it)
		{
			const auto ders = tinynurbs::surfaceDerivatives(*this->nurbs, 2, u, v);
			const glm::dvec3 r = glm::dvec3(ders(0, 0)) - pt;
			const glm::dvec3 su = ders(1, 0), sv = ders(0, 1);
			const glm::dvec3 suu = ders(2, 0), suv = ders(1, 1), svv = ders(0, 2);
			const double gu = glm::dot(r, su), gv = glm::dot(r, sv);
			const double huu = glm::dot(su, su) + glm::dot(r, suu);
			const double huv = glm::dot(su, sv) + glm::dot(r, suv);
			const double hvv = glm::dot(sv, sv) + glm::dot(r, svv);
			const double det = huu * hvv - huv * huv;
			if (!(std::abs(det) > 0) || !std::isfinite(det)) break;
			const double du = -(hvv * gu - huv * gv) / det;
			const double dv = -(huu * gv - huv * gu) / det;
			const double nu = std::clamp(u + du, range_knots_u.x, range_knots_u.y);
			const double nv = std::clamp(v + dv, range_knots_v.x, range_knots_v.y);
			const bool small = std::abs(nu - u) <= 1e-12 * spanU && std::abs(nv - v) <= 1e-12 * spanV;
			u = nu;
			v = nv;
			if (small) break;
		}

		const double d = glm::distance(glm::dvec3(tinynurbs::surfacePoint(*this->nurbs, u, v)), pt);
		if (!(d <= this->minError)) return false;
		uv = {u, v};
		return true;
	}
	Nurbs::uv_point_t Nurbs::inverse_method(glm::dvec3 const& pt) const
	{
		spdlog::debug("[InverseMethod({})]");
		glm::highp_dvec3 pt00{};
		double fU {0.5};
		double fV {0.5};
		// auto [max_distance, fU, fV, new_range_u, new_range_v] {this->get_approximation(pt, this->range_knots_u, this->range_knots_v)};
		// if(max_distance <= maxError) return {fU, fV};
		// auto previous_distance{max_distance};
		// while(max_distance > maxError){
		// 	auto [next_max_distance, next_fU, next_fV, range_u, range_v] {this->get_approximation(pt, new_range_u, new_range_v)};
		// 	fU = next_fU;
		// 	fV = next_fV;
		// 	if(max_distance <= maxError) return {fU, fV};
		// 	if((previous_distance - next_max_distance) < 0.010) break;
		// 	previous_distance = next_max_distance;
		// 	new_range_u = range_u;
		// 	new_range_v = range_v;
		// 	max_distance = next_max_distance;
		// }
		
		size_t count{0};
		double divisor {100.0};
		auto max_distance = std::numeric_limits<double>::max();
		while (max_distance > maxError && divisor < 10000)
		{
			for (double r = 1; r < 5; r++)
			{
				int round = 0;
				auto mul_divisor {r * r * divisor};
				while (max_distance > minError && round < 3)
				{
					for (double i = 0; i < rotations; i++)
					{
						double rads = (i / rotations) * pi2;
						double incU = glm::sin(rads) / mul_divisor;
						double incV = glm::cos(rads) / mul_divisor;
						if (pr > 1) incV *= pr;
						else incU /= pr;
						while (true)
						{
							++count;
							// spdlog::debug("result: {} \t || {} \t || count: {} \t",fU, fV, count);
							double ffU = fU + incU;
							double ffV = fV + incV;
							if (ffU < range_knots_u.x)ffU = range_knots_u.y - (range_knots_u.x - ffU);
							else if (ffU > range_knots_u.y) ffU = range_knots_u.x + (ffU - range_knots_u.y);
							if (ffV < range_knots_v.x) ffV = range_knots_v.y - (range_knots_v.x - ffV);
							else if (ffV > range_knots_v.y) ffV = range_knots_v.x + (ffV - range_knots_v.y);
							pt00 = tinynurbs::surfacePoint(*this->nurbs, ffU, ffV);							
							auto const di {glm::distance(pt00, pt)};
							if (di < max_distance)
							{
								max_distance = di;
								fU = ffU;
								fV = ffV;
							}
							else
							{
								break;
							}
						}
					}
					round++;
				}
			}
			divisor *= 3;
		}
		return {fU, fV};
	}
	std::vector<uint32_t> Nurbs::get_triangulation_uv_points(Nurbs::uv_points_t const& uv_points) const{
		std::vector<uint32_t> result;
		if(uv_points.empty()) return result;
		auto const num_points {uv_points.size()};
		CDT::Triangulation<double> triangulator{};
		std::vector<CDT::V2d<double>> points;
		points.resize(num_points);
		std::transform(uv_points.begin(), uv_points.end(), points.begin(), [](auto const& uv_point){
			return CDT::V2d<double>{uv_point.x, uv_point.y};
		});

		try
		{
			triangulator.insertVertices(points);
			triangulator.eraseSuperTriangle();
			result.reserve(triangulator.triangles.size() * 3);
			for(auto const& triangle : triangulator.triangles){
				auto const & vertice0_id{triangle.vertices[0]};
				auto const & vertice1_id{triangle.vertices[1]};
				auto const & vertice2_id{triangle.vertices[2]};
				auto const& vertice0 {glm::dvec2{uv_points[vertice0_id][0], uv_points[vertice0_id][1]}};
				auto const& vertice1 {glm::dvec2{uv_points[vertice1_id][0], uv_points[vertice1_id][1]}};
				auto const& vertice2 {glm::dvec2{uv_points[vertice2_id][0], uv_points[vertice2_id][1]}};
				auto const area{areaOfTriangle(vertice0, vertice1, vertice2)};
				constexpr double EPS {1E-2};
				constexpr double EPS2 {EPS*EPS};
				if(area < EPS2)
					continue;
				result.emplace_back(std::move(vertice0_id));
				result.emplace_back(std::move(vertice1_id));
				result.emplace_back(std::move(vertice2_id));
			}
		}
		catch(...){ return {};}
		return result;
	}
	std::vector<double> Nurbs::get_zscores(std::vector<double> const& knots) const{
		std::vector<double> result(knots.size());
		double mean = std::accumulate(knots.begin(), knots.end(), 0.0) / knots.size();
		double sq_sum = std::inner_product(knots.begin(), knots.end(), knots.begin(), 0.0);
		double stdev = std::sqrt(sq_sum / knots.size() - mean * mean);
		for (size_t i = 0; i < knots.size(); ++i) {
				result[i] = (knots[i] - mean) / stdev;
		}
		return result;
	}
	std::vector<double> Nurbs::check_knots(std::vector<double> const& knots) const{
		std::vector<double> result(knots.size());
		auto const num_knots {knots.size()};
		if(num_knots == 2){
			result[0] = 0.0;
			result[1] = 1.0;
			return result;
		}
		auto threshold {3.0};
		auto zscores {get_zscores(knots)};
		for(size_t i{0}; i < num_knots; ++i){
			if(std::abs(zscores[i]) > threshold){
				if(i == 0)									result[i] = knots[i+1];
				else if (i == num_knots -1)	result[i] = knots[i-1];
				else 												result[i] = (knots[i-1]+knots[i+1]) / 2.0;
			}
			else result[i] = knots[i]; 
		}
		return result;
	}
}