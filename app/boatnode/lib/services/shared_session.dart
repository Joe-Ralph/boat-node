import 'dart:convert';

import 'package:boatnode/constants.dart';
import 'package:boatnode/services/log_service.dart';
import 'package:http/http.dart' as http;
import 'package:shared_preferences/shared_preferences.dart';
import 'package:supabase_flutter/supabase_flutter.dart';

/// Keeps the app and its background service on one sign-in.
///
/// Both run their own Supabase client, and each renews the sign-in every hour. A renewal key works once, so a
/// client that slept through a few of the other's renewals would come back with a used key, and the server then
/// ends the sign-in for both. This client reads the stored sign-in before each renewal, and goes on from there
/// when the other side has renewed it meanwhile.
class SharedSessionClient extends http.BaseClient {
  SharedSessionClient([http.Client? inner]) : _inner = inner ?? http.Client();

  final http.Client _inner;

  /// The key supabase_flutter stores the sign-in under.
  static final String storageKey =
      'sb-${Uri.parse(Constants.supabaseUrl).host.split('.').first}-auth-token';

  /// The stored sign-in as it is now, whichever side wrote it. Null when signed out.
  static Future<Session?> stored() async {
    final prefs = await SharedPreferences.getInstance();
    await prefs.reload();
    final text = prefs.getString(storageKey);
    if (text == null) return null;
    try {
      return Session.fromJson(jsonDecode(text) as Map<String, dynamic>);
    } catch (e) {
      LogService.e('Could not read the stored sign-in', e);
      return null;
    }
  }

  @override
  Future<http.StreamedResponse> send(http.BaseRequest request) async {
    if (!_isRenewal(request)) return _inner.send(request);

    final Session? now;
    final String? key;
    try {
      now = await stored();
      final body = jsonDecode((request as http.Request).body);
      key = (body as Map<String, dynamic>)['refresh_token'] as String?;
    } catch (e) {
      LogService.w('Renewing without a look at the stored sign-in', e);
      return _inner.send(request);
    }
    // Logged out on the other side: don't renew it back to life.
    if (now == null) {
      return _answer(request, 400, {
        'error_code': 'session_not_found',
        'msg': 'Signed out on this phone',
      });
    }
    if (now.refreshToken == null || now.refreshToken == key) {
      return _inner.send(request);
    }
    if (!now.isExpired) {
      LogService.d('The other side has renewed the sign-in already');
      return _answer(request, 200, now.toJson());
    }
    final renewal = http.Request(request.method, request.url)
      ..headers.addAll(request.headers)
      ..body = jsonEncode({'refresh_token': now.refreshToken});
    return _inner.send(renewal);
  }

  static http.StreamedResponse _answer(
    http.BaseRequest request,
    int status,
    Map<String, dynamic> body,
  ) {
    final bytes = utf8.encode(jsonEncode(body));
    return http.StreamedResponse(
      Stream.value(bytes),
      status,
      contentLength: bytes.length,
      request: request,
      headers: const {'content-type': 'application/json; charset=utf-8'},
    );
  }

  static bool _isRenewal(http.BaseRequest r) =>
      r is http.Request &&
      r.url.path.endsWith('/auth/v1/token') &&
      r.url.queryParameters['grant_type'] == 'refresh_token';

  @override
  void close() => _inner.close();
}
