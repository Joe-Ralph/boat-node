import 'dart:async';
import 'dart:convert';
import 'dart:ui';
import 'package:flutter/material.dart';
import 'package:flutter_background_service/flutter_background_service.dart';
import 'package:flutter_local_notifications/flutter_local_notifications.dart';
import 'package:geolocator/geolocator.dart';
import 'package:boatnode/services/log_service.dart';
import 'package:boatnode/constants.dart';
import 'package:boatnode/services/shared_session.dart';
import 'package:boatnode/services/sos_alarm.dart';

import 'package:supabase_flutter/supabase_flutter.dart';
import 'package:shared_preferences/shared_preferences.dart';

@pragma('vm:entry-point')
class BackgroundService {
  static Future<void> initializeService() async {
    final service = FlutterBackgroundService();

    /// OPTIONAL, using custom notification channel id
    const AndroidNotificationChannel channel = AndroidNotificationChannel(
      'my_foreground', // id
      'MY FOREGROUND SERVICE', // title
      description:
          'This channel is used for important notifications.', // description
      importance: Importance.low, // importance must be at low or higher level
    );

    final FlutterLocalNotificationsPlugin flutterLocalNotificationsPlugin =
        FlutterLocalNotificationsPlugin();

    await flutterLocalNotificationsPlugin
        .resolvePlatformSpecificImplementation<
          AndroidFlutterLocalNotificationsPlugin
        >()
        ?.createNotificationChannel(channel);

    await service.configure(
      androidConfiguration: AndroidConfiguration(
        // this will be executed when app is in foreground or background in separated isolate
        onStart: onStart,

        // auto start service
        autoStart: true,
        isForegroundMode: true,

        notificationChannelId: 'my_foreground',
        initialNotificationTitle: 'BoatNode Active',
        initialNotificationContent: 'Monitoring SOS signals...',
        foregroundServiceNotificationId: 888,
      ),
      iosConfiguration: IosConfiguration(
        // auto start service
        autoStart: true,

        // this will be executed when app is in foreground in separated isolate
        onForeground: onStart,

        // you have to enable background fetch capability on xcode project
        onBackground: onIosBackground,
      ),
    );
  }

  @pragma('vm:entry-point')
  static Future<bool> onIosBackground(ServiceInstance service) async {
    WidgetsFlutterBinding.ensureInitialized();
    DartPluginRegistrant.ensureInitialized();
    return true;
  }

  @pragma('vm:entry-point')
  static void onStart(ServiceInstance service) async {
    // Only available for flutter 3.0.0 and later
    DartPluginRegistrant.ensureInitialized();
    try {
      const supabaseUrl = Constants.supabaseUrl;
      const supabaseAnonKey = Constants.supabaseAnonKey;

      if (supabaseUrl.isNotEmpty && supabaseAnonKey.isNotEmpty) {
        await Supabase.initialize(
          url: supabaseUrl,
          anonKey: supabaseAnonKey,
          httpClient: SharedSessionClient(),
        );
        LogService.i("Background Service v2: Supabase initialized");
      } else {
        LogService.e("Background Service v2: Supabase keys missing.");
      }
    } catch (e) {
      LogService.e(
        "Background Service v2: Supabase init error (might be already init)",
        e,
      );
    }

    if (service is AndroidServiceInstance) {
      service.on('setAsForeground').listen((event) {
        service.setAsForegroundService();
      });

      service.on('setAsBackground').listen((event) {
        service.setAsBackgroundService();
      });
    }

    service.on('stopService').listen((event) {
      service.stopSelf();
    });

    service.on('updateJourneyState').listen((event) async {
      LogService.i("Background Service v2: Refreshing Journey State...");
    });

    final alarm = SosAlarm();
    StreamSubscription<List<Map<String, dynamic>>>? sosCalls;
    String? listeningFor;
    bool hasLoggedMissingUser = false;
    bool settingUp = false;

    Future<void> stopListening() async {
      final calls = sosCalls;
      sosCalls = null;
      listeningFor = null;
      await calls?.cancel();
    }

    // --- SOS LISTENER SETUP FUNCTION ---
    // Called again every 30 seconds: it starts, restarts after a fault, and follows who is signed in.
    Future<void> setupSosListener() async {
      if (settingUp) return; // a slow connection can take longer than a round
      settingUp = true;
      try {
        final prefs = await SharedPreferences.getInstance();
        await prefs.reload(); // the app writes these from its own side
        final userId = prefs.getString('user_id_cache');

        if (userId == null) {
          if (!hasLoggedMissingUser) {
            LogService.d(
              "Background Service v2: No user_id_cache found yet. Waiting...",
            );
            hasLoggedMissingUser = true;
          }
          if (listeningFor != null) await stopListening();
          return;
        }
        hasLoggedMissingUser = false;
        if (userId == listeningFor) return;
        await stopListening();

        final supabase = Supabase.instance.client;
        // This service may have started before the person signed in.
        final stored = await SharedSessionClient.stored();
        if (stored != null && supabase.auth.currentUser?.id != stored.user.id) {
          await supabase.auth.recoverSession(jsonEncode(stored.toJson()));
        }

        LogService.i("Background Service v2: Setting up SOS listener");
        listeningFor = userId;
        sosCalls = supabase
            .from('sos_signals')
            .stream(primaryKey: ['id'])
            .eq('receiver_id', userId)
            .listen(
              alarm.update,
              // Without internet the first read fails and the stream ends. The loop below starts it again.
              onError: (Object e) {
                LogService.w("Background Service: SOS listener stopped", e);
                unawaited(stopListening());
              },
              onDone: () => unawaited(stopListening()),
            );
      } catch (e) {
        LogService.e("Background Service: Error setting up SOS listener", e);
        await stopListening(); // the loop below tries again
      } finally {
        settingUp = false;
      }
    }

    // Attempt initial setup
    await setupSosListener();

    // Bring up the service loop for Location Updates AND Reconnection
    Timer.periodic(const Duration(seconds: 30), (timer) async {
      try {
        // 1. Start the SOS listener, or start it again if needed
        await setupSosListener();

        final prefsLoop = await SharedPreferences.getInstance();
        final isJourneyActive = prefsLoop.getBool('is_journey_active') ?? false;
        final currentUserId = prefsLoop.getString('user_id_cache');

        // 2. Location Updates (Only if Journey is Active)
        if (isJourneyActive) {
          final position = await Geolocator.getCurrentPosition();

          if (currentUserId != null) {
            // Keep the notification updated
            if (service is AndroidServiceInstance) {
              String statusText = "Journey Active: Tracking";
              if (listeningFor == null) statusText += " (no SOS calls)";

              service.setForegroundNotificationInfo(
                title: "BoatNode Active",
                content:
                    "$statusText | Lat: ${position.latitude.toStringAsFixed(4)}",
              );
            }

            final boatId = prefsLoop.getString('boat_id_cache');
            // Upload to Backend if we have a valid position and user is logged in
            if (boatId != null) {
              // Future: Implement background upload logic here if needed.
              LogService.d(
                "Background Service: Have boatId, could upload location.",
              );
            }
          }
        } else {
          // Journey NOT active
          if (service is AndroidServiceInstance) {
            service.setForegroundNotificationInfo(
              title: "BoatNode Active",
              content: listeningFor != null
                  ? "Monitoring SOS signals..."
                  : "Not connected. SOS calls can't ring now.",
            );
          }
        }
      } catch (e) {
        LogService.e("Background Service Loop Error", e);
      }
    });
  }
}
