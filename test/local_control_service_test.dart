import 'dart:convert';
import 'dart:math';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:smart_home/models/user.dart';
import 'package:smart_home/services/device_command_service.dart';
import 'package:smart_home/services/local_control_service.dart';
import 'package:smart_home/services/main_controller_pairing_service.dart';
import 'package:smart_home/services/main_controller_worker_client.dart';

String _b64u(List<int> bytes) => base64Url.encode(bytes).replaceAll('=', '');

final _now = DateTime.utc(2026, 12, 13, 12);
final _nowSec = _now.millisecondsSinceEpoch ~/ 1000;
final _userKey = Uint8List.fromList(List.generate(32, (i) => i + 1));
const _controllerId = 'CTRL_abcdef123456';

Map<String, dynamic> _grant({String role = 'owner', String csv = '*', int gen = 3}) => {
  'v': 1,
  'grantId': 'grant_abc',
  'uid': 'owner-1',
  'houseId': 'house-1',
  'controllerId': _controllerId,
  'role': role,
  'allowedNodeIds': csv.split(','),
  'allowedRoomIds': ['*'],
  'allowedNodesCsv': csv,
  'localGeneration': gen,
  'issuedAt': _nowSec,
  'expiresAt': _nowSec + 7 * 24 * 3600,
};

class _Api implements MainControllerApi {
  _Api(this.response);
  Object response;
  int calls = 0;
  @override
  Future<Map<String, dynamic>> post(String path, Map<String, dynamic> body) async {
    expect(path, '/v1/controller/local-access');
    calls++;
    if (response is Exception) throw response;
    return response as Map<String, dynamic>;
  }

  @override
  Future<Map<String, dynamic>> get(String path) => fail('unexpected GET $path');
}

class _Store implements LocalCredentialStore {
  final values = <String, String>{};
  @override
  Future<void> delete(String key) async => values.remove(key);
  @override
  Future<String?> read(String key) async => values[key];
  @override
  Future<void> write(String key, String value) async => values[key] = value;
}

class _Discovery implements LocalControllerDiscovery {
  _Discovery(this.addresses);
  final List<String> addresses;
  int calls = 0;
  @override
  Future<List<String>> resolve(String hostname, Duration timeout) async {
    expect(hostname, 'smartassist-abcdef123456');
    calls++;
    return addresses;
  }
}

/// Emulates the firmware LocalControlProtocolHandler at the frame level.
class _Controller implements LocalFrameTransport {
  int generation = 3;
  bool refuseConnect = false;
  bool dropAfterSend = false;
  bool tamperResponse = false;
  String nodeResult = 'executed';
  final frames = <Map<String, dynamic>>[];
  final issued = <String>{};
  Map<String, dynamic>? lastCommand;
  final _rng = Random(7);

  Uint8List _bytes(int n) =>
      Uint8List.fromList(List.generate(n, (_) => _rng.nextInt(256)));

  @override
  Future<String> exchange(String host, int port, String frame, Duration timeout) async {
    expect(port, 8443);
    if (refuseConnect) throw const LocalTransportException('connect');
    final req = jsonDecode(frame) as Map<String, dynamic>;
    frames.add(req);
    if (req['op'] == 'challenge') {
      final challenge =
          _bytes(24).map((b) => b.toRadixString(16).padLeft(2, '0')).join();
      issued.add(challenge);
      return jsonEncode({
        'v': 1,
        'ok': true,
        'controllerId': _controllerId,
        'localGeneration': generation,
        'challenge': challenge,
      });
    }
    expect(req['op'], 'enc');
    final challenge = req['challenge'] as String;
    if (!issued.remove(challenge)) {
      return jsonEncode({'v': 1, 'ok': false, 'error': {'code': 'replay-detected'}});
    }
    final g = req['grant'] as Map<String, dynamic>;
    final aad =
        'smartassist-local-msg-v1|$challenge|${g['grantId']}|${g['uid']}|'
        '${g['houseId']}|${g['controllerId']}|${g['role']}|${g['allowedNodes']}|'
        '${g['localGeneration']}|${g['issuedAt']}|${g['expiresAt']}';
    final inner =
        jsonDecode(LocalFrameCipher.decrypt(_userKey, aad, req)) as Map<String, dynamic>;
    lastCommand = inner;
    if (dropAfterSend) throw const LocalTransportException('exchange');
    final payload = {
      'ok': nodeResult == 'executed',
      'op': 'cmd',
      'commandId': inner['commandId'],
      'status': nodeResult,
      'nodeAcked': nodeResult == 'executed',
      if (nodeResult == 'executed') 'confirmedState': inner['state'],
      if (nodeResult == 'failed') 'errorCode': 'node-unreachable',
    };
    final sealed = LocalFrameCipher.encrypt(
      _userKey,
      _bytes(12),
      'smartassist-local-resp-v1|$challenge',
      jsonEncode(payload),
    );
    if (tamperResponse) sealed['tag'] = _b64u(List.filled(16, 0));
    return jsonEncode({'v': 1, 'ok': true, ...sealed});
  }
}

const _command = DeviceCommand(
  commandId: '123e4567-e89b-42d3-a456-426614174000',
  houseId: 'house-1',
  controllerId: _controllerId,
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

({LocalControlGateway gateway, _Api api, _Store store, _Discovery discovery, _Controller controller})
_harness({Map<String, dynamic>? grant, List<String> addresses = const ['192.168.1.50']}) {
  final api = _Api({
    'grant': grant ?? _grant(),
    'userKey': _b64u(_userKey),
    'discovery': {
      'serviceType': '_smartassist._tcp',
      'hostname': 'smartassist-abcdef123456',
      'port': 8443,
    },
  });
  final store = _Store();
  final discovery = _Discovery(addresses);
  final controller = _Controller();
  final gateway = LocalControlGateway(
    api: api,
    store: store,
    discovery: discovery,
    transport: controller,
    random: Random(1),
    clock: () => _now,
  );
  return (gateway: gateway, api: api, store: store, discovery: discovery, controller: controller);
}

void main() {
  test('authenticated local command executes and is confirmed by the Node', () async {
    final h = _harness();
    final outcome = await h.gateway.trySend(_owner, _command);
    expect(outcome, isNotNull);
    expect(outcome!.route, CommandRoute.local);
    expect(outcome.status, CommandLifecycle.executed);
    expect(outcome.confirmedOn, isTrue);
    expect(h.controller.lastCommand?['commandId'], _command.commandId);
    expect(h.controller.lastCommand?['nodeId'], 'ROOM1_NODE');
    // Long-term key material never appears in a frame in clear text.
    final sent = jsonEncode(h.controller.frames);
    expect(sent.contains(_b64u(_userKey)), isFalse);
  });

  test('grant is cached and the discovered address is reused', () async {
    final h = _harness();
    await h.gateway.trySend(_owner, _command);
    await h.gateway.trySend(
      _owner,
      const DeviceCommand(
        commandId: '223e4567-e89b-42d3-a456-426614174000',
        houseId: 'house-1',
        controllerId: _controllerId,
        roomId: 'room-1',
        nodeId: 'ROOM1_NODE',
        deviceId: 'light-1',
        channel: 2,
        state: 'OFF',
      ),
    );
    expect(h.api.calls, 1);
    expect(h.discovery.calls, 1);
  });

  test('unreachable controller returns null so the Worker can be used', () async {
    final h = _harness();
    h.controller.refuseConnect = true;
    expect(await h.gateway.trySend(_owner, _command), isNull);
  });

  test('no controller on this network returns null without sending', () async {
    final h = _harness(addresses: const []);
    expect(await h.gateway.trySend(_owner, _command), isNull);
    expect(h.controller.frames, isEmpty);
  });

  test('loss after the command frame is UNKNOWN, never a silent fallback', () async {
    final h = _harness();
    h.controller.dropAfterSend = true;
    final outcome = await h.gateway.trySend(_owner, _command);
    expect(outcome?.status, CommandLifecycle.unknown);
  });

  test('a forged or corrupted response is not accepted as executed', () async {
    final h = _harness();
    h.controller.tamperResponse = true;
    final outcome = await h.gateway.trySend(_owner, _command);
    expect(outcome?.status, CommandLifecycle.unknown);
  });

  test('Node failure is reported as failed with its error code', () async {
    final h = _harness();
    h.controller.nodeResult = 'failed';
    final outcome = await h.gateway.trySend(_owner, _command);
    expect(outcome?.status, CommandLifecycle.failed);
    expect(outcome?.errorCode, 'node-unreachable');
  });

  test('rotated controller generation discards the cached grant', () async {
    final h = _harness();
    h.controller.generation = 4;
    expect(await h.gateway.trySend(_owner, _command), isNull);
    expect(h.store.values, isEmpty);
    expect(h.controller.frames.where((f) => f['op'] == 'enc'), isEmpty);
  });

  test('member grant without the Room node never sends a command', () async {
    final h = _harness(grant: _grant(role: 'member', csv: 'ROOM2_NODE'));
    expect(await h.gateway.trySend(_owner, _command), isNull);
    expect(h.controller.frames, isEmpty);
  });

  test('owner disable at the Worker deletes the cached grant', () async {
    final h = _harness();
    await h.gateway.trySend(_owner, _command);
    expect(h.store.values, isNotEmpty);
    // Force a refresh by making the cached grant near expiry.
    final key = LocalControlGateway.storageKey('owner-1', 'house-1', _controllerId);
    final cached = jsonDecode(h.store.values[key]!) as Map<String, dynamic>;
    (cached['grant'] as Map<String, dynamic>)['expiresAt'] = _nowSec + 60;
    h.store.values[key] = jsonEncode(cached);
    h.api.response = const WorkerApiException(
      'failed-precondition',
      'Local control is disabled by the House owner.',
    );
    expect(await h.gateway.trySend(_owner, _command), isNull);
    expect(h.store.values, isEmpty);
  });

  test('cipher round trip rejects a different AAD', () {
    final sealed = LocalFrameCipher.encrypt(
      _userKey,
      Uint8List(12),
      'aad-1',
      'hello',
    );
    expect(LocalFrameCipher.decrypt(_userKey, 'aad-1', sealed), 'hello');
    expect(() => LocalFrameCipher.decrypt(_userKey, 'aad-2', sealed), throwsA(anything));
  });
}
