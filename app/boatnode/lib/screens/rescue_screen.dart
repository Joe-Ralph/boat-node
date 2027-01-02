import 'package:boatnode/l10n/app_localizations.dart';
import 'package:boatnode/services/sos_service.dart';
import 'package:boatnode/theme/app_theme.dart';
import 'package:flutter/material.dart';
import 'package:intl/intl.dart';
import 'package:slide_to_confirm/slide_to_confirm.dart';
import 'package:wakelock_plus/wakelock_plus.dart';

/// The words for where an SOS stands. The dashboard shows the same ones.
String sosTitle(AppLocalizations l, SosService sos) =>
    l.translate(switch (sos.phase) {
      SosPhase.idle => 'slideToActivate',
      SosPhase.trying => sos.problem == null ? 'sosSending' : 'sosNotSent',
      SosPhase.checking => 'sosChecking',
      SosPhase.sent => 'sosSent',
      SosPhase.cancelling =>
        sos.problem == null ? 'sosCancelling' : 'sosCancelNotSent',
    });

String sosDetail(AppLocalizations l, SosService sos) {
  final why = sos.problem == null
      ? null
      : l.translate('sosWhy_${sos.problem!.name}');
  return switch (sos.phase) {
    SosPhase.idle => l.translate('emergencyUseOnly'),
    SosPhase.trying =>
      why == null
          ? l.translate(
              sos.hasPosition ? 'sosSendingNow' : 'sosFindingPosition',
            )
          : '$why ${l.translate('sosTryingAgain')}',
    SosPhase.checking => l.translate('sosCheckingDetail'),
    SosPhase.sent =>
      l
          .translate(sos.phones == 1 ? 'sosSentToOne' : 'sosSentToMany')
          .replaceAll('{n}', '${sos.phones}')
          .replaceAll(
            '{time}',
            DateFormat.jm('en').format(sos.sentAt ?? DateTime.now()),
          ),
    SosPhase.cancelling =>
      why == null
          ? l.translate('sosCancellingDetail')
          : '$why ${l.translate('sosMayStillCome')}',
  };
}

Color sosColor(SosService sos) => switch (sos.phase) {
  SosPhase.sent => kRed600,
  SosPhase.idle => kZinc800,
  _ => kAmber700,
};

IconData sosIcon(SosService sos) => switch (sos.phase) {
  SosPhase.sent => Icons.check_circle,
  SosPhase.idle => Icons.emergency,
  _ => sos.problem == null ? Icons.hourglass_top : Icons.warning_rounded,
};

class RescueScreen extends StatefulWidget {
  const RescueScreen({super.key});

  @override
  State<RescueScreen> createState() => _RescueScreenState();
}

class _RescueScreenState extends State<RescueScreen> {
  final SosService _sos = SosService.instance;

  @override
  void initState() {
    super.initState();
    _sos.addListener(_onChange);
    _keepScreenOn();
    _sos.prepare();
  }

  @override
  void dispose() {
    _sos.removeListener(_onChange);
    WakelockPlus.disable();
    super.dispose();
  }

  void _onChange() {
    _keepScreenOn();
    if (mounted) setState(() {});
  }

  void _keepScreenOn() => WakelockPlus.toggle(enable: _sos.isOn);

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context)!;
    final calling = _sos.isOn && _sos.phase != SosPhase.cancelling;

    return Scaffold(
      backgroundColor: Colors.black,
      body: SafeArea(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            IconButton(
              iconSize: 32,
              padding: const EdgeInsets.all(12),
              onPressed: () => Navigator.maybePop(context),
              icon: const Icon(Icons.arrow_back, color: Colors.white),
            ),
            Expanded(
              child: Center(
                child: SingleChildScrollView(
                  padding: const EdgeInsets.symmetric(horizontal: 24),
                  child: Column(
                    children: [
                      if (_sos.isOn) _buildStatus(l),
                      if (_sos.isOn) const SizedBox(height: 24),
                      calling
                          ? _buildSlider(
                              key: const ValueKey('cancel'),
                              text: l.translate('cancelSOS'),
                              icon: Icons.close,
                              color: kZinc500,
                              onDone: _sos.cancel,
                            )
                          : _buildSlider(
                              key: const ValueKey('send'),
                              text: l.translate('slideToActivate'),
                              icon: Icons.emergency,
                              color: kRed600,
                              onDone: _sos.start,
                            ),
                      const SizedBox(height: 16),
                      Text(
                        l.translate(
                          calling ? 'sosStaysOn' : 'emergencyUseOnly',
                        ),
                        textAlign: TextAlign.center,
                        style: const TextStyle(color: kZinc400, fontSize: 16),
                      ),
                    ],
                  ),
                ),
              ),
            ),
          ],
        ),
      ),
    );
  }

  Widget _buildStatus(AppLocalizations l) {
    final unsent = _sos.phase == SosPhase.trying && _sos.problem != null;
    final circle = MediaQuery.sizeOf(context).height < 700 ? 88.0 : 160.0;
    return Column(
      children: [
        Container(
          width: circle,
          height: circle,
          decoration: BoxDecoration(
            shape: BoxShape.circle,
            color: sosColor(_sos),
          ),
          child: Icon(sosIcon(_sos), size: circle * 0.55, color: Colors.white),
        ),
        const SizedBox(height: 16),
        Semantics(
          liveRegion: true,
          // Large already, and long Tamil words must not break.
          child: MediaQuery.withClampedTextScaling(
            maxScaleFactor: 1.1,
            child: Text(
              sosTitle(l, _sos),
              textAlign: TextAlign.center,
              style: const TextStyle(
                color: Colors.white,
                fontSize: 26,
                fontWeight: FontWeight.w900,
              ),
            ),
          ),
        ),
        const SizedBox(height: 12),
        Text(
          sosDetail(l, _sos),
          textAlign: TextAlign.center,
          style: const TextStyle(color: Colors.white, fontSize: 18),
        ),
        if (unsent) ...[
          const SizedBox(height: 16),
          Text(
            l.translate('sosUseBox'),
            textAlign: TextAlign.center,
            style: const TextStyle(
              color: kAmber300,
              fontSize: 18,
              fontWeight: FontWeight.w600,
            ),
          ),
        ],
      ],
    );
  }

  Widget _buildSlider({
    required Key key,
    required String text,
    required IconData icon,
    required Color color,
    required VoidCallback onDone,
  }) {
    // The words stand above the slider: inside it, the knob covers the start of a long text.
    return Column(
      key: key,
      children: [
        Text(
          text,
          textAlign: TextAlign.center,
          style: const TextStyle(
            color: Colors.white,
            fontSize: 18,
            fontWeight: FontWeight.w700,
          ),
        ),
        const SizedBox(height: 12),
        ConfirmationSlider(
          width: MediaQuery.of(context).size.width - 48,
          height: 76,
          backgroundColor: kZinc900,
          foregroundColor: color,
          onConfirmation: onDone,
          text: '\u203A \u203A \u203A',
          textStyle: const TextStyle(color: kZinc400, fontSize: 28),
          sliderButtonContent: Icon(icon, color: Colors.white, size: 32),
        ),
      ],
    );
  }
}
