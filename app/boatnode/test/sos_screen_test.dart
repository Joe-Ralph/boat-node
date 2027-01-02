// The SOS screen says "sent" only when the server has a call for at least one phone.
import 'package:boatnode/screens/rescue_screen.dart';
import 'package:boatnode/services/sos_service.dart';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:geolocator/geolocator.dart';
import 'package:slide_to_confirm/slide_to_confirm.dart';

import 'support/world.dart';

final sos = SosService.instance;

Future<void> open(WidgetTester t, {String lang = 'en'}) async {
  await t.pumpWidget(app(const Home(), lang: lang));
  await settle(t);
  await t.tap(find.text('open'));
  await settle(t, 12);
}

class Home extends StatelessWidget {
  const Home({super.key});
  @override
  Widget build(BuildContext context) => Scaffold(
    body: TextButton(
      onPressed: () => Navigator.push(
        context,
        MaterialPageRoute(builder: (_) => const RescueScreen()),
      ),
      child: const Text('open'),
    ),
  );
}

/// Slides the one slider on the screen: sends when no SOS is on, cancels when one is.
Future<void> slide(WidgetTester t) async {
  final knob = find.descendant(
    of: find.byType(ConfirmationSlider),
    matching: find.byType(GestureDetector),
  );
  await t.timedDrag(knob, const Offset(600, 0), const Duration(seconds: 1));
  await settle(t);
}

void main() {
  setUpAll(() => startWorld(stored: server.signIn('r1')));
  setUp(() {
    server.reset();
    gps.reset();
  });

  /// Runs [body], then ends the SOS and leaves no timer behind.
  void sosTest(String name, Future<void> Function(WidgetTester t) body) {
    testWidgets(name, (t) async {
      t.view.devicePixelRatio = 2;
      t.view.physicalSize = const Size(720, 1600);
      addTearDown(t.view.reset);
      await body(t);
      await t.pumpWidget(const SizedBox());
      await t.runAsync(sos.clear);
      await t.pump(const Duration(minutes: 2));
      await settle(t);
    });
  }

  sosTest('sent: says so, with how many', (t) async {
    await open(t);
    expect(find.text('SLIDE TO SEND SOS'), findsOneWidget);
    expect(find.textContaining('SOS SENT'), findsNothing);
    await slide(t);
    expect(sos.phase, SosPhase.sent);
    expect(find.text('SOS SENT'), findsOneWidget);
    expect(find.textContaining('Sent to 2 people near you'), findsOneWidget);
    expect(server.count('broadcast_sos'), 1);
  });

  sosTest('no internet: not sent, then sent by itself when it is back', (
    t,
  ) async {
    server.online = false;
    await open(t);
    await slide(t);
    expect(find.text('SOS NOT SENT YET'), findsOneWidget);
    expect(find.textContaining('No internet.'), findsOneWidget);
    expect(find.textContaining('hold its SOS button'), findsOneWidget);
    await t.pump(const Duration(minutes: 1));
    await settle(t);
    expect(find.text('SOS SENT'), findsNothing);

    server.online = true;
    await t.pump(const Duration(seconds: 6));
    await settle(t);
    expect(find.text('SOS SENT'), findsOneWidget);
    expect(server.count('broadcast_sos'), 1);
  });

  sosTest('no position: says why, never that it is sent', (t) async {
    gps.fix = null;
    await open(t);
    await slide(t);
    expect(find.text('SENDING SOS'), findsOneWidget);
    expect(find.text('Finding where you are.'), findsOneWidget);
    await t.pump(const Duration(seconds: 25));
    await settle(t);
    expect(find.text('SOS NOT SENT YET'), findsOneWidget);
    expect(find.textContaining("can't find its position"), findsOneWidget);
    expect(server.count('broadcast_sos'), 0);

    gps.fix = FakeGps.at(10.75, 79.95);
    await t.pump(const Duration(seconds: 25));
    await settle(t);
    expect(find.text('SOS SENT'), findsOneWidget);
  });

  sosTest('no fix, but a position from 20 minutes ago: sends that one', (
    t,
  ) async {
    gps.fix = null;
    gps.last = FakeGps.at(10.5, 79.9, age: const Duration(minutes: 20));
    await open(t);
    await slide(t);
    await t.pump(const Duration(seconds: 25));
    await settle(t);
    expect(sos.phase, SosPhase.sent);
    expect(server.asked.join(), contains('"p_lat":10.5'));
  });

  sosTest('a position from 2 hours ago is not sent', (t) async {
    gps.fix = null;
    gps.last = FakeGps.at(10.5, 79.9, age: const Duration(hours: 2));
    await open(t);
    await slide(t);
    await t.pump(const Duration(seconds: 25));
    await settle(t);
    expect(sos.problem, SosProblem.noPosition);
    expect(server.count('broadcast_sos'), 0);
  });

  sosTest('location off, and not allowed: says what to do', (t) async {
    gps.on = false;
    await open(t);
    await slide(t);
    expect(find.textContaining('Location is off'), findsOneWidget);
    gps
      ..on = true
      ..allowed = LocationPermission.deniedForever;
    await t.pump(const Duration(seconds: 4));
    await settle(t);
    expect(find.textContaining('may not use your location'), findsOneWidget);
  });

  sosTest('nobody near: not called sent, and asks again', (t) async {
    server.near = [];
    await open(t);
    await slide(t);
    expect(find.text('SOS NOT SENT YET'), findsOneWidget);
    expect(find.textContaining("No other boat's phone"), findsOneWidget);
    server.near = ['neighbour-1'];
    await t.pump(const Duration(seconds: 31));
    await settle(t);
    expect(find.textContaining('Sent to 1 person near you'), findsOneWidget);
  });

  sosTest('a lost answer: looks first, so no phone rings twice', (t) async {
    server.loseAnswer = true;
    await open(t);
    await slide(t);
    expect(find.text('SOS SENT'), findsNothing);
    await t.pump(const Duration(seconds: 6));
    await settle(t);
    expect(find.textContaining('Sent to 2 people'), findsOneWidget);
    expect(server.count('broadcast_sos'), 1);
  });

  sosTest('sent, but it cannot be counted yet: says it is checking', (t) async {
    server.failCount = true;
    await open(t);
    await slide(t);
    expect(find.text('SOS IS ON ITS WAY'), findsOneWidget);
    server.failCount = false;
    await t.pump(const Duration(seconds: 6));
    await settle(t);
    expect(find.textContaining('Sent to 2 people'), findsOneWidget);
    expect(server.count('broadcast_sos'), 1);
  });

  sosTest("the box's SOS and old calls don't count as this one", (t) async {
    final now = DateTime.now().toUtc().toIso8601String();
    server.signals.addAll([
      {'id': 'box', 'sender_id': me, 'origin': 'mesh', 'created_at': now},
      {
        'id': 'old',
        'sender_id': me,
        'origin': 'phone_direct',
        'created_at': now,
      },
    ]);
    server.near = [];
    await open(t);
    await slide(t);
    expect(sos.problem, SosProblem.noPhoneNear);
  });

  sosTest('leaving the screen keeps the SOS, and coming back shows it', (
    t,
  ) async {
    await open(t);
    await slide(t);
    await t.tap(find.byIcon(Icons.arrow_back));
    await settle(t, 12);
    expect(find.text('open'), findsOneWidget);
    expect(sos.phase, SosPhase.sent);
    expect(server.count('cancel_sos'), 0);
    await t.tap(find.text('open'));
    await settle(t, 12);
    expect(find.text('SOS SENT'), findsOneWidget);
  });

  sosTest('cancel without internet: says it is not through, then is', (
    t,
  ) async {
    await open(t);
    await slide(t);
    server.online = false;
    await slide(t);
    expect(find.text('CANCEL NOT SENT YET'), findsOneWidget);
    expect(find.textContaining('may still come to help'), findsOneWidget);
    expect(server.signals, hasLength(2));
    server.online = true;
    await t.pump(const Duration(seconds: 11));
    await settle(t);
    expect(find.text('SLIDE TO SEND SOS'), findsOneWidget);
    expect(sos.isOn, isFalse);
    expect(server.signals, isEmpty);
  });

  sosTest('cancel before anything was sent: over at once', (t) async {
    server.online = false;
    await open(t);
    await slide(t);
    await slide(t);
    expect(sos.isOn, isFalse);
    server.online = true;
    await t.pump(const Duration(minutes: 1));
    await settle(t);
    expect(server.count('broadcast_sos'), 0);
  });

  sosTest('help needed after all, while the cancel waits', (t) async {
    await open(t);
    await slide(t);
    server.online = false;
    await slide(t);
    await slide(t);
    expect(sos.phase, SosPhase.sent);
    server.online = true;
    await t.pump(const Duration(minutes: 1));
    await settle(t);
    expect(sos.phase, SosPhase.sent);
    expect(server.signals, isNotEmpty);
  });

  for (final lang in ['ta', 'ml', 'hi']) {
    sosTest('every text is there in $lang, and fits a small phone', (t) async {
      t.view.physicalSize = const Size(640, 1136);
      t.platformDispatcher.textScaleFactorTestValue = 1.3;
      addTearDown(t.platformDispatcher.clearTextScaleFactorTestValue);
      server.online = false;
      await open(t, lang: lang);
      await slide(t);
      expect(find.textContaining('sos'), findsNothing); // a key without text
      expect(t.takeException(), isNull);
      server.online = true;
      await t.pump(const Duration(seconds: 6));
      await settle(t);
      expect(sos.phase, SosPhase.sent);
      expect(find.textContaining('sos'), findsNothing);
      expect(t.takeException(), isNull);
    });
  }
}
