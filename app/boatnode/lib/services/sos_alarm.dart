import 'package:boatnode/services/log_service.dart';
import 'package:flutter_callkit_incoming/entities/entities.dart';
import 'package:flutter_callkit_incoming/flutter_callkit_incoming.dart';

/// Rings this phone for SOS calls that the server has addressed to its user, and stops when a call is over.
class SosAlarm {
  /// A call waiting for help: 'pending' when a phone made it, 'active' when a boat's box did.
  static const Set<String> waiting = {'pending', 'active'};

  /// A call that has ended, whoever ended it.
  static const Set<String> ended = {'canceled', 'resolved', 'false_alarm'};

  /// Older calls don't ring, e.g. after the phone was off. It counts from when the call reached land.
  static const Duration oldest = Duration(minutes: 60);

  final Set<String> _rung = {};

  /// Takes all calls addressed to this user, as they stand now.
  Future<void> update(List<Map<String, dynamic>> signals) async {
    final stillWaiting = {
      for (final s in signals)
        if (waiting.contains(s['status'])) s['id'].toString(),
    };
    for (final id in _rung.difference(stillWaiting)) {
      _rung.remove(id);
      await _stop(id);
    }
    for (final signal in signals) {
      final id = signal['id'].toString();
      if (!stillWaiting.contains(id) || _rung.contains(id)) continue;
      _rung.add(id);
      if (_age(signal['created_at']) > oldest) {
        LogService.i('SOS alarm: $id is too old to ring');
        continue;
      }
      await _ring(signal);
    }
  }

  static Duration _age(Object? since) {
    final at = DateTime.tryParse(since?.toString() ?? '');
    return at == null ? Duration.zero : DateTime.now().difference(at);
  }

  /// What the call screen says under "SOS ALERT".
  static String text(Map<String, dynamic> signal) {
    final fromBox = signal['origin'] == 'mesh';
    final own = fromBox && signal['sender_id'] == signal['receiver_id'];
    final who = own
        ? 'Your boat calls for help!'
        : fromBox
        ? 'A boat calls for help!'
        : 'Someone nearby needs help!';
    // A box out of reach of land can bring a call in hours late.
    final late = _age(signal['sent_at']);
    if (late < const Duration(minutes: 10)) return who;
    final ago = late.inMinutes < 60
        ? '${late.inMinutes} min'
        : '${late.inHours} h';
    return '$who Sent $ago ago.';
  }

  Future<void> _stop(String id) async {
    try {
      await FlutterCallkitIncoming.endCall(id);
    } catch (e) {
      LogService.e('SOS alarm: could not stop $id', e);
    }
  }

  Future<void> _ring(Map<String, dynamic> signal) async {
    final params = CallKitParams(
      id: signal['id'].toString(),
      nameCaller: 'SOS ALERT',
      appName: 'BoatNode',
      handle: text(signal),
      type: 0, // Audio Call
      duration: 30000,
      textAccept: 'View Location',
      textDecline: 'Ignore',
      missedCallNotification: const NotificationParams(
        showNotification: true,
        isShowCallback: true,
        subtitle: 'Missed SOS Alert',
        callbackText: 'Call back',
      ),
      // What the SOS screen needs when the call is answered.
      extra: <String, dynamic>{
        'lat': signal['lat'],
        'long': signal['long'],
        'sender_id': signal['sender_id'],
      },
      android: const AndroidParams(
        isCustomNotification: true,
        isShowLogo: false,
        ringtonePath: 'system_ringtone_default',
        backgroundColor: '#D50000', // Red for SOS
        backgroundUrl: 'assets/test.png',
        actionColor: '#4CAF50',
        incomingCallNotificationChannelName: "SOS Alerts",
        missedCallNotificationChannelName: "Missed SOS",
      ),
      ios: const IOSParams(
        iconName: 'CallKitLogo',
        handleType: 'generic',
        supportsVideo: true,
        maximumCallGroups: 2,
        maximumCallsPerCallGroup: 1,
        audioSessionMode: 'default',
        audioSessionActive: true,
        audioSessionPreferredSampleRate: 44100.0,
        audioSessionPreferredIOBufferDuration: 0.005,
        supportsDTMF: true,
        supportsHolding: true,
        supportsGrouping: false,
        supportsUngrouping: false,
        ringtonePath: 'system_ringtone_default',
      ),
    );
    try {
      await FlutterCallkitIncoming.showCallkitIncoming(params);
      LogService.i('SOS alarm: ringing for ${signal['id']}');
    } catch (e) {
      _rung.remove(signal['id'].toString()); // the next update tries again
      LogService.e('SOS alarm: could not ring', e);
    }
  }
}
