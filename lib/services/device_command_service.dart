import '../models/user.dart';
import 'main_controller_pairing_service.dart' show DeviceCommand;
import 'main_controller_worker_client.dart';

/// Command lifecycle shared with the Worker and the Main Controller.
///
/// Only [executed] means a Node confirmed the relay state. [published] and
/// [accepted] mean the command is in flight; [timeout], [unknown] and
/// [offline] mean the outcome is not confirmed and must not be shown as done.
enum CommandLifecycle {
  received,
  authorized,
  published,
  accepted,
  executed,
  failed,
  timeout,
  unknown,
  offline;

  static CommandLifecycle parse(Object? raw) => switch (raw) {
    'received' => received,
    'authorized' || 'dispatching' => authorized,
    'published' || 'queued' => published,
    'accepted' => accepted,
    'executed' => executed,
    'failed' => failed,
    'timeout' => timeout,
    'offline' => offline,
    _ => unknown,
  };

  bool get isInFlight =>
      this == received ||
      this == authorized ||
      this == published ||
      this == accepted;

  bool get isFinal => !isInFlight;
}

/// The route a command actually used. [none] means nothing was dispatched.
enum CommandRoute { worker, local, none }

class DeviceCommandOutcome {
  const DeviceCommandOutcome({
    required this.commandId,
    required this.status,
    required this.route,
    required this.message,
    this.confirmedOn,
    this.errorCode,
    this.duplicate = false,
    this.dispatched = true,
  });

  final String commandId;
  final CommandLifecycle status;
  final CommandRoute route;
  final String message;

  /// Relay state confirmed by the Node; set only when [status] is executed.
  final bool? confirmedOn;
  final String? errorCode;

  /// The same command ID was already known; nothing was republished.
  final bool duplicate;

  /// False only when no request left the app (e.g. Worker not configured).
  /// Callers may choose another route only in that case.
  final bool dispatched;

  bool get isExecuted => status == CommandLifecycle.executed;
  bool get isInFlight => status.isInFlight;

  /// Delivered or in flight. Never true for failed/timeout/unknown/offline.
  bool get isAccepted => isExecuted || isInFlight;

  DeviceCommandOutcome copyWith({
    CommandLifecycle? status,
    String? message,
    bool? confirmedOn,
    String? errorCode,
  }) => DeviceCommandOutcome(
    commandId: commandId,
    status: status ?? this.status,
    route: route,
    message: message ?? this.message,
    confirmedOn: confirmedOn ?? this.confirmedOn,
    errorCode: errorCode ?? this.errorCode,
    duplicate: duplicate,
    dispatched: dispatched,
  );

  static String describe(CommandLifecycle status, {String? errorCode}) =>
      switch (status) {
        CommandLifecycle.executed => 'Device confirmed the change.',
        CommandLifecycle.received ||
        CommandLifecycle.authorized ||
        CommandLifecycle.published =>
          'Command sent; waiting for the device to confirm.',
        CommandLifecycle.accepted =>
          'Controller accepted the command; waiting for the device to confirm.',
        CommandLifecycle.failed => switch (errorCode) {
          'node-unreachable' => 'The room node did not respond. Check its power.',
          'node-rejected' => 'The room node rejected the command.',
          'state-mismatch' => 'The device reported a different state.',
          _ => 'The command failed. The device state is unchanged.',
        },
        CommandLifecycle.timeout =>
          'The device did not confirm in time. Its state is not confirmed.',
        CommandLifecycle.unknown =>
          'Command outcome is unknown. It was not resent automatically.',
        CommandLifecycle.offline =>
          'Could not reach the controller service. The device state is not confirmed.',
      };
}

/// Optional authenticated local route. Implementations must return null when
/// the local route is unusable *before* any command frame was sent, so the
/// caller can safely use the cloud route. Once a command frame was sent the
/// result (including an ambiguous one) must be returned, never null.
abstract interface class LocalCommandGateway {
  Future<DeviceCommandOutcome?> trySend(User user, DeviceCommand command);
}

class NoLocalCommandGateway implements LocalCommandGateway {
  const NoLocalCommandGateway();
  @override
  Future<DeviceCommandOutcome?> trySend(User user, DeviceCommand command) async =>
      null;
}

/// Worker route: `POST /v1/controller/commands` and status reconciliation.
class RemoteCommandGateway {
  RemoteCommandGateway(this._api);
  final MainControllerApi _api;

  static const _notDispatchedCodes = {'worker-not-configured', 'invalid-route'};
  static const _ambiguousCodes = {
    'timeout',
    'network-error',
    'unavailable',
    'invalid-response',
  };

  Future<DeviceCommandOutcome> submit(DeviceCommand command) async {
    WorkerApiException? lastError;
    // A second attempt reuses the SAME command ID, which the Worker treats
    // idempotently: it can never publish the command twice.
    for (var attempt = 0; attempt < 2; attempt++) {
      try {
        final response = await _api.post('/v1/controller/commands', {
          'commandId': command.commandId,
          'houseId': command.houseId,
          'controllerId': command.controllerId,
          'roomId': command.roomId,
          'nodeId': command.nodeId,
          'deviceId': command.deviceId,
          'channel': command.channel,
          'state': command.state,
        });
        return _fromWorker(command.commandId, response);
      } on WorkerApiException catch (error) {
        lastError = error;
        if (_notDispatchedCodes.contains(error.code)) {
          return DeviceCommandOutcome(
            commandId: command.commandId,
            status: CommandLifecycle.offline,
            route: CommandRoute.none,
            message: error.message,
            errorCode: error.code,
            dispatched: false,
          );
        }
        if (!_ambiguousCodes.contains(error.code)) {
          // Rejected by the Worker (auth, mapping, controller readiness, ...).
          return DeviceCommandOutcome(
            commandId: command.commandId,
            status: CommandLifecycle.failed,
            route: CommandRoute.worker,
            message: error.message,
            errorCode: error.code,
          );
        }
        // Ambiguous: reconcile before any retry.
        final known = await status(command.commandId);
        if (known != null) return known;
      } on FormatException {
        // A malformed 2xx reply is ambiguous: reconcile, but do not resend.
        final known = await status(command.commandId);
        if (known != null) return known;
        break;
      }
    }
    final offline = lastError?.code == 'network-error';
    return DeviceCommandOutcome(
      commandId: command.commandId,
      status: offline ? CommandLifecycle.offline : CommandLifecycle.unknown,
      route: CommandRoute.worker,
      message: DeviceCommandOutcome.describe(
        offline ? CommandLifecycle.offline : CommandLifecycle.unknown,
      ),
      errorCode: lastError?.code ?? 'invalid-response',
    );
  }

  /// Current Worker status, or null if the command is unknown / unreachable.
  Future<DeviceCommandOutcome?> status(String commandId) async {
    try {
      final response = await _api.get('/v1/controller/commands/$commandId');
      return _fromWorker(commandId, response);
    } on WorkerApiException {
      return null;
    } on FormatException {
      return null;
    }
  }

  DeviceCommandOutcome _fromWorker(
    String commandId,
    Map<String, dynamic> response,
  ) {
    if (response['commandId'] != commandId) {
      throw const FormatException('Command response does not match request.');
    }
    final status = CommandLifecycle.parse(response['status']);
    final confirmed = response['confirmedState'];
    final errorCode =
        response['errorCode'] is String ? response['errorCode'] as String : null;
    return DeviceCommandOutcome(
      commandId: commandId,
      status: status,
      route: CommandRoute.worker,
      message: DeviceCommandOutcome.describe(status, errorCode: errorCode),
      confirmedOn:
          status == CommandLifecycle.executed &&
                  (confirmed == 'ON' || confirmed == 'OFF')
              ? confirmed == 'ON'
              : null,
      errorCode: errorCode,
      duplicate: response['duplicate'] == true,
    );
  }
}

/// The single entry point for relay commands. Screens, voice, gestures and
/// automations reach it through [DevicesNotifier]; none of them talk MQTT or
/// HTTP directly.
class DeviceCommandService {
  DeviceCommandService({
    required MainControllerApi api,
    LocalCommandGateway? local,
    this.pollInterval = const Duration(seconds: 1),
    this.settleTimeout = const Duration(seconds: 25),
    Future<void> Function(Duration)? delay,
  }) : remote = RemoteCommandGateway(api),
       local = local ?? const NoLocalCommandGateway(),
       _delay = delay ?? Future<void>.delayed;

  final RemoteCommandGateway remote;
  final LocalCommandGateway local;
  final Duration pollInterval;
  final Duration settleTimeout;
  final Future<void> Function(Duration) _delay;

  static bool isAuthorized(User user, DeviceCommand command) {
    final houseId = user.houseId?.trim();
    return user.isApproved &&
        houseId != null &&
        houseId.isNotEmpty &&
        houseId == command.houseId &&
        (user.role == UserRole.owner ||
            (user.role == UserRole.member &&
                user.assignedRoomIds.contains(command.roomId)));
  }

  /// Sends once. Prefers the authenticated local route when it is enrolled and
  /// reachable; otherwise uses the Worker. Never sends the same command over
  /// both routes.
  Future<DeviceCommandOutcome> send(User user, DeviceCommand command) async {
    if (!isAuthorized(user, command)) {
      return DeviceCommandOutcome(
        commandId: command.commandId,
        status: CommandLifecycle.failed,
        route: CommandRoute.none,
        message: 'Approved House and Room access is required.',
        errorCode: 'permission-denied',
        dispatched: false,
      );
    }
    DeviceCommandOutcome? localOutcome;
    try {
      localOutcome = await local.trySend(user, command);
    } catch (_) {
      // A gateway that throws must not have sent a frame (see contract);
      // treat as "local unavailable".
      localOutcome = null;
    }
    if (localOutcome != null) return localOutcome;
    return remote.submit(command);
  }

  /// Follows a Worker command until it is executed, failed or timed out.
  /// Local outcomes are returned unchanged (the controller already waited).
  Future<DeviceCommandOutcome> awaitFinal(DeviceCommandOutcome initial) async {
    if (initial.route != CommandRoute.worker || initial.status.isFinal) {
      return initial;
    }
    var latest = initial;
    final maxPolls =
        pollInterval.inMilliseconds <= 0
            ? 1
            : (settleTimeout.inMilliseconds / pollInterval.inMilliseconds)
                .ceil();
    for (var poll = 0; poll < maxPolls; poll++) {
      await _delay(pollInterval);
      final next = await remote.status(initial.commandId);
      if (next == null) continue;
      latest = next;
      if (next.status.isFinal) return next;
    }
    return latest.copyWith(
      status: CommandLifecycle.timeout,
      message: DeviceCommandOutcome.describe(CommandLifecycle.timeout),
      errorCode: 'confirmation-timeout',
    );
  }
}
