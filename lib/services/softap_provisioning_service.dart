import 'dart:async';
import 'dart:convert';

import 'package:crypto/crypto.dart';
import 'package:http/http.dart' as http;

class SoftApProvisioningException implements Exception {
  const SoftApProvisioningException(this.code, this.message);
  final String code;
  final String message;
  @override
  String toString() => message;
}

/// HTTP client for the controller's WPA2 protected, temporary setup AP.
/// The setup password and pairing token are held only by this flow in memory.
class SoftApProvisioningService {
  SoftApProvisioningService({http.Client? client})
    : _client = client ?? http.Client();

  final http.Client _client;
  String? _session;
  static const _base = 'http://192.168.4.1';

  Future<String> createSession(String setupPassword) async {
    // Never leave an earlier session usable after a fresh authentication fails.
    _session = null;
    if (setupPassword.length < 12 || setupPassword.length > 63) {
      throw const SoftApProvisioningException(
        'invalid-setup-password',
        'Enter the setup password from the controller label.',
      );
    }
    final challengeResponse = await _send('GET', '/v1/challenge', null);
    final challenge = challengeResponse['challenge'];
    if (challengeResponse['version'] != 1 ||
        challenge is! String ||
        !RegExp(r'^[a-f0-9]{48}$').hasMatch(challenge)) {
      throw const SoftApProvisioningException(
        'invalid-challenge',
        'The controller returned an invalid setup challenge. Restart setup and retry.',
      );
    }
    final proof =
        Hmac(
          sha256,
          utf8.encode(setupPassword),
        ).convert(utf8.encode('SmartAssist-Setup-v1:$challenge')).toString();
    final response = await _send('POST', '/v1/session', {
      'version': 1,
      'challenge': challenge,
      'proof': proof,
    });
    final session = response['session'];
    if (response['version'] != 1 ||
        session is! String ||
        !RegExp(r'^[a-f0-9]{48}$').hasMatch(session)) {
      throw const SoftApProvisioningException(
        'invalid-session',
        'The controller returned an invalid setup session. Restart setup and retry.',
      );
    }
    _session = session;
    return session;
  }

  Future<void> submit({
    required String ssid,
    required String wifiPassword,
    required String pairingToken,
  }) async {
    final session = _session;
    if (session == null) {
      throw const SoftApProvisioningException(
        'session-required',
        'Authenticate with the controller setup network first.',
      );
    }
    if (ssid.trim().isEmpty ||
        ssid.length > 32 ||
        wifiPassword.length > 63 ||
        (pairingToken.isNotEmpty &&
            !RegExp(r'^[A-Za-z0-9_-]{43}$').hasMatch(pairingToken))) {
      throw const SoftApProvisioningException(
        'invalid-configuration',
        'Check the Wi-Fi name and password, then start a new pairing session.',
      );
    }
    await _send('POST', '/v1/config', {
      'version': 1,
      'ssid': ssid,
      'password': wifiPassword,
      'pairingToken': pairingToken,
    }, session: session);
  }

  Future<Map<String, dynamic>> status() async {
    final session = _session;
    if (session == null) {
      throw const SoftApProvisioningException(
        'session-required',
        'Setup session expired.',
      );
    }
    return _send('GET', '/v1/status', null, session: session);
  }

  Future<Map<String, dynamic>> _send(
    String method,
    String path,
    Map<String, Object?>? body, {
    String? session,
  }) async {
    final uri = Uri.parse('$_base$path');
    try {
      final request = http.Request(method, uri)
        ..headers['Accept'] = 'application/json';
      if (session != null) request.headers['X-Setup-Session'] = session;
      if (body != null) {
        request.headers['Content-Type'] = 'application/json';
        request.body = jsonEncode(body);
      }
      final response = await http.Response.fromStream(
        await _client.send(request),
      ).timeout(const Duration(seconds: 8));
      final decoded = jsonDecode(response.body);
      if (decoded is! Map<String, dynamic>) throw const FormatException();
      if (response.statusCode < 200 || response.statusCode >= 300) {
        final error = decoded['error'];
        throw SoftApProvisioningException(
          error is String ? error : 'request-failed',
          switch (error) {
            'unauthorized' =>
              'The setup password was not accepted. Check the controller label.',
            'session_expired' =>
              'The setup session expired. Authenticate and try again.',
            'locked' => 'Too many attempts. Wait one minute before retrying.',
            'storage_unavailable' =>
              'Controller secure storage is unavailable.',
            _ => 'The controller rejected setup. Check the details and retry.',
          },
        );
      }
      return decoded;
    } on TimeoutException {
      throw const SoftApProvisioningException(
        'timeout',
        'Could not reach the controller. Stay connected to its setup Wi-Fi and retry.',
      );
    } on http.ClientException {
      throw const SoftApProvisioningException(
        'network-error',
        'Connect your phone to the SmartAssist setup Wi-Fi. It may report no Internet; remain connected.',
      );
    } on FormatException {
      throw const SoftApProvisioningException(
        'invalid-response',
        'The controller returned an invalid response. Restart setup and retry.',
      );
    }
  }

  void close() {
    _session = null;
    _client.close();
  }
}
