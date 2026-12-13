import 'package:flutter_riverpod/flutter_riverpod.dart';
import '../core/mqtt_config.dart';
import '../services/auto_detect_speech_service.dart';
import '../services/device_command_service.dart';
import '../services/local_control_service.dart';
import '../services/mqtt_service.dart';
import '../services/nlp_api_service.dart';
import '../services/registration_service.dart';
import '../services/main_controller_pairing_service.dart';
import '../services/main_controller_worker_client.dart';
import '../services/softap_provisioning_service.dart';

final mqttConfigProvider = Provider<MqttConfig>((ref) => const MqttConfig());

final mqttServiceProvider = Provider<MqttService>((ref) {
  final service = MqttService(config: ref.watch(mqttConfigProvider));
  // Connection is lazy: publishing awaits it, so startup has no unhandled
  // connection error when the diagnostic mode is disabled or unconfigured.
  ref.onDispose(() => service.dispose());
  return service;
});

final registrationServiceProvider = Provider<HouseRegistrationService>((ref) {
  return HouseRegistrationService(FirebaseCallableInvoker());
});

final controllerPairingServiceProvider = Provider<ControllerPairingService>((
  ref,
) {
  final api = MainControllerWorkerClient();
  ref.onDispose(api.close);
  return ControllerPairingService(
    api: api,
    ble: FlutterReactiveMainControllerBleAdapter(),
    registry: FirestoreControllerRegistryReader(),
  );
});

/// Single entry point for relay commands: authenticated local route when the
/// controller is enrolled and reachable on this network, Worker otherwise.
final deviceCommandServiceProvider = Provider<DeviceCommandService>((ref) {
  final api = MainControllerWorkerClient();
  ref.onDispose(api.close);
  return DeviceCommandService(api: api, local: LocalControlGateway(api: api));
});

final softApProvisioningServiceProvider = Provider<SoftApProvisioningService>((
  ref,
) {
  final service = SoftApProvisioningService();
  ref.onDispose(service.close);
  return service;
});

/// The bilingual (English + Urdu) intent classifier backend.
/// Change the server address in [NlpApiConfig.baseUrl].
final nlpApiServiceProvider = Provider<NlpApiService>((ref) {
  final service = NlpApiService();
  ref.onDispose(() => service.dispose());
  return service;
});

/// Speech-to-text with automatic English/Urdu detection.
///
/// Created once and kept alive for the whole app: [SpeechToText] talks to a
/// single platform recogniser, so rebuilding it mid-session would fight with the
/// live microphone. The per-user "remembered language" key is passed in at call
/// time via `userScope` instead of being baked into the provider.
/// Thresholds live in [SpeechDetectConfig].
final autoDetectSpeechServiceProvider = Provider<AutoDetectSpeechService>((
  ref,
) {
  final service = AutoDetectSpeechService();
  ref.onDispose(() => service.dispose());
  return service;
});
