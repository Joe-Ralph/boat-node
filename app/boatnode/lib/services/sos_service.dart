import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:boatnode/services/hardware_service.dart';
import 'package:boatnode/services/log_service.dart';
import 'package:boatnode/services/session_service.dart';
import 'package:flutter/foundation.dart';
import 'package:geolocator/geolocator.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:supabase_flutter/supabase_flutter.dart';

enum SosPhase {
  idle,

  /// Not sent yet. The app goes on trying until it is, or until the person cancels.
  trying,

  /// The server took it, but the app doesn't know yet whether any phone is near enough to get it.
  checking,

  /// The server has written a call for at least one phone.
  sent,

  /// The person cancelled, and the server may still be ringing phones.
  cancelling,
}

/// Why an SOS isn't out yet. Each has a text in lib/l10n under `sosWhy_<name>`.
enum SosProblem {
  noInternet,
  noPosition,
  locationOff,
  locationNotAllowed,
  signedOut,
  noPhoneNear,
  server,
}

/// The phone's own SOS. It lives outside the SOS screen, so leaving the screen or closing the app neither
/// ends a call nor hides it, and it only says "sent" when the server has a call for at least one phone.
class SosService extends ChangeNotifier {
  SosService._();
  static final SosService instance = SosService._();

  static const String _key = 'sos_call';
  static const Duration _requestTimeout = Duration(seconds: 20);
  static const Duration _fixTimeout = Duration(seconds: 20);

  /// A last known position this new is sent without waiting for a fresh one.
  static const Duration _freshFix = Duration(minutes: 2);

  /// Without a fresh position, one up to this old is better than none.
  static const Duration _oldestFix = Duration(minutes: 30);

  /// An unsent call from before the app closed is only taken up again this soon.
  static const Duration _resumeUnsent = Duration(minutes: 30);

  bool _wanted = false;
  bool _running = false;

  /// What the server may hold: nothing, perhaps something (an answer got lost), or a call.
  _Server _server = _Server.nothing;
  SosProblem? _problem;
  int _phones = 0;
  DateTime? _startedAt;
  DateTime? _sentAt;
  bool _hasPosition = false;
  String? _userId;

  /// Calls of this person's that were there before this one. Null: not known.
  Set<String>? _earlier;
  Completer<void> _changed = Completer<void>();

  SosPhase get phase {
    if (_wanted) {
      if (_phones > 0) return SosPhase.sent;
      return _server == _Server.hasCall ? SosPhase.checking : SosPhase.trying;
    }
    return _server == _Server.nothing ? SosPhase.idle : SosPhase.cancelling;
  }

  bool get isOn => phase != SosPhase.idle;

  /// Why the last try failed. Null while the first try is under way.
  SosProblem? get problem => _problem;
  int get phones => _phones;
  DateTime? get sentAt => _sentAt;
  bool get hasPosition => _hasPosition;

  /// For the SOS screen as it opens: notes which calls are there already, so that sending needn't wait for it.
  Future<void> prepare() => isOn ? Future.value() : _noteEarlier();

  /// Calls for help, and keeps trying until the server has it. Also takes back a cancel that isn't through yet.
  Future<void> start() async {
    if (_wanted) return;
    if (_server == _Server.nothing) _reset();
    _wanted = true;
    _problem = null;
    _startedAt ??= DateTime.now();
    _userId = _signedInAs;
    await _changedState();
    unawaited(_run());
  }

  /// Ends the call. It stays [SosPhase.cancelling] until the server confirms it.
  Future<void> cancel() async {
    if (!_wanted) return;
    _wanted = false;
    _problem = null;
    await _changedState();
    unawaited(_run());
  }

  /// Takes up the call that was on when the app was last closed.
  Future<void> restore() async {
    if (_wanted || isOn) return;
    final prefs = await SharedPreferences.getInstance();
    final text = prefs.getString(_key);
    if (text == null) return;
    try {
      final saved = jsonDecode(text) as Map<String, dynamic>;
      final me = _signedInAs;
      if (me != null && saved['user'] != null && saved['user'] != me) {
        await prefs.remove(_key);
        return;
      }
      _userId = saved['user'] as String?;
      _wanted = saved['wanted'] as bool;
      _server = _Server.values.byName(saved['server'] as String);
      _phones = saved['phones'] as int;
      _startedAt = DateTime.parse(saved['startedAt'] as String);
      _sentAt = DateTime.tryParse(saved['sentAt'] as String? ?? '');
      _hasPosition = _server != _Server.nothing;
      final late = DateTime.now().difference(_startedAt!) > _resumeUnsent;
      if (_wanted && _phones == 0 && late) _wanted = false;
    } catch (e) {
      LogService.e('SOS: could not read the saved call', e);
      _reset();
      await prefs.remove(_key);
      return;
    }
    await _changedState();
    if (isOn) unawaited(_run());
  }

  Future<void> _run() async {
    _wake();
    if (_running) return;
    _running = true;
    try {
      while (true) {
        if (_wanted) {
          if (_phones > 0) break;
          final wait = await _trySend();
          if (!_wanted || _phones > 0) continue;
          await _pause(wait);
        } else {
          if (_server == _Server.nothing) break;
          final gone = await _tryCancel();
          if (gone) {
            _server = _Server.nothing;
            _phones = 0;
            _sentAt = null;
            await _changedState();
            continue;
          }
          if (!_wanted) await _pause(const Duration(seconds: 10));
        }
      }
    } finally {
      _running = false;
    }
    if (!isOn) {
      _reset();
      await _changedState();
    }
  }

  /// One try. Returns how long to wait before the next.
  Future<Duration> _trySend() async {
    const soon = Duration(seconds: 5);
    if (_signedInAs == null) return _fail(SosProblem.signedOut, soon);

    // An answer got lost, or the count did: look before sending again, so that nobody's phone rings twice.
    if (_server != _Server.nothing) {
      final sent = await _countSent();
      if (sent == null) return _fail(SosProblem.noInternet, soon);
      if (sent > 0) return _isSent(sent);
      _server = _Server.nothing;
      _problem ??= SosProblem.noPhoneNear;
      await _changedState();
    }

    if (_earlier == null) unawaited(_noteEarlier());

    final position = await Future.any<Object?>([
      _findPosition(),
      _changed.future,
    ]);
    if (!_wanted) return Duration.zero;
    if (position is SosProblem) {
      _hasPosition = false;
      return _fail(position, const Duration(seconds: 3));
    }
    if (position is! ({double lat, double lon})) return Duration.zero;
    _hasPosition = true;
    _server = _Server.maybe;
    await _changedState();

    try {
      await Supabase.instance.client
          .rpc(
            'broadcast_sos',
            params: {'p_lat': position.lat, 'p_long': position.lon},
          )
          .timeout(_requestTimeout);
    } catch (e) {
      LogService.e('SOS: not sent', e);
      if (_neverLeft(e)) _server = _Server.nothing;
      return _fail(_whatFailed(e), soon);
    }

    _server = _Server.hasCall;
    _problem = null;
    await _changedState();
    final sent = await _countSent();
    if (sent == null) return soon;
    if (sent > 0) return _isSent(sent);
    _server = _Server.nothing;
    // Boats move, so ask again now and then.
    return _fail(SosProblem.noPhoneNear, const Duration(seconds: 30));
  }

  Future<Duration> _isSent(int phones) async {
    _server = _Server.hasCall;
    _phones = phones;
    _sentAt = DateTime.now();
    _problem = null;
    LogService.i('SOS: sent to $phones');
    await _changedState();
    return Duration.zero;
  }

  Future<Duration> _fail(SosProblem problem, Duration wait) async {
    _problem = problem;
    await _changedState();
    return wait;
  }

  Future<bool> _tryCancel() async {
    try {
      if (_signedInAs == null) {
        _problem = SosProblem.signedOut;
        await _changedState();
        return false;
      }
      await Supabase.instance.client.rpc('cancel_sos').timeout(_requestTimeout);
      LogService.i('SOS: cancelled');
      return true;
    } catch (e) {
      LogService.e('SOS: cancel not through', e);
      _problem = _whatFailed(e);
      await _changedState();
      return false;
    }
  }

  Future<void> _noteEarlier() async {
    final calls = await _myCalls();
    if (_server == _Server.nothing && calls != null) {
      _earlier = {for (final c in calls) c['id'].toString()};
    }
  }

  /// How many phones this call went to. Null: couldn't ask.
  Future<int?> _countSent() async {
    final calls = await _myCalls();
    if (calls == null) return null;
    final earlier = _earlier;
    final since = (_startedAt ?? DateTime.now()).subtract(
      const Duration(minutes: 10),
    );
    return calls.where((c) {
      if (earlier != null) return !earlier.contains(c['id'].toString());
      final at = DateTime.tryParse(c['created_at']?.toString() ?? '');
      return at == null || at.isAfter(since);
    }).length;
  }

  /// The calls the server holds from this phone's user. A box's SOS carries the same sender, so it is left out.
  Future<List<Map<String, dynamic>>?> _myCalls() async {
    final me = _signedInAs;
    if (me == null) return null;
    try {
      final rows = await Supabase.instance.client
          .from('sos_signals')
          .select()
          .eq('sender_id', me)
          .timeout(_requestTimeout);
      return rows.where((r) => r['origin'] != 'mesh').toList();
    } catch (e) {
      LogService.w('SOS: could not read back the calls', e);
      return null;
    }
  }

  /// A position, or the [SosProblem] that stands in the way.
  static Future<Object> _findPosition() async {
    SosProblem problem = SosProblem.noPosition;
    Position? last;
    try {
      if (!await Geolocator.isLocationServiceEnabled()) {
        problem = SosProblem.locationOff;
      } else {
        var allowed = await Geolocator.checkPermission();
        if (allowed == LocationPermission.denied) {
          allowed = await Geolocator.requestPermission();
        }
        if (allowed == LocationPermission.denied ||
            allowed == LocationPermission.deniedForever) {
          problem = SosProblem.locationNotAllowed;
        } else {
          last = await _lastKnown();
          if (last != null && _age(last) <= _freshFix) return _spot(last);
          // The plugin's own time limit doesn't cover every way a fix can hang.
          final fix = await Geolocator.getCurrentPosition(
            timeLimit: _fixTimeout,
          ).timeout(_fixTimeout + const Duration(seconds: 2));
          return _spot(fix);
        }
      }
    } catch (e) {
      LogService.w('SOS: no position from the phone', e);
    }
    final box = await _boxPosition();
    if (box != null) return box;
    if (last != null && _age(last) <= _oldestFix) return _spot(last);
    return problem;
  }

  static Future<Position?> _lastKnown() async {
    try {
      return await Geolocator.getLastKnownPosition();
    } catch (_) {
      return null;
    }
  }

  static Future<({double lat, double lon})?> _boxPosition() async {
    if (!SessionService.isPaired) return null;
    try {
      final fix = (await HardwareService.getBoatStatus('sos')).lastFix;
      final lat = (fix['lat'] as num?)?.toDouble() ?? 0;
      final lon = (fix['lng'] as num?)?.toDouble() ?? 0;
      return lat == 0 && lon == 0 ? null : (lat: lat, lon: lon);
    } catch (_) {
      return null;
    }
  }

  static Duration _age(Position p) => DateTime.now().difference(p.timestamp);
  static ({double lat, double lon}) _spot(Position p) =>
      (lat: p.latitude, lon: p.longitude);

  static String? get _signedInAs {
    try {
      return Supabase.instance.client.auth.currentUser?.id;
    } catch (_) {
      return null; // Supabase isn't started
    }
  }

  /// True when the request can't have reached the server.
  static bool _neverLeft(Object e) {
    if (e is AuthException) return true;
    // A database error undoes the call. A gateway's 5xx says nothing about it.
    if (e is PostgrestException) {
      return e.code != null && !RegExp(r'^5\d\d$').hasMatch(e.code!);
    }
    if (e is! SocketException) return false;
    final text = e.toString().toLowerCase();
    return text.contains('failed host lookup') ||
        text.contains('refused') ||
        text.contains('unreachable') ||
        text.contains('no route to host');
  }

  static SosProblem _whatFailed(Object e) {
    if (e is AuthRetryableFetchException) return SosProblem.noInternet;
    if (e is AuthException) return SosProblem.signedOut;
    if (e is PostgrestException) return SosProblem.server;
    return SosProblem.noInternet;
  }

  Future<void> _pause(Duration wait) =>
      Future.any([Future<void>.delayed(wait), _changed.future]);

  void _wake() {
    if (!_changed.isCompleted) _changed.complete();
    _changed = Completer<void>();
  }

  void _reset() {
    _server = _Server.nothing;
    _problem = null;
    _phones = 0;
    _startedAt = null;
    _sentAt = null;
    _hasPosition = false;
    _userId = null;
  }

  Future<void> _changedState() async {
    notifyListeners();
    final prefs = await SharedPreferences.getInstance();
    if (!isOn) {
      await prefs.remove(_key);
      return;
    }
    await prefs.setString(
      _key,
      jsonEncode({
        'user': _userId,
        'wanted': _wanted,
        'server': _server.name,
        'phones': _phones,
        'startedAt': (_startedAt ?? DateTime.now()).toIso8601String(),
        'sentAt': _sentAt?.toIso8601String(),
      }),
    );
  }

  /// Forgets everything, as after a fresh install. For tests.
  @visibleForTesting
  Future<void> clear() async {
    _wanted = false;
    _reset();
    _wake();
    await _changedState();
  }
}

enum _Server { nothing, maybe, hasCall }
