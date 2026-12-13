import 'package:flutter_test/flutter_test.dart';
import 'package:smart_home/models/user.dart';
import 'package:smart_home/services/device_command_service.dart';
import 'package:smart_home/services/main_controller_pairing_service.dart';
import 'package:smart_home/services/main_controller_worker_client.dart';

class _Api implements MainControllerApi {
  final posts = <Map<String, dynamic>>[];
  final gets = <String>[];
  final postResults = <Object>[];
  final getResults = <Object>[];

  Future<Map<String, dynamic>> _next(List<Object> queue) async {
    if (queue.isEmpty) fail('Unexpected Worker call');
    final next = queue.removeAt(0);
    if (next is Exception) throw next;
    return next as Map<String, dynamic>;
  }

  @override
  Future<Map<String, dynamic>> post(String path, Map<String, dynamic> body) {
    expect(path, '/v1/controller/commands');
    posts.add(body);
    return _next(postResults);
  }

  @override
  Future<Map<String, dynamic>> get(String path) {
    gets.add(path);
    return _next(getResults);
  }
}

class _Local implements LocalCommandGateway {
  _Local(this.result);
  final DeviceCommandOutcome? result;
  int calls = 0;
  @override
  Future<DeviceCommandOutcome?> trySend(User user, DeviceCommand command) async {
    calls++;
    return result;
  }
}

const _command = DeviceCommand(
  commandId: '123e4567-e89b-42d3-a456-426614174000',
  houseId: 'house-1',
  controllerId: 'CTRL_abcdef123456',
  roomId: 'room-1',
  nodeId: 'ROOM1_NODE',
  deviceId: 'light-1',
  channel: 2,
  state: 'ON',
);

final _owner = User(
  id: 'owner-1',
  name: 'Owner',
  email: 'owner@example.com',
  role: UserRole.owner,
  houseId: 'house-1',
  isApproved: true,
);

DeviceCommandService _service(_Api api, {LocalCommandGateway? local}) =>
    DeviceCommandService(
      api: api,
      local: local,
      pollInterval: const Duration(seconds: 1),
      settleTimeout: const Duration(seconds: 3),
      delay: (_) async {},
    );

Map<String, dynamic> _status(String status, {Map<String, dynamic>? extra}) => {
  'commandId': _command.commandId,
  'status': status,
  ...?extra,
};

void main() {
  test('lifecycle parsing maps legacy names and never invents executed', () {
    expect(CommandLifecycle.parse('queued'), CommandLifecycle.published);
    expect(CommandLifecycle.parse('dispatching'), CommandLifecycle.authorized);
    expect(CommandLifecycle.parse('bogus'), CommandLifecycle.unknown);
    expect(CommandLifecycle.parse(null), CommandLifecycle.unknown);
    expect(CommandLifecycle.published.isInFlight, isTrue);
    expect(CommandLifecycle.timeout.isFinal, isTrue);
  });

  test('published is in flight, not executed', () async {
    final api = _Api()..postResults.add(_status('published'));
    final outcome = await _service(api).send(_owner, _command);
    expect(outcome.status, CommandLifecycle.published);
    expect(outcome.isExecuted, isFalse);
    expect(outcome.isAccepted, isTrue);
    expect(outcome.route, CommandRoute.worker);
    expect(api.posts.single['commandId'], _command.commandId);
  });

  test('awaitFinal follows Worker status until the Node confirms', () async {
    final api =
        _Api()
          ..postResults.add(_status('published'))
          ..getResults.addAll([
            _status('accepted'),
            _status('executed', extra: {'confirmedState': 'ON'}),
          ]);
    final service = _service(api);
    final initial = await service.send(_owner, _command);
    final last = await service.awaitFinal(initial);
    expect(last.status, CommandLifecycle.executed);
    expect(last.confirmedOn, isTrue);
    expect(api.gets, everyElement('/v1/controller/commands/${_command.commandId}'));
  });

  test('awaitFinal reports failure codes without claiming success', () async {
    final api =
        _Api()
          ..postResults.add(_status('published'))
          ..getResults.add(_status('failed', extra: {'errorCode': 'node-unreachable'}));
    final service = _service(api);
    final last = await service.awaitFinal(await service.send(_owner, _command));
    expect(last.status, CommandLifecycle.failed);
    expect(last.errorCode, 'node-unreachable');
    expect(last.isAccepted, isFalse);
  });

  test('no confirmation within the window becomes timeout', () async {
    final api =
        _Api()
          ..postResults.add(_status('published'))
          ..getResults.addAll([
            _status('accepted'),
            _status('accepted'),
            _status('accepted'),
          ]);
    final service = _service(api);
    final last = await service.awaitFinal(await service.send(_owner, _command));
    expect(last.status, CommandLifecycle.timeout);
    expect(last.isExecuted, isFalse);
  });

  test('ambiguous submit reconciles by status and never republishes', () async {
    final api =
        _Api()
          ..postResults.add(
            const WorkerApiException('timeout', 'The controller service timed out.'),
          )
          ..getResults.add(_status('published'));
    final outcome = await _service(api).send(_owner, _command);
    expect(outcome.status, CommandLifecycle.published);
    expect(api.posts, hasLength(1));
  });

  test('ambiguous submit retries once with the SAME command ID', () async {
    final api =
        _Api()
          ..postResults.addAll([
            const WorkerApiException('network-error', 'offline'),
            _status('published', extra: {'duplicate': true}),
          ])
          ..getResults.add(const WorkerApiException('not-found', 'missing'));
    final outcome = await _service(api).send(_owner, _command);
    expect(api.posts, hasLength(2));
    expect(api.posts[0]['commandId'], api.posts[1]['commandId']);
    expect(outcome.duplicate, isTrue);
  });

  test('unreachable Worker is reported as offline, not success', () async {
    final api =
        _Api()
          ..postResults.addAll([
            const WorkerApiException('network-error', 'offline'),
            const WorkerApiException('network-error', 'offline'),
          ])
          ..getResults.addAll([
            const WorkerApiException('network-error', 'offline'),
            const WorkerApiException('network-error', 'offline'),
          ]);
    final outcome = await _service(api).send(_owner, _command);
    expect(outcome.status, CommandLifecycle.offline);
    expect(outcome.isAccepted, isFalse);
    expect(outcome.dispatched, isTrue);
  });

  test('Worker rejection is failed and not retried', () async {
    final api =
        _Api()
          ..postResults.add(
            const WorkerApiException('failed-precondition', 'Controller not ready.'),
          );
    final outcome = await _service(api).send(_owner, _command);
    expect(outcome.status, CommandLifecycle.failed);
    expect(api.posts, hasLength(1));
    expect(api.gets, isEmpty);
  });

  test('an unconfigured Worker is marked as not dispatched', () async {
    final api =
        _Api()
          ..postResults.add(
            const WorkerApiException(
              'worker-not-configured',
              'Controller service is not configured for this app build.',
            ),
          );
    final outcome = await _service(api).send(_owner, _command);
    expect(outcome.dispatched, isFalse);
    expect(outcome.errorCode, 'worker-not-configured');
  });

  test('a mismatched command ID in the response is not trusted', () async {
    final api =
        _Api()
          ..postResults.add({'commandId': 'other', 'status': 'executed'})
          ..getResults.add(const WorkerApiException('not-found', 'missing'));
    final outcome = await _service(api).send(_owner, _command);
    expect(outcome.status, CommandLifecycle.unknown);
    expect(outcome.isExecuted, isFalse);
  });

  test('local route is preferred and the Worker is not called', () async {
    final api = _Api();
    final local = _Local(
      DeviceCommandOutcome(
        commandId: _command.commandId,
        status: CommandLifecycle.executed,
        route: CommandRoute.local,
        message: 'ok',
        confirmedOn: true,
      ),
    );
    final outcome = await _service(api, local: local).send(_owner, _command);
    expect(outcome.route, CommandRoute.local);
    expect(outcome.isExecuted, isTrue);
    expect(api.posts, isEmpty);
  });

  test('an ambiguous local result is returned, never re-sent over the Worker', () async {
    final api = _Api();
    final local = _Local(
      DeviceCommandOutcome(
        commandId: _command.commandId,
        status: CommandLifecycle.unknown,
        route: CommandRoute.local,
        message: 'unknown',
      ),
    );
    final outcome = await _service(api, local: local).send(_owner, _command);
    expect(outcome.status, CommandLifecycle.unknown);
    expect(api.posts, isEmpty);
  });

  test('unavailable local route falls back to the Worker once', () async {
    final api = _Api()..postResults.add(_status('published'));
    final local = _Local(null);
    final outcome = await _service(api, local: local).send(_owner, _command);
    expect(local.calls, 1);
    expect(outcome.route, CommandRoute.worker);
    expect(api.posts, hasLength(1));
  });

  test('unapproved and unassigned users are rejected before any route', () async {
    final api = _Api();
    final local = _Local(null);
    final service = _service(api, local: local);
    final pending = await service.send(_owner.copyWith(isApproved: false), _command);
    final member = await service.send(
      _owner.copyWith(role: UserRole.member, assignedRoomIds: const ['room-2']),
      _command,
    );
    final otherHouse = await service.send(_owner.copyWith(houseId: 'house-2'), _command);
    for (final outcome in [pending, member, otherHouse]) {
      expect(outcome.status, CommandLifecycle.failed);
      expect(outcome.dispatched, isFalse);
    }
    expect(local.calls, 0);
    expect(api.posts, isEmpty);
  });
}
