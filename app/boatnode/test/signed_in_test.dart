// People stay signed in past the first hour, also without internet, and with the background service beside the app.
import 'dart:convert';

import 'package:boatnode/models/session.dart' as app;
import 'package:boatnode/services/auth_service.dart';
import 'package:boatnode/services/session_service.dart';
import 'package:boatnode/services/shared_session.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:http/testing.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:supabase_flutter/supabase_flutter.dart';

import 'support/world.dart';

GoTrueClient side() => GoTrueClient(
  url: 'http://127.0.0.1:9/auth/v1',
  headers: const {},
  autoRefreshToken: true,
  httpClient: SharedSessionClient(MockClient(server.handle)),
  asyncStorage: null,
);

const over = Duration(minutes: -5);

/// As supabase_flutter does after each renewal.
Future<void> store(GoTrueClient c) async {
  final prefs = await SharedPreferences.getInstance();
  await prefs.setString(
    SharedSessionClient.storageKey,
    jsonEncode(c.currentSession!.toJson()),
  );
}

void main() {
  setUp(server.reset);

  test(
    'the sign-in of two hours ago, without internet, still counts',
    () async {
      server.online = false;
      await startWorld(stored: server.signIn('r1', life: over));
      await SessionService.saveSession(
        app.Session(
          token: 't',
          userId: me,
          displayName: 'Crew',
          expiresAt: DateTime.now().subtract(const Duration(hours: 1)),
        ),
      );
      await Future<void>.delayed(const Duration(milliseconds: 300));
      expect(AuthService.isSignedIn, isTrue);
      expect(SessionService.currentSession?.displayName, 'Crew');

      // Back in reach: the next request renews it.
      server.online = true;
      await Supabase.instance.client.rpc('cancel_sos');
      expect(Supabase.instance.client.auth.currentSession!.isExpired, isFalse);
      expect(AuthService.isSignedIn, isTrue);
    },
  );

  test('one side sleeps through three renewals by the other', () async {
    final first = server.signIn('r1', life: over);
    SharedPreferences.setMockInitialValues({
      SharedSessionClient.storageKey: jsonEncode(first),
    });
    server.tokenLife = over; // so that each renewal is due at once
    final asleep = side();
    final awake = side();
    await asleep.setInitialSession(jsonEncode(first));
    await awake.setInitialSession(jsonEncode(first));
    for (var i = 0; i < 3; i++) {
      await awake.refreshSession();
      await store(awake);
    }
    expect(server.keys.last, 'r4');
    server.tokenLife = const Duration(hours: 1);
    await asleep.refreshSession();
    expect(asleep.currentSession!.refreshToken, 'r5');
    expect(asleep.currentSession!.isExpired, isFalse);

    // And the other way round, when the stored one is still good: no renewal at all.
    await store(asleep);
    final asked = server.asked.length;
    await awake.refreshSession();
    expect(awake.currentSession!.refreshToken, 'r5');
    expect(server.asked, hasLength(asked));
  });

  test('without the shared sign-in, the server ends it', () async {
    server.keys.addAll(['r2', 'r3', 'r4']);
    final alone = GoTrueClient(
      url: 'http://127.0.0.1:9/auth/v1',
      headers: const {},
      httpClient: MockClient(server.handle),
    );
    await alone.setInitialSession(jsonEncode(server.signIn('r1', life: over)));
    await expectLater(alone.refreshSession(), throwsA(isA<AuthException>()));
    expect(alone.currentSession, isNull);
  });

  test(
    'after a logout the other side does not bring the sign-in back',
    () async {
      SharedPreferences.setMockInitialValues({});
      final other = side();
      await other.setInitialSession(
        jsonEncode(server.signIn('r1', life: over)),
      );
      await expectLater(other.refreshSession(), throwsA(isA<AuthException>()));
      expect(other.currentSession, isNull);
      expect(server.count('token'), 0);
    },
  );
}
