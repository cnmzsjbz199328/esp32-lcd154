#include "racer_track.h"

#include <assert.h>
#include <cmath>

namespace racer {
namespace {

float positive_mod(float value, float modulus)
{
    float result = std::fmod(value, modulus);
    if (result < 0.0f) result += modulus;
    return result;
}

}  // namespace

RacerTrack::RacerTrack()
    : _current_elevation(0.0f), _segment_write_index(0)
{
    reset();
}

void RacerTrack::reset()
{
    _current_elevation = 0.0f;
    _segment_write_index = 0;

    // Fourteen fixed stretches, matching the reference Racer's 290 segments.
    add_stretch(20, 0.0f, 0.0f);
    add_stretch(24, 0.004f, 8.0f);
    add_stretch(10, 0.0f, 0.0f);
    add_stretch(24, 0.008f, -8.0f);
    add_stretch(18, 0.0f, 0.0f);
    add_stretch(28, -0.004f, -6.0f);
    add_stretch(12, 0.0f, 0.0f);
    add_stretch(28, -0.010f, 6.0f);
    add_stretch(20, 0.0f, 0.0f);
    add_stretch(24, 0.005f, 12.0f);
    add_stretch(12, 0.0f, 0.0f);
    add_stretch(24, -0.008f, -12.0f);
    add_stretch(26, 0.0f, 0.0f);
    add_stretch(20, 0.0f, 0.0f);
    assert(_segment_write_index == kSegmentCount);

    rebuild_map();
}

void RacerTrack::add_stretch(size_t count, float curve, float elevation_step)
{
    for (size_t i = 0; i < count; ++i) {
        assert(_segment_write_index < kSegmentCount);
        _segments[_segment_write_index].curve = curve;
        _segments[_segment_write_index].y = _current_elevation;
        ++_segment_write_index;
        _current_elevation += elevation_step;
    }
}

float RacerTrack::wrap_distance(float distance) const
{
    return positive_mod(distance, kTrackLength);
}

const TrackSegment& RacerTrack::segment(size_t index) const
{
    return _segments[index % kSegmentCount];
}

const TrackSegment& RacerTrack::segment_at_distance(float distance) const
{
    const size_t index = static_cast<size_t>(wrap_distance(distance) / kSegmentLength);
    return segment(index);
}

float RacerTrack::height_at_distance(float distance) const
{
    const float wrapped = wrap_distance(distance);
    const size_t index = static_cast<size_t>(wrapped / kSegmentLength);
    const float fraction = (wrapped - static_cast<float>(index) * kSegmentLength) /
                           kSegmentLength;
    const TrackSegment& current = segment(index);
    const TrackSegment& next = segment(index + 1);
    return current.y + (next.y - current.y) * fraction;
}

float RacerTrack::forward_distance(float from, float to) const
{
    return wrap_distance(to - from);
}

void RacerTrack::rebuild_map()
{
    float raw_x[kMapPointCount] = {};
    float raw_y[kMapPointCount] = {};
    float x = 0.0f;
    float y = 0.0f;
    float heading = 0.0f;

    for (size_t point = 0; point < kMapPointCount; ++point) {
        raw_x[point] = x;
        raw_y[point] = y;
        const size_t start = (point * kSegmentCount) / kMapPointCount;
        const size_t end = ((point + 1) * kSegmentCount) / kMapPointCount;
        for (size_t i = start; i < end; ++i) {
            heading += _segments[i].curve * 0.45f;
            x += std::cos(heading);
            y += std::sin(heading);
        }
    }

    float min_x = raw_x[0];
    float max_x = raw_x[0];
    float min_y = raw_y[0];
    float max_y = raw_y[0];
    for (size_t i = 1; i < kMapPointCount; ++i) {
        if (raw_x[i] < min_x) min_x = raw_x[i];
        if (raw_x[i] > max_x) max_x = raw_x[i];
        if (raw_y[i] < min_y) min_y = raw_y[i];
        if (raw_y[i] > max_y) max_y = raw_y[i];
    }

    const float span_x = max_x - min_x > 0.001f ? max_x - min_x : 1.0f;
    const float span_y = max_y - min_y > 0.001f ? max_y - min_y : 1.0f;
    const float scale = span_x > span_y ? span_x : span_y;
    const float center_x = (min_x + max_x) * 0.5f;
    const float center_y = (min_y + max_y) * 0.5f;
    for (size_t i = 0; i < kMapPointCount; ++i) {
        _map[i].x = (raw_x[i] - center_x) / scale;
        _map[i].y = (raw_y[i] - center_y) / scale;
    }
}

const MapPoint& RacerTrack::map_point(size_t index) const
{
    return _map[index % kMapPointCount];
}

size_t RacerTrack::map_point_for_distance(float distance) const
{
    const size_t segment_index = static_cast<size_t>(wrap_distance(distance) /
                                                      kSegmentLength);
    return (segment_index * kMapPointCount) / kSegmentCount;
}

}  // namespace racer
