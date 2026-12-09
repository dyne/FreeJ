#include <geo_path.h>

#include <algorithm>
#include <cmath>

namespace {

using Point = GeoPath::Point;
using Segment = GeoPath::Segment;

constexpr double cubic_tolerance = 1.0 / 16.0;
constexpr unsigned max_cubic_depth = 24;

struct Cubic {
  Point start;
  Point control1;
  Point control2;
  Point end;
};

Point interpolate(Point from, Point to, double t) {
  return {std::lerp(from.x, to.x, t), std::lerp(from.y, to.y, t)};
}

double distance(Point from, Point to) {
  return std::hypot(to.x - from.x, to.y - from.y);
}

bool append_segment(std::vector<Segment> &segments, Point from, Point to,
                    std::size_t limit, double start_distance = 0.0) {
  const double start = segments.empty() ? start_distance : segments.back().end_distance;
  const double end = start + distance(from, to);
  if (end == start)
    return true;
  if (segments.size() == limit)
    return false;
  segments.push_back({from, to, end});
  return true;
}

bool flatten_cubic(std::vector<Segment> &segments, const Cubic &cubic,
                   std::size_t limit, double start_distance, unsigned depth = 0) {
  const auto [start, control1, control2, end] = cubic;
  const double chord = distance(start, end);
  const double polygon = distance(start, control1) + distance(control1, control2) +
                         distance(control2, end);
  // Bound both the deviation from the chord and the sum of the length
  // errors across this cubic's leaves, including cusps and retracing.
  if (distance(control1, interpolate(start, end, 1.0 / 3.0)) <= cubic_tolerance &&
      distance(control2, interpolate(start, end, 2.0 / 3.0)) <= cubic_tolerance &&
      polygon - chord <= std::ldexp(cubic_tolerance, -static_cast<int>(depth)))
    return append_segment(segments, start, end, limit, start_distance);
  if (depth == max_cubic_depth)
    return false;

  const Point left = interpolate(start, control1, 0.5);
  const Point middle = interpolate(control1, control2, 0.5);
  const Point right = interpolate(control2, end, 0.5);
  const Point left_control = interpolate(left, middle, 0.5);
  const Point right_control = interpolate(middle, right, 0.5);
  const Point midpoint = interpolate(left_control, right_control, 0.5);
  return flatten_cubic(segments, {start, left, left_control, midpoint},
                       limit, start_distance, depth + 1) &&
         flatten_cubic(segments, {midpoint, right_control, right, end},
                       limit, start_distance, depth + 1);
}

} // namespace

void GeoPath::move_to(Point point) {
  current_ = anchor_ = point;
  starts_contour_ = true;
}

bool GeoPath::line_to(Point point) {
  const auto first = segments_.size();
  if (!current_ || !append_segment(segments_, *current_, point, max_segments))
    return false;
  if (segments_.size() != first) {
    segments_.back().starts_contour = starts_contour_;
    starts_contour_ = false;
  }
  current_ = point;
  return true;
}

bool GeoPath::cubic_to(Point control1, Point control2, Point end) {
  if (!current_)
    return false;
  // Keep the existing path intact if this curve exceeds the segment budget.
  std::vector<Segment> curve;
  const double start_distance = length();
  if (!flatten_cubic(curve, {*current_, control1, control2, end},
                     max_segments - segments_.size(), start_distance))
    return false;
  if (!curve.empty()) {
    curve.front().starts_contour = starts_contour_;
    segments_.insert(segments_.end(), curve.begin(), curve.end());
    starts_contour_ = false;
  }
  current_ = end;
  return true;
}

bool GeoPath::close() {
  if (!current_)
    return true;
  if (!line_to(anchor_))
    return false;
  if (!starts_contour_)
    segments_.back().closes_contour = true;
  starts_contour_ = true;
  return true;
}

GeoPath::Sample GeoPath::sample(double progress) const {
  if (progress == 0.0)
    return {0, segments_.front().from};

  const double total = length();
  // Keep an exact normalized break on the preceding segment. Multiplying
  // progress back into distance can round it past a disjoint contour break.
  const auto tip = std::lower_bound(segments_.begin(), segments_.end(), progress,
                                    [total](const Segment &segment, double p) {
                                      return segment.end_distance / total < p;
                                    });
  const double end = tip->end_distance / total;
  const double start = tip == segments_.begin() ? 0.0 : (tip - 1)->end_distance / total;
  const Point point = progress == end ? tip->to :
    interpolate(tip->from, tip->to, (progress - start) / (end - start));
  return {static_cast<std::size_t>(tip - segments_.begin()), point};
}

std::optional<Point> GeoPath::point_at(double progress) const {
  if (segments_.empty())
    return current_;
  return sample(progress).point;
}

std::optional<Point> GeoPath::tangent_at(double progress) const {
  if (segments_.empty()) return {};
  const auto &segment = segments_[sample(progress).segment];
  const double dx = segment.to.x - segment.from.x;
  const double dy = segment.to.y - segment.from.y;
  const double length = std::hypot(dx, dy);
  return Point{dx / length, dy / length};
}

std::optional<GeoPath> GeoPath::trim(double start, double end, double phase) const {
  if (!std::isfinite(start) || !std::isfinite(end) || !std::isfinite(phase))
    return {};
  start = std::clamp(start, 0.0, 1.0);
  end = std::clamp(end, 0.0, 1.0);
  if (end < start) std::swap(start, end);
  const double span = end - start;
  if (span == 1) return *this;
  GeoPath result;
  if (span == 0 || segments_.empty()) return result;

  const auto wrap = [](double n) { return n - std::floor(n); };
  const double first = wrap(start + std::fmod(phase, 1.0));
  const double last = first + span;
  const double total = length();
  const auto append_interval = [&](double low, double high, bool join_seam) {
    auto begin = sample(low).segment;
    auto end = sample(high).segment;
    bool complete_contour = false;
    bool first_segment = true;
    for (auto i = begin; i <= end; ++i) {
      const auto &segment = segments_[i];
      const double from = i ? segments_[i - 1].end_distance / total : 0;
      const double to = segment.end_distance / total;
      const double u = std::max(low, from), v = std::min(high, to);
      if (u >= v) continue;
      const auto a = u == from ? segment.from : interpolate(segment.from, segment.to, (u - from) / (to - from));
      const auto b = v == to ? segment.to : interpolate(segment.from, segment.to, (v - from) / (to - from));
      if ((first_segment || segment.starts_contour) && !(first_segment && join_seam)) {
        result.move_to(a);
        complete_contour = segment.starts_contour && u == from;
      }
      first_segment = false;
      if (!result.line_to(b)) return false;
      if (segment.closes_contour && complete_contour && v == to && !result.close()) return false;
    }
    return true;
  };

  if (!append_interval(first, std::min(last, 1.0), false)) return {};
  if (last > 1.0) {
    // At a single closed contour's seam the head and tail are one stroke.
    const bool joins = segments_.back().closes_contour &&
        std::none_of(segments_.begin() + 1, segments_.end(), [](const auto &s) { return s.starts_contour; });
    if (!append_interval(0, last - 1, joins)) return {};
  }
  return result;
}

bool GeoPath::prefix_fits(Sample tip, Point offset) const {
  const auto fits = [offset](Point point) {
    const double x = point.x + offset.x;
    const double y = point.y + offset.y;
    return x >= min_coordinate && x <= max_coordinate &&
           y >= min_coordinate && y <= max_coordinate;
  };
  for (std::size_t i = 0; i <= tip.segment; ++i)
    if (!fits(segments_[i].from) || !fits(i == tip.segment ? tip.point : segments_[i].to))
      return false;
  return true;
}
