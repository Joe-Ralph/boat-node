import 'package:latlong2/latlong.dart';

class GeofenceService {
  /// The maritime boundary, point by point along the line. Empty until the official coordinates are in, and
  /// while it is empty the app gives no border alarm and draws no line. The rough line that stood here ran past
  /// harbours on the coast and missed most of the real boundary.
  ///
  /// Before putting points in: take them from the official source, name it here, and check the alarm at
  /// Rameswaram harbour (no alarm) and at each point of the line (alarm).
  static const List<LatLng> borderPoints = [];

  static bool get hasBorder => borderPoints.length > 1;

  static const double alertThresholdMeters = 5000.0; // 5 km

  /// Returns true if the point is within [threshold] meters of the border.
  static bool isNearBorder(
    LatLng point, {
    double threshold = alertThresholdMeters,
  }) {
    if (!hasBorder) return false;
    final distance = getDistanceToBorder(point);
    return distance < threshold;
  }

  /// Calculates the minimum distance in meters from [point] to the border polyline.
  static double getDistanceToBorder(LatLng point) {
    double minDistance = double.infinity;
    final Distance distanceCalculator = const Distance();

    for (int i = 0; i < borderPoints.length - 1; i++) {
      final p1 = borderPoints[i];
      final p2 = borderPoints[i + 1];

      final dist = _distanceToSegment(point, p1, p2, distanceCalculator);
      if (dist < minDistance) {
        minDistance = dist;
      }
    }
    return minDistance;
  }

  // Helper to calculate distance from point P to segment AB
  static double _distanceToSegment(
    LatLng p,
    LatLng a,
    LatLng b,
    Distance distanceCalculator,
  ) {
    // Project P onto the line defined by A and B
    // We can approximate this by checking distance to A, B, and intermediate points
    // or using a proper geometric projection.
    // For simplicity and performance with latlong2, we can check distance to the line segment.

    // Simple implementation: check distance to A and B.
    // For a more accurate "distance to line", we need vector math.
    // Let's implement a basic vector projection approximation.

    // Convert to simple x/y for projection (valid for small distances, less accurate for large)
    // But since we are dealing with lat/lon, let's stick to a simpler approach:
    // Check distance to A, B, and the midpoint. If we need high precision, we recurse.
    // Or just use the library if it has one (latlong2 doesn't have explicit point-to-segment).

    // Let's use a simplified cross-track distance approximation logic or just min distance to vertices for MVP
    // if the segments are short enough. Our segments are long (~100km), so we need projection.

    // Implementation of cross-track distance is complex on sphere.
    // Let's use a sampling approach: check 10 points along the segment.
    double minD = double.infinity;
    const int steps = 10;
    for (int i = 0; i <= steps; i++) {
      final t = i / steps;
      final lat = a.latitude + (b.latitude - a.latitude) * t;
      final lng = a.longitude + (b.longitude - a.longitude) * t;
      final sample = LatLng(lat, lng);
      final d = distanceCalculator.as(LengthUnit.Meter, p, sample);
      if (d < minD) minD = d;
    }
    return minD;
  }
}
