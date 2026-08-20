#pragma once

#include <stddef.h>

#include "racer_types.h"

namespace racer {

struct TrackSegment {
    float curve;
    float y;
};

class RacerTrack {
public:
    RacerTrack();

    void reset();

    const TrackSegment& segment(size_t index) const;
    const TrackSegment& segment_at_distance(float distance) const;
    float height_at_distance(float distance) const;
    float forward_distance(float from, float to) const;
    float wrap_distance(float distance) const;

    size_t size() const { return kSegmentCount; }
    float length() const { return kTrackLength; }

    const MapPoint& map_point(size_t index) const;
    size_t map_point_count() const { return kMapPointCount; }
    size_t map_point_for_distance(float distance) const;

private:
    TrackSegment _segments[kSegmentCount];
    MapPoint _map[kMapPointCount];
    float _current_elevation;
    size_t _segment_write_index;

    void add_stretch(size_t count, float curve, float elevation_step);
    void rebuild_map();
};

}  // namespace racer
