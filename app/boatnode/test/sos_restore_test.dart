// An SOS outlives the app.
import 'dart:convert';

import 'package:boatnode/services/sos_service.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'support/world.dart';

final sos = SosService.instance;

Future<void> saved({
  required bool wanted,
  required String server,
  int phones = 0,
  Duration age = const Duration(minutes: 5),
  String user = me,
}) async {
  final prefs = await SharedPreferences.getInstance();
  final at = DateTime.now().subtract(age).toIso8601String();
  await prefs.setString(
    'sos_call',
    jsonEncode({
      'user': user,
      'wanted': wanted,
      'server': server,
      'phones': phones,
      'startedAt': at,
      'sentAt': phones > 0 ? at : null,
    }),
  );
}

Future<void> moment() =>
    Future<void>.delayed(const Duration(milliseconds: 200));

void main() {
  setUpAll(() => startWorld(stored: server.signIn('r1')));
  setUp(() {
    server.reset();
    gps.reset();
  });
  tearDown(() => sos.clear());

  test('a sent SOS is still on', () async {
    await saved(
      wanted: true,
      server: 'hasCall',
      phones: 3,
      age: const Duration(hours: 5),
    );
    await sos.restore();
    await moment();
    expect(sos.phase, SosPhase.sent);
    expect(sos.phones, 3);
    expect(server.count('broadcast_sos'), 0);
  });

  test('an unsent one of a few minutes ago goes on', () async {
    await saved(wanted: true, server: 'nothing');
    await sos.restore();
    await moment();
    expect(sos.phase, SosPhase.sent);
  });

  test('an unsent one of an hour ago does not start up again', () async {
    await saved(wanted: true, server: 'nothing', age: const Duration(hours: 1));
    await sos.restore();
    await moment();
    expect(sos.isOn, isFalse);
    expect(server.count('broadcast_sos'), 0);
  });

  test('a cancel that was not through goes on', () async {
    await saved(wanted: false, server: 'hasCall', phones: 2);
    await sos.restore();
    await moment();
    expect(server.count('cancel_sos'), 1);
    expect(sos.isOn, isFalse);
  });

  test("someone else's SOS is not taken over", () async {
    await saved(wanted: true, server: 'hasCall', phones: 2, user: 'other');
    await sos.restore();
    await moment();
    expect(sos.isOn, isFalse);
    expect(server.count('cancel_sos'), 0);
  });
}
