import 'dart:convert';

import 'package:crypto/crypto.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:smart_home/services/softap_provisioning_service.dart';

void main() {
  test(
    'provisioning uses versioned requests and never sends a House ID',
    () async {
      final requests = <http.Request>[];
      final client = MockClient((request) async {
        requests.add(request);
        if (request.url.path.endsWith('/challenge')) {
          return http.Response(
            jsonEncode({
              'version': 1,
              'challenge': 'c' * 48,
              'expiresInSeconds': 60,
            }),
            200,
          );
        }
        if (request.url.path.endsWith('/session')) {
          return http.Response(
            jsonEncode({
              'version': 1,
              'session': 'a' * 48,
              'expiresInSeconds': 300,
            }),
            200,
          );
        }
        if (request.url.path.endsWith('/config')) {
          return http.Response('{"version":1,"phase":"connecting_wifi"}', 202);
        }
        return http.Response('{"error":"not_found"}', 404);
      });
      final service = SoftApProvisioningService(client: client);

      await service.createSession('unique-setup-password');
      await service.submit(
        ssid: 'home-network',
        wifiPassword: 'temporary-wifi-password',
        pairingToken: 'b' * 43,
      );

      expect(requests.map((r) => r.url.path), [
        '/v1/challenge',
        '/v1/session',
        '/v1/config',
      ]);
      final authentication =
          jsonDecode(requests[1].body) as Map<String, dynamic>;
      expect(authentication['challenge'], 'c' * 48);
      expect(
        authentication['proof'],
        Hmac(
          sha256,
          utf8.encode('unique-setup-password'),
        ).convert(utf8.encode('SmartAssist-Setup-v1:${'c' * 48}')).toString(),
      );
      expect(authentication.containsKey('setupPassword'), isFalse);
      expect(requests[2].headers['X-Setup-Session'], 'a' * 48);
      final config = jsonDecode(requests[2].body) as Map<String, dynamic>;
      expect(config['ssid'], 'home-network');
      expect(config['password'], 'temporary-wifi-password');
      expect(config['pairingToken'], 'b' * 43);
      expect(config.containsKey('houseId'), isFalse);
      service.close();
    },
  );

  test(
    'rejects short setup secrets before contacting the controller',
    () async {
      var requests = 0;
      final service = SoftApProvisioningService(
        client: MockClient((_) async {
          requests++;
          return http.Response('{}', 200);
        }),
      );
      await expectLater(
        service.createSession('short'),
        throwsA(isA<SoftApProvisioningException>()),
      );
      expect(requests, 0);
      service.close();
    },
  );

  test('rejects malformed session responses', () async {
    final service = SoftApProvisioningService(
      client: MockClient(
        (request) async =>
            request.url.path.endsWith('/challenge')
                ? http.Response('{"version":1,"challenge":"${'c' * 48}"}', 200)
                : http.Response('{"session":"bad"}', 200),
      ),
    );
    await expectLater(
      service.createSession('unique-setup-password'),
      throwsA(isA<SoftApProvisioningException>()),
    );
    service.close();
  });

  test('rejected setup authentication never leaves a usable session', () async {
    final service = SoftApProvisioningService(
      client: MockClient((request) async {
        if (request.url.path.endsWith('/challenge')) {
          return http.Response('{"version":1,"challenge":"${'c' * 48}"}', 200);
        }
        return http.Response('{"error":"unauthorized"}', 401);
      }),
    );

    await expectLater(
      service.createSession('valid-length-but-wrong'),
      throwsA(
        isA<SoftApProvisioningException>().having(
          (error) => error.code,
          'code',
          'unauthorized',
        ),
      ),
    );
    await expectLater(
      service.submit(ssid: 'home', wifiPassword: '', pairingToken: ''),
      throwsA(
        isA<SoftApProvisioningException>().having(
          (error) => error.code,
          'code',
          'session-required',
        ),
      ),
    );
    service.close();
  });

  test('authentication retry obtains a fresh one-use challenge', () async {
    var challengeNumber = 0;
    final usedChallenges = <String>{};
    final service = SoftApProvisioningService(
      client: MockClient((request) async {
        if (request.url.path.endsWith('/challenge')) {
          challengeNumber++;
          return http.Response(
            '{"version":1,"challenge":"${'$challengeNumber'.padLeft(48, '0')}"}',
            200,
          );
        }
        if (request.url.path.endsWith('/session')) {
          final body = jsonDecode(request.body) as Map<String, dynamic>;
          final challenge = body['challenge'] as String;
          if (!usedChallenges.add(challenge)) {
            return http.Response('{"error":"challenge_expired"}', 409);
          }
          return http.Response('{"version":1,"session":"${'a' * 48}"}', 200);
        }
        return http.Response('{}', 404);
      }),
    );

    await service.createSession('valid-setup-secret-123');
    await service.createSession('valid-setup-secret-123');
    expect(challengeNumber, 2);
    expect(usedChallenges, hasLength(2));
    service.close();
  });

  test(
    'reports a failed Wi-Fi provisioning response without hiding reason',
    () async {
      final service = SoftApProvisioningService(
        client: MockClient((request) async {
          if (request.url.path.endsWith('/challenge')) {
            return http.Response(
              '{"version":1,"challenge":"${'c' * 48}"}',
              200,
            );
          }
          if (request.url.path.endsWith('/session')) {
            return http.Response('{"version":1,"session":"${'a' * 48}"}', 200);
          }
          return http.Response('{"error":"storage_unavailable"}', 503);
        }),
      );
      await service.createSession('valid-setup-secret-123');
      await expectLater(
        service.submit(ssid: 'home', wifiPassword: '', pairingToken: ''),
        throwsA(
          isA<SoftApProvisioningException>().having(
            (error) => error.code,
            'code',
            'storage_unavailable',
          ),
        ),
      );
      service.close();
    },
  );

  test(
    'temporary network failure can be retried with a new challenge',
    () async {
      var challengeRequests = 0;
      final service = SoftApProvisioningService(
        client: MockClient((request) async {
          if (request.url.path.endsWith('/challenge')) {
            challengeRequests++;
            if (challengeRequests == 1) {
              throw http.ClientException('temporary disconnect');
            }
            return http.Response(
              '{"version":1,"challenge":"${'c' * 48}"}',
              200,
            );
          }
          return http.Response('{"version":1,"session":"${'a' * 48}"}', 200);
        }),
      );

      await expectLater(
        service.createSession('valid-setup-secret-123'),
        throwsA(isA<SoftApProvisioningException>()),
      );
      await service.createSession('valid-setup-secret-123');
      expect(challengeRequests, 2);
      service.close();
    },
  );

  test(
    'surfaces backend enrollment and MQTT credential failures as failures',
    () async {
      for (final failure in [
        {'phase': 'failed', 'error': 'backend_enrollment_failed'},
        {'phase': 'failed', 'error': 'mqtt_credentials_unavailable'},
      ]) {
        final service = SoftApProvisioningService(
          client: MockClient((request) async {
            if (request.url.path.endsWith('/challenge')) {
              return http.Response(
                '{"version":1,"challenge":"${'c' * 48}"}',
                200,
              );
            }
            if (request.url.path.endsWith('/session')) {
              return http.Response(
                '{"version":1,"session":"${'a' * 48}"}',
                200,
              );
            }
            return http.Response(jsonEncode(failure), 200);
          }),
        );
        await service.createSession('valid-setup-secret-123');
        expect(await service.status(), failure);
        service.close();
      }
    },
  );
}
