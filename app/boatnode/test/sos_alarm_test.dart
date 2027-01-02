// Phones ring for an SOS from a phone and for one from a boat's box.
import 'package:boatnode/screens/sos_navigation_screen.dart';
import 'package:boatnode/services/sos_alarm.dart';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';

import 'support/world.dart';

Map<String, dynamic> call(
  String id, {
  String status = 'active',
  String origin = 'mesh',
  Duration age = Duration.zero,
  Duration? sent,
  String receiver = 'me',
}) {
  String at(Duration d) => DateTime.now().toUtc().subtract(d).toIso8601String();
  return {
    'id': id,
    'status': status,
    'origin': origin,
    'sender_id': 'owner',
    'receiver_id': receiver,
    'lat': 9.1,
    'long': 79.2,
    'created_at': at(age),
    'sent_at': sent == null ? null : at(sent),
  };
}

void main() {
  setUpAll(() => startWorld(stored: server.signIn('r1')));
  setUp(() {
    rings.clear();
    shown.clear();
    server.reset();
    gps.reset();
  });

  test("rings for the box's SOS button, once", () async {
    final alarm = SosAlarm();
    await alarm.update([call('a')]);
    await alarm.update([call('a')]);
    expect(rings, ['show a']);
    expect(shown.single['handle'], 'A boat calls for help!');
    expect(shown.single['extra'], containsPair('lat', 9.1));
  });

  test("still rings for a phone's SOS", () async {
    await SosAlarm().update([
      call('p', status: 'pending', origin: 'phone_direct'),
    ]);
    expect(rings, ['show p']);
    expect(shown.single['handle'], 'Someone nearby needs help!');
  });

  test(
    'stops when the boat cancels, when land closes it, when a phone takes it back',
    () async {
      for (final end in ['canceled', 'resolved', 'false_alarm']) {
        rings.clear();
        final alarm = SosAlarm();
        await alarm.update([call('a')]);
        await alarm.update([call('a', status: end)]);
        expect(rings, ['show a', 'end a'], reason: end);
      }
      rings.clear();
      final alarm = SosAlarm();
      await alarm.update([call('a')]);
      await alarm.update([]);
      expect(rings, ['show a', 'end a']);
    },
  );

  test('silent for closed and for old calls', () async {
    await SosAlarm().update([
      call('done', status: 'resolved'),
      call('old', age: const Duration(minutes: 70)),
    ]);
    expect(rings, isEmpty);
  });

  test(
    'a call a gateway brought late rings, and says when it was made',
    () async {
      await SosAlarm().update([call('late', sent: const Duration(hours: 3))]);
      expect(shown.single['handle'], 'A boat calls for help! Sent 3 h ago.');
    },
  );

  test("the owner's phone says it is their own boat", () async {
    await SosAlarm().update([call('own', receiver: 'owner')]);
    expect(shown.single['handle'], 'Your boat calls for help!');
  });

  testWidgets('a call without a position does not send anyone anywhere', (
    t,
  ) async {
    await t.pumpWidget(
      app(
        const SosNavigationScreen(
          targetSignal: {
            'id': 'a',
            'extra': {'lat': 0, 'long': 0, 'sender_id': 'owner'},
          },
        ),
      ),
    );
    await settle(t, 20);
    expect(find.text('This SOS came without a position.'), findsOneWidget);
    expect(find.textContaining('ARRIVED'), findsNothing);
    expect(find.text('0m'), findsNothing);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 10));
  });
}
