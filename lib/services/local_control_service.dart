import 'dart:convert';
import 'dart:io';
import 'dart:math';
import 'dart:typed_data';

import 'package:flutter/services.dart' show MethodChannel;
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:multicast_dns/multicast_dns.dart';
import 'package:pointycastle/export.dart'
    show AEADParameters, AESEngine, GCMBlockCipher, KeyParameter;

import '../models/user.dart';
import 'device_command_service.dart';
import 'main_controller_pairing_service.dart' show DeviceCommand;
import 'main_controller_worker_client.dart';

/// Authenticated local control (phone → Main Controller on the home LAN).
///
/// Security model (see docs/LOCAL_REMOTE_CONTROL.md):
/// * The controller receives its local key from the Worker over TLS using its
///   own Firebase device identity, never over BLE or the provisioning SoftAP.
/// * Each user receives a short-lived, House/Room-scoped grant plus a key
///   derived from it (HMAC of the controller key) from the Worker over TLS.
/// * Every request uses a fresh single-use controller challenge and AES-256-GCM
///   with the grant bound into the AAD; responses are encrypted and bound to
///   the same challenge. Rotation/revocation invalidates every grant.

String _b64uEncode(List<int> bytes) =>
    base64Url.encode(bytes).replaceAll('=', '');

Uint8List _b64uDecode(String value) =>
    base64Url.decode(base64Url.normalize(value));

final _safeId = RegExp(r'^[A-Za-z0-9_-]{1,128}$');

class LocalControlGrant {
  const LocalControlGrant({
    required this.grantId,
    required this.uid,
    required this.houseId,
    required this.controllerId,
    required this.role,
    required this.allowedNodesCsv,
    required this.localGeneration,
    required this.issuedAt,
    required this.expiresAt,
  });

  final String grantId, uid, houseId, controllerId, role, allowedNodesCsv;
  final int localGeneration, issuedAt, expiresAt;

  static LocalControlGrant? tryParse(Object? raw) {
    if (raw is! Map) return null;
    final csv = raw['allowedNodesCsv'] ?? raw['allowedNodes'];
    final fields = [
      raw['grantId'],
      raw['uid'],
      raw['houseId'],
      raw['controllerId'],
      raw['role'],
    ];
    if (fields.any((value) => value is! String || value.isEmpty) ||
        csv is! String ||
        raw['localGeneration'] is! int ||
        raw['issuedAt'] is! int ||
        raw['expiresAt'] is! int ||
        (raw['role'] != 'owner' && raw['role'] != 'member') ||
        fields.any((value) => (value as String).contains('|')) ||
        csv.contains('|')) {
      return null;
    }
    return LocalControlGrant(
      grantId: raw['grantId'] as String,
      uid: raw['uid'] as String,
      houseId: raw['houseId'] as String,
      controllerId: raw['controllerId'] as String,
      role: raw['role'] as String,
      allowedNodesCsv: csv,
      localGeneration: raw['localGeneration'] as int,
      issuedAt: raw['issuedAt'] as int,
      expiresAt: raw['expiresAt'] as int,
    );
  }

  /// Wire form expected by the firmware (`allowedNodes` is the CSV).
  Map<String, Object> toWire() => {
    'grantId': grantId,
    'uid': uid,
    'houseId': houseId,
    'controllerId': controllerId,
    'role': role,
    'allowedNodes': allowedNodesCsv,
    'localGeneration': localGeneration,
    'issuedAt': issuedAt,
    'expiresAt': expiresAt,
  };

  Map<String, Object> toJson() => {...toWire(), 'allowedNodesCsv': allowedNodesCsv};

  bool allowsNode(String nodeId) =>
      (role == 'owner' && allowedNodesCsv == '*') ||
      allowedNodesCsv.split(',').contains(nodeId);

  bool isUsableAt(DateTime now) {
    final seconds = now.millisecondsSinceEpoch ~/ 1000;
    return seconds < expiresAt;
  }

  /// AAD for requests; must match `smartassist-local-msg-v1` in firmware.
  String requestAad(String challenge) =>
      'smartassist-local-msg-v1|$challenge|$grantId|$uid|$houseId|'
      '$controllerId|$role|$allowedNodesCsv|$localGeneration|$issuedAt|$expiresAt';
}

class LocalAccessCredential {
  const LocalAccessCredential({
    required this.grant,
    required this.userKey,
    required this.hostname,
    required this.port,
    this.lastAddress,
  });

  final LocalControlGrant grant;
  final Uint8List userKey;
  final String hostname;
  final int port;
  final String? lastAddress;

  LocalAccessCredential withAddress(String? address) => LocalAccessCredential(
    grant: grant,
    userKey: userKey,
    hostname: hostname,
    port: port,
    lastAddress: address,
  );

  static LocalAccessCredential? fromWorker(Map<String, dynamic> response) {
    final grant = LocalControlGrant.tryParse(response['grant']);
    final key = response['userKey'];
    final discovery = response['discovery'];
    if (grant == null || key is! String || discovery is! Map) return null;
    final hostname = discovery['hostname'];
    final port = discovery['port'];
    Uint8List decoded;
    try {
      decoded = _b64uDecode(key);
    } on FormatException {
      return null;
    }
    if (decoded.length != 32 ||
        hostname is! String ||
        !RegExp(r'^smartassist-[a-f0-9]{12}$').hasMatch(hostname) ||
        port is! int ||
        port < 1 ||
        port > 65535) {
      return null;
    }
    return LocalAccessCredential(
      grant: grant,
      userKey: decoded,
      hostname: hostname,
      port: port,
    );
  }

  String encode() => jsonEncode({
    'grant': grant.toJson(),
    'userKey': _b64uEncode(userKey),
    'hostname': hostname,
    'port': port,
    if (lastAddress != null) 'lastAddress': lastAddress,
  });

  static LocalAccessCredential? decode(String? raw) {
    if (raw == null) return null;
    try {
      final map = jsonDecode(raw);
      if (map is! Map<String, dynamic>) return null;
      final credential = fromWorker({
        'grant': map['grant'],
        'userKey': map['userKey'],
        'discovery': {'hostname': map['hostname'], 'port': map['port']},
      });
      final address = map['lastAddress'];
      return credential?.withAddress(
        address is String && InternetAddress.tryParse(address) != null
            ? address
            : null,
      );
    } on FormatException {
      return null;
    }
  }
}

abstract interface class LocalCredentialStore {
  Future<String?> read(String key);
  Future<void> write(String key, String value);
  Future<void> delete(String key);
}

/// Android Keystore / iOS Keychain backed storage for grants and user keys.
class SecureLocalCredentialStore implements LocalCredentialStore {
  SecureLocalCredentialStore([FlutterSecureStorage? storage])
    : _storage = storage ?? const FlutterSecureStorage();
  final FlutterSecureStorage _storage;

  @override
  Future<String?> read(String key) => _storage.read(key: key);
  @override
  Future<void> write(String key, String value) =>
      _storage.write(key: key, value: value);
  @override
  Future<void> delete(String key) => _storage.delete(key: key);
}

abstract interface class LocalControllerDiscovery {
  /// IPv4 addresses for [hostname] on the current network (may be empty).
  Future<List<String>> resolve(String hostname, Duration timeout);
}

/// mDNS lookup of `<hostname>.local`, then a `_smartassist._tcp` browse.
/// Handles DHCP address changes; no fixed IP is assumed.
class MdnsLocalControllerDiscovery implements LocalControllerDiscovery {
  static const _multicast = MethodChannel('com.example.smart_home/multicast');

  Future<void> _lock(bool acquire) async {
    if (!Platform.isAndroid) return;
    try {
      await _multicast.invokeMethod<Object?>(acquire ? 'acquire' : 'release');
    } catch (_) {
      // Best effort: discovery may still work, and the cached address remains.
    }
  }

  @override
  Future<List<String>> resolve(String hostname, Duration timeout) async {
    final client = MDnsClient();
    final found = <String>{};
    await _lock(true);
    try {
      await client.start();
      await for (final record in client.lookup<IPAddressResourceRecord>(
        ResourceRecordQuery.addressIPv4('$hostname.local'),
        timeout: timeout,
      )) {
        found.add(record.address.address);
      }
      if (found.isEmpty) {
        await for (final ptr in client.lookup<PtrResourceRecord>(
          ResourceRecordQuery.serverPointer('_smartassist._tcp.local'),
          timeout: timeout,
        )) {
          await for (final srv in client.lookup<SrvResourceRecord>(
            ResourceRecordQuery.service(ptr.domainName),
            timeout: timeout,
          )) {
            if (!srv.target.toLowerCase().startsWith(hostname)) continue;
            await for (final ip in client.lookup<IPAddressResourceRecord>(
              ResourceRecordQuery.addressIPv4(srv.target),
              timeout: timeout,
            )) {
              found.add(ip.address.address);
            }
          }
        }
      }
    } catch (_) {
      // Multicast unavailable (mobile data, restricted Wi-Fi): no local route.
    } finally {
      client.stop();
      await _lock(false);
    }
    return found.toList();
  }
}

class LocalTransportException implements Exception {
  const LocalTransportException(this.stage);

  /// 'connect' means nothing was sent; 'exchange' means the frame may have
  /// been delivered.
  final String stage;
}

abstract interface class LocalFrameTransport {
  Future<String> exchange(String host, int port, String frame, Duration timeout);
}

/// One newline-framed JSON request/response per TCP connection.
class SocketLocalFrameTransport implements LocalFrameTransport {
  @override
  Future<String> exchange(
    String host,
    int port,
    String frame,
    Duration timeout,
  ) async {
    Socket socket;
    try {
      socket = await Socket.connect(host, port, timeout: timeout);
    } catch (_) {
      throw const LocalTransportException('connect');
    }
    try {
      socket.add(utf8.encode('$frame\n'));
      await socket.flush();
      final buffer = StringBuffer();
      await for (final chunk in utf8.decoder.bind(socket).timeout(timeout)) {
        final newline = chunk.indexOf('\n');
        if (newline >= 0) {
          buffer.write(chunk.substring(0, newline));
          break;
        }
        buffer.write(chunk);
        if (buffer.length > 4096) break;
      }
      return buffer.toString();
    } catch (_) {
      throw const LocalTransportException('exchange');
    } finally {
      socket.destroy();
    }
  }
}

abstract final class LocalFrameCipher {
  static Uint8List _gcm(
    bool encrypt,
    Uint8List key,
    Uint8List iv,
    Uint8List aad,
    Uint8List input,
  ) {
    final cipher = GCMBlockCipher(AESEngine())
      ..init(encrypt, AEADParameters(KeyParameter(key), 128, iv, aad));
    return cipher.process(input);
  }

  /// Returns `{iv, ct, tag}` base64url fields for the firmware envelope.
  static Map<String, String> encrypt(
    Uint8List key,
    Uint8List iv,
    String aad,
    String plaintext,
  ) {
    final sealed = _gcm(
      true,
      key,
      iv,
      Uint8List.fromList(utf8.encode(aad)),
      Uint8List.fromList(utf8.encode(plaintext)),
    );
    final ct = sealed.sublist(0, sealed.length - 16);
    final tag = sealed.sublist(sealed.length - 16);
    return {'iv': _b64uEncode(iv), 'ct': _b64uEncode(ct), 'tag': _b64uEncode(tag)};
  }

  /// Throws if authentication fails.
  static String decrypt(Uint8List key, String aad, Map envelope) {
    final iv = _b64uDecode(envelope['iv'] as String);
    final ct = _b64uDecode(envelope['ct'] as String);
    final tag = _b64uDecode(envelope['tag'] as String);
    if (iv.length != 12 || tag.length != 16) {
      throw const FormatException('Invalid local envelope.');
    }
    final opened = _gcm(
      false,
      key,
      iv,
      Uint8List.fromList(utf8.encode(aad)),
      Uint8List.fromList([...ct, ...tag]),
    );
    return utf8.decode(opened);
  }
}

/// [LocalCommandGateway] over the authenticated controller endpoint.
class LocalControlGateway implements LocalCommandGateway {
  LocalControlGateway({
    required MainControllerApi api,
    LocalCredentialStore? store,
    LocalControllerDiscovery? discovery,
    LocalFrameTransport? transport,
    Random? random,
    DateTime Function()? clock,
    this.connectTimeout = const Duration(milliseconds: 1500),
    this.commandTimeout = const Duration(seconds: 4),
    this.discoveryTimeout = const Duration(seconds: 2),
    this.unavailableBackoff = const Duration(seconds: 60),
  }) : _api = api,
       _store = store ?? SecureLocalCredentialStore(),
       _discovery = discovery ?? MdnsLocalControllerDiscovery(),
       _transport = transport ?? SocketLocalFrameTransport(),
       _random = random ?? Random.secure(),
       _clock = clock ?? DateTime.now;

  final MainControllerApi _api;
  final LocalCredentialStore _store;
  final LocalControllerDiscovery _discovery;
  final LocalFrameTransport _transport;
  final Random _random;
  final DateTime Function() _clock;
  final Duration connectTimeout;
  final Duration commandTimeout;
  final Duration discoveryTimeout;
  final Duration unavailableBackoff;
  DateTime? _skipUntil;

  static const _refreshMargin = Duration(days: 1);
  static const _rejectedBeforeDispatch = {
    'replay-detected',
    'unauthorized',
    'expired-credential',
    'credential-rotated',
    'clock-unavailable',
    'failed-precondition',
    'resource-exhausted',
    'invalid-argument',
  };

  static String storageKey(String uid, String houseId, String controllerId) =>
      'smartassist_local_access_v1_${uid}_${houseId}_$controllerId';

  /// Forgets the cached address and backoff (manual "rediscover").
  Future<void> rediscover(User user, String controllerId) async {
    _skipUntil = null;
    final houseId = user.houseId?.trim() ?? '';
    final key = storageKey(user.id, houseId, controllerId);
    final credential = LocalAccessCredential.decode(await _store.read(key));
    if (credential != null) {
      await _store.write(key, credential.withAddress(null).encode());
    }
  }

  /// Removes the stored grant (sign-out, unpair, House change).
  Future<void> forget(User user, String controllerId) => _store.delete(
    storageKey(user.id, user.houseId?.trim() ?? '', controllerId),
  );

  Future<LocalAccessCredential?> _credential(
    User user,
    DeviceCommand command,
  ) async {
    final key = storageKey(user.id, command.houseId, command.controllerId);
    var credential = LocalAccessCredential.decode(await _store.read(key));
    final now = _clock();
    final stale =
        credential == null ||
        !credential.grant.isUsableAt(now.add(_refreshMargin)) ||
        credential.grant.uid != user.id ||
        credential.grant.houseId != command.houseId ||
        credential.grant.controllerId != command.controllerId;
    if (stale) {
      try {
        final response = await _api.post('/v1/controller/local-access', {
          'houseId': command.houseId,
          'controllerId': command.controllerId,
        });
        final fresh = LocalAccessCredential.fromWorker(response);
        if (fresh != null &&
            fresh.grant.uid == user.id &&
            fresh.grant.houseId == command.houseId &&
            fresh.grant.controllerId == command.controllerId) {
          credential = fresh.withAddress(credential?.lastAddress);
          await _store.write(key, credential.encode());
        }
      } on WorkerApiException catch (error) {
        // Owner disabled or not enrolled: the cached grant must not be used.
        if (error.code == 'failed-precondition' ||
            error.code == 'permission-denied') {
          await _store.delete(key);
          return null;
        }
        // Offline: keep using a cached grant until it actually expires.
      }
    }
    if (credential == null ||
        !credential.grant.isUsableAt(now) ||
        credential.grant.uid != user.id ||
        credential.grant.houseId != command.houseId ||
        credential.grant.controllerId != command.controllerId) {
      return null;
    }
    return credential;
  }

  Map<String, dynamic>? _decodeJson(String raw) {
    try {
      final value = jsonDecode(raw);
      return value is Map<String, dynamic> ? value : null;
    } on FormatException {
      return null;
    }
  }

  String? _plainErrorCode(Map<String, dynamic> response) {
    if (response['ok'] == true) return null;
    final error = response['error'];
    return error is Map && error['code'] is String
        ? error['code'] as String
        : 'invalid-response';
  }

  /// Gets a challenge from the first reachable address. Nothing is executed.
  Future<({String host, String challenge})?> _challenge(
    LocalAccessCredential credential,
    String storeKey,
  ) async {
    final candidates = <String>[
      if (credential.lastAddress != null) credential.lastAddress!,
    ];
    var discovered = false;
    for (var i = 0; i < 2; i++) {
      for (final host in candidates) {
        try {
          final raw = await _transport.exchange(
            host,
            credential.port,
            jsonEncode({'v': 1, 'op': 'challenge'}),
            connectTimeout,
          );
          final response = _decodeJson(raw);
          if (response == null) continue;
          final code = _plainErrorCode(response);
          if (code != null) {
            if (code == 'failed-precondition') return null;  // not enrolled
            continue;
          }
          final challenge = response['challenge'];
          if (response['controllerId'] != credential.grant.controllerId ||
              challenge is! String ||
              !RegExp(r'^[0-9a-f]{48}$').hasMatch(challenge)) {
            continue;  // a different device answered on this address
          }
          if (response['localGeneration'] != credential.grant.localGeneration) {
            await _store.delete(storeKey);  // rotated: fetch a new grant next time
            return null;
          }
          if (host != credential.lastAddress) {
            await _store.write(storeKey, credential.withAddress(host).encode());
          }
          return (host: host, challenge: challenge);
        } on LocalTransportException {
          continue;
        }
      }
      if (discovered) break;
      discovered = true;
      final found = await _discovery.resolve(
        credential.hostname,
        discoveryTimeout,
      );
      candidates
        ..clear()
        ..addAll(found.where((h) => h != credential.lastAddress));
      if (candidates.isEmpty) break;
    }
    return null;
  }

  Uint8List _randomBytes(int length) =>
      Uint8List.fromList(List.generate(length, (_) => _random.nextInt(256)));

  @override
  Future<DeviceCommandOutcome?> trySend(User user, DeviceCommand command) async {
    final now = _clock();
    if (_skipUntil != null && now.isBefore(_skipUntil!)) return null;
    final credential = await _credential(user, command);
    if (credential == null || !credential.grant.allowsNode(command.nodeId)) {
      return null;
    }
    final storeKey = storageKey(user.id, command.houseId, command.controllerId);
    final session = await _challenge(credential, storeKey);
    if (session == null) {
      _skipUntil = now.add(unavailableBackoff);
      return null;
    }

    final grant = credential.grant;
    final inner = jsonEncode({
      'op': 'cmd',
      'commandId': command.commandId,
      'houseId': command.houseId,
      'controllerId': command.controllerId,
      'nodeId': command.nodeId,
      'channel': command.channel,
      'state': command.state,
    });
    final sealed = LocalFrameCipher.encrypt(
      credential.userKey,
      _randomBytes(12),
      grant.requestAad(session.challenge),
      inner,
    );
    final frame = jsonEncode({
      'v': 1,
      'op': 'enc',
      'challenge': session.challenge,
      'grant': grant.toWire(),
      ...sealed,
    });

    String raw;
    try {
      raw = await _transport.exchange(
        session.host,
        credential.port,
        frame,
        commandTimeout,
      );
    } on LocalTransportException catch (error) {
      if (error.stage == 'connect') {
        _skipUntil = now.add(unavailableBackoff);
        return null;  // nothing was sent; the cloud route is safe
      }
      return _outcome(command, CommandLifecycle.unknown, errorCode: 'local-no-response');
    }
    final envelope = _decodeJson(raw);
    if (envelope == null) {
      return _outcome(command, CommandLifecycle.unknown, errorCode: 'local-invalid-response');
    }
    final plainError = _plainErrorCode(envelope);
    if (plainError != null) {
      // Rejected before decryption/dispatch: nothing executed locally.
      if (plainError == 'credential-rotated' ||
          plainError == 'expired-credential' ||
          plainError == 'unauthorized') {
        await _store.delete(storeKey);
      }
      if (_rejectedBeforeDispatch.contains(plainError)) return null;
      // 'internal' is sent when response encryption failed after dispatch.
      return _outcome(
        command,
        plainError == 'internal'
            ? CommandLifecycle.unknown
            : CommandLifecycle.failed,
        errorCode: plainError,
      );
    }
    Map<String, dynamic>? response;
    try {
      response = _decodeJson(
        LocalFrameCipher.decrypt(
          credential.userKey,
          'smartassist-local-resp-v1|${session.challenge}',
          envelope,
        ),
      );
    } catch (_) {
      response = null;
    }
    if (response == null) {
      // Could not authenticate the reply: the command may have run.
      return _outcome(command, CommandLifecycle.unknown, errorCode: 'local-unverified-response');
    }
    if (response['ok'] != true && response['error'] is Map) {
      final code = (response['error'] as Map)['code'];
      return _outcome(
        command,
        CommandLifecycle.failed,
        errorCode: code is String ? code : 'local-rejected',
      );
    }
    if (response['commandId'] != command.commandId) {
      return _outcome(command, CommandLifecycle.unknown, errorCode: 'local-mismatch');
    }
    final confirmed = response['confirmedState'];
    final errorCode = response['errorCode'] is String ? response['errorCode'] as String : null;
    final status = switch (response['status']) {
      'executed' => CommandLifecycle.executed,
      'failed' => CommandLifecycle.failed,
      'accepted' => CommandLifecycle.accepted,
      'forwarded_unconfirmed' => CommandLifecycle.timeout,
      'duplicate' when response['nodeAcked'] == true => CommandLifecycle.executed,
      _ => CommandLifecycle.unknown,
    };
    if (status == CommandLifecycle.executed &&
        confirmed != 'ON' &&
        confirmed != 'OFF') {
      return _outcome(command, CommandLifecycle.unknown, errorCode: 'local-missing-state');
    }
    return _outcome(
      command,
      status,
      errorCode: errorCode,
      confirmedOn: status == CommandLifecycle.executed ? confirmed == 'ON' : null,
      duplicate: response['status'] == 'duplicate',
    );
  }

  DeviceCommandOutcome _outcome(
    DeviceCommand command,
    CommandLifecycle status, {
    String? errorCode,
    bool? confirmedOn,
    bool duplicate = false,
  }) => DeviceCommandOutcome(
    commandId: command.commandId,
    status: status,
    route: CommandRoute.local,
    message: DeviceCommandOutcome.describe(status, errorCode: errorCode),
    errorCode: errorCode,
    confirmedOn: confirmedOn,
    duplicate: duplicate,
  );
}

/// Validates a House/controller pair before it is used in a storage key.
bool isSafeLocalScope(String houseId, String controllerId) =>
    _safeId.hasMatch(houseId) &&
    RegExp(r'^CTRL_[a-f0-9]{12}$').hasMatch(controllerId);
