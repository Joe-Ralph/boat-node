// A stand-in for the phone and the server, so that the app's own code can run in a test.
import 'dart:convert';
import 'dart:io';

import 'package:boatnode/l10n/app_localizations.dart';
import 'package:boatnode/services/shared_session.dart';
import 'package:boatnode/theme/app_theme.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_localizations/flutter_localizations.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:geolocator/geolocator.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:supabase_flutter/supabase_flutter.dart' hide Session;

const me = '11111111-2222-3333-4444-555555555555';

/// The server: the SOS table, sign-ins, and what was asked of it.
class FakeServer {
  final List<Map<String, dynamic>> signals = [];
  final List<String> asked = [];

  /// Whose phones a broadcast reaches.
  List<String> near = ['neighbour-1', 'neighbour-2'];
  bool online = true;

  /// The next answer to a broadcast or a cancel gets lost after the server has done the work.
  bool loseAnswer = false;
  bool failCount = false;

  /// The renewal keys given out so far. Only the last two work, as on Supabase.
  final List<String> keys = ['r1'];
  Duration tokenLife = const Duration(hours: 1);
  int _ids = 0;

  void reset() {
    signals.clear();
    asked.clear();
    near = ['neighbour-1', 'neighbour-2'];
    online = true;
    loseAnswer = false;
    failCount = false;
    keys
      ..clear()
      ..add('r1');
  }

  int count(String what) => asked.where((a) => a.contains(what)).length;

  Map<String, dynamic> signIn(String key, {Duration? life}) {
    String b(Object o) =>
        base64Url.encode(utf8.encode(jsonEncode(o))).replaceAll('=', '');
    final end =
        DateTime.now().add(life ?? tokenLife).millisecondsSinceEpoch ~/ 1000;
    return {
      'access_token':
          '${b({'alg': 'HS256'})}.${b({'sub': me, 'exp': end, 'k': key})}.x',
      'expires_in': 3600,
      'refresh_token': key,
      'token_type': 'bearer',
      'user': {
        'id': me,
        'aud': 'authenticated',
        'role': 'authenticated',
        'email': 'crew@example.com',
        'app_metadata': {},
        'user_metadata': {},
        'created_at': '2026-01-01T00:00:00Z',
      },
    };
  }

  Future<http.Response> handle(http.Request r) async {
    if (!online) throw const SocketException('Failed host lookup: server');
    final path = r.url.path;
    asked.add('${r.method} $path ${r.body}');
    http.Response json(Object? o, [int status = 200]) => http.Response(
      jsonEncode(o),
      status,
      request: r,
      headers: {'content-type': 'application/json'},
    );
    if (path.endsWith('/auth/v1/token')) {
      final key = (jsonDecode(r.body) as Map)['refresh_token'] as String;
      final at = keys.indexOf(key);
      if (at < 0 || at < keys.length - 2) {
        return json({
          'error_code': 'refresh_token_already_used',
          'msg': 'Invalid Refresh Token: Already Used',
        }, 400);
      }
      if (at == keys.length - 1) keys.add('r${keys.length + 1}');
      return json(signIn(keys.last));
    }
    if (path.endsWith('/rpc/broadcast_sos')) {
      for (final who in near) {
        signals.add({
          'id': 'call-${++_ids}',
          'sender_id': me,
          'receiver_id': who,
          'status': 'pending',
          'origin': 'phone_direct',
          'created_at': DateTime.now().toUtc().toIso8601String(),
        });
      }
      if (_lost()) throw const SocketException('Connection reset by peer');
      return http.Response('', 204, request: r);
    }
    if (path.endsWith('/rpc/cancel_sos')) {
      signals.removeWhere((s) => s['sender_id'] == me && s['origin'] != 'mesh');
      if (_lost()) throw const SocketException('Connection reset by peer');
      return http.Response('', 204, request: r);
    }
    if (path.endsWith('/sos_signals')) {
      if (failCount) return json({'message': 'busy'}, 503);
      final sender = r.url.queryParameters['sender_id']?.substring(3);
      return json(signals.where((s) => s['sender_id'] == sender).toList());
    }
    return json([]);
  }

  bool _lost() {
    final lost = loseAnswer;
    loseAnswer = false;
    return lost;
  }
}

class FakeGps extends GeolocatorPlatform {
  bool on = true;
  LocationPermission allowed = LocationPermission.whileInUse;
  Position? last;

  /// Null: the fix never comes.
  Position? fix = at(10.75, 79.95);

  void reset() {
    on = true;
    allowed = LocationPermission.whileInUse;
    last = null;
    fix = at(10.75, 79.95);
  }

  static Position at(double lat, double lon, {Duration age = Duration.zero}) =>
      Position(
        latitude: lat,
        longitude: lon,
        timestamp: DateTime.now().subtract(age),
        accuracy: 5,
        altitude: 0,
        altitudeAccuracy: 0,
        heading: 0,
        headingAccuracy: 0,
        speed: 0,
        speedAccuracy: 0,
      );

  @override
  Future<bool> isLocationServiceEnabled() async => on;
  @override
  Future<LocationPermission> checkPermission() async => allowed;
  @override
  Future<LocationPermission> requestPermission() async => allowed;
  @override
  Future<Position?> getLastKnownPosition({
    bool forceLocationManager = false,
  }) async => last;
  @override
  Future<Position> getCurrentPosition({LocationSettings? locationSettings}) =>
      fix == null ? Future.any([]) : Future.value(fix);
  @override
  Stream<ServiceStatus> getServiceStatusStream() => const Stream.empty();
  @override
  Stream<Position> getPositionStream({LocationSettings? locationSettings}) =>
      const Stream.empty();
}

final server = FakeServer();
final gps = FakeGps();

/// What the call screen was asked to do: "show" and "end" with the call's id, and the details of each call shown.
final List<String> rings = [];
final List<Map<dynamic, dynamic>> shown = [];

/// Starts the app's Supabase client with [stored] as the sign-in on the phone.
Future<void> startWorld({Map<String, dynamic>? stored}) async {
  final binding = TestWidgetsFlutterBinding.ensureInitialized();
  GeolocatorPlatform.instance = gps;
  final messenger = binding.defaultBinaryMessenger;
  messenger.setMockMethodCallHandler(
    const MethodChannel('flutter_callkit_incoming'),
    (call) async {
      final args = call.arguments;
      if (call.method == 'showCallkitIncoming') {
        rings.add('show ${args['id']}');
        shown.add(args as Map);
      }
      if (call.method == 'endCall') rings.add('end ${args['id']}');
      if (call.method == 'activeCalls') return [];
      return null;
    },
  );
  for (final channel in [
    'dexterous.com/flutter/local_notifications',
    'id.flutter/background_service/android/method',
    'id.flutter/background_service/ios/method',
  ]) {
    messenger.setMockMethodCallHandler(
      MethodChannel(channel),
      (_) async => true,
    );
  }
  for (final channel in [
    'flutter_callkit_incoming_events',
    'hemanthraj/flutter_compass',
  ]) {
    messenger.setMockStreamHandler(
      EventChannel(channel),
      MockStreamHandler.inline(onListen: (_, _) {}),
    );
  }
  messenger.setMockMessageHandler(
    'dev.flutter.pigeon.wakelock_plus_platform_interface.WakelockPlusApi.toggle',
    (_) async => const StandardMessageCodec().encodeMessage([null]),
  );
  SharedPreferences.setMockInitialValues({
    if (stored != null) SharedSessionClient.storageKey: jsonEncode(stored),
  });
  await Supabase.initialize(
    url:
        'http://127.0.0.1:9', // nobody is there: a test never talks to the real server
    anonKey: 'k',
    debug: false,
    httpClient: SharedSessionClient(MockClient(server.handle)),
    authOptions: FlutterAuthClientOptions(
      localStorage: SharedPreferencesLocalStorage(
        persistSessionKey: SharedSessionClient.storageKey,
      ),
      detectSessionInUri: false,
    ),
  );
}

Widget app(Widget home, {String lang = 'en'}) {
  rootBundle.clear();
  return MaterialApp(
    theme: appTheme,
    locale: Locale(lang),
    localizationsDelegates: const [
      AppLocalizations.delegate,
      GlobalMaterialLocalizations.delegate,
      GlobalWidgetsLocalizations.delegate,
      GlobalCupertinoLocalizations.delegate,
    ],
    supportedLocales: const [
      Locale('en'),
      Locale('ta'),
      Locale('ml'),
      Locale('hi'),
    ],
    home: home,
  );
}

/// Lets the app work for a moment: real work first, then the test's clock.
Future<void> settle(WidgetTester t, [int times = 8]) async {
  for (var i = 0; i < times; i++) {
    await t.runAsync(
      () => Future<void>.delayed(const Duration(milliseconds: 15)),
    );
    await t.pump(const Duration(milliseconds: 50));
  }
}
