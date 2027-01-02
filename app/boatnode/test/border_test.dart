// No border alarm until the official line is in.
import 'package:boatnode/services/geofence_service.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';

void main() {
  test('no alarm in harbour, nor anywhere on the old rough line', () {
    for (final p in const [
      LatLng(9.2876, 79.3129), // Rameswaram
      LatLng(10.2780, 79.8250), // Kodiyakarai
      LatLng(9.5, 79.5),
      LatLng(13.0, 80.6),
    ]) {
      expect(GeofenceService.isNearBorder(p), GeofenceService.hasBorder);
    }
    expect(GeofenceService.hasBorder, isFalse);
  });
}
